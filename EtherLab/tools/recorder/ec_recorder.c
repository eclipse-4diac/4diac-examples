/*******************************************************************************
 * Copyright (c) 2026 MSR Software GmbH
 *
 * This program and the accompanying materials are made available under the
 * terms of the Eclipse Public License 2.0 which is available at
 * http://www.eclipse.org/legal/epl-2.0.
 *
 * SPDX-License-Identifier: EPL-2.0 AND CC0-1.0
 *
 * AI Disclosure: This file was largely generated with Anthropic Claude.
 * The AI-generated portions are made available under CC0-1.0.
 *
 * Contributors:
 *   Tim Grocki - initial implementation
 *   Moritz Pflaum - lost records, flush, one bus thread
 *******************************************************************************/
/*
 * Records the EtherCAT bus cycle of an unchanged application at its interface to the EtherCAT master library
 * (libethercat or libfakeethercat). Load with LD_PRELOAD and set EC_RECORDER_FILE to the CSV file to write.
 *
 * The thread that calls ecrt_master_receive() while there is no bus thread becomes the bus thread; only its cycles
 * are recorded. When it ends (the application is deleted), the next one takes over, so one file covers several
 * deploys. Per cycle (one ecrt_master_send()) one line:
 *
 *   seq             cycle number, starts at 0; a gap means records were lost (ring buffer full)
 *   planned_ns      wake-up time the thread asked for (clock_nanosleep, CLOCK_MONOTONIC, TIMER_ABSTIME)
 *   woke_ns         time clock_nanosleep returned
 *   recv_ns         time of ecrt_master_receive()
 *   send_ns         time ecrt_master_send() returned
 *   state_call_ns   duration of the extra ecrt_domain_state() call of the recorder (its own overhead)
 *   wc, wc_state    working counter and its state after ecrt_domain_process()
 *
 * Times are CLOCK_MONOTONIC in ns; planned_ns and woke_ns are 0 for a cycle without a preceding absolute sleep.
 * The sleep before the first receive of a bus thread is not seen, so its first line has planned_ns 0: that line
 * starts a bus session.
 * A writer thread drains a ring buffer into the file and flushes it every 10 ms, so at most the last 10 ms are
 * missing if the process is killed.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "ecrt.h"

struct record {
    uint64_t seq;
    int64_t planned;
    int64_t woke;
    int64_t recv;
    int64_t send;
    int64_t stateNs;
    uint32_t wc;
    uint32_t wcState;
};

#define RING_SIZE (1u << 16)
static struct record ring[RING_SIZE];
static _Atomic uint64_t head;
static _Atomic uint64_t tail;
static _Atomic uint64_t cycles;
static _Atomic uint64_t lost;
static _Atomic int running;
static _Atomic int busThreadClaimed;
static pthread_key_t busThreadKey;
static pthread_t writer;
static FILE *out;

static __thread int busThread;
static __thread struct record cur;

static int (*realNanosleep)(clockid_t, int, const struct timespec *, struct timespec *);
static int (*realReceive)(ec_master_t *);
static int (*realSend)(ec_master_t *);
static int (*realProcess)(ec_domain_t *);
static int (*realState)(const ec_domain_t *, ec_domain_state_t *);

static int64_t nowNs(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t) t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void drain(void) {
  uint64_t index = atomic_load(&tail);
  const uint64_t end = atomic_load(&head);
  for (; index < end; ++index) {
    const struct record *r = &ring[index % RING_SIZE];
    fprintf(out, "%llu,%lld,%lld,%lld,%lld,%lld,%u,%u\n", (unsigned long long) r->seq, (long long) r->planned,
            (long long) r->woke, (long long) r->recv, (long long) r->send, (long long) r->stateNs, r->wc,
            r->wcState);
  }
  atomic_store(&tail, index);
  fflush(out);
}

static void *writerMain(void *arg) {
  (void) arg;
  while (atomic_load(&running)) {
    drain();
    usleep(10000);
  }
  drain();
  return NULL;
}

static void busThreadExit(void *arg) {
  (void) arg;
  atomic_store(&busThreadClaimed, 0);
}

__attribute__((constructor)) static void recorderResolve(void) {
  pthread_key_create(&busThreadKey, busThreadExit);
  realNanosleep = dlsym(RTLD_NEXT, "clock_nanosleep");
  realReceive = dlsym(RTLD_NEXT, "ecrt_master_receive");
  realSend = dlsym(RTLD_NEXT, "ecrt_master_send");
  realProcess = dlsym(RTLD_NEXT, "ecrt_domain_process");
  realState = dlsym(RTLD_NEXT, "ecrt_domain_state");
}

static void recorderOpen(void) {
  const char *path = getenv("EC_RECORDER_FILE");
  if (path == NULL || path[0] == '\0') {
    return;
  }
  out = fopen(path, "w");
  if (out == NULL) {
    fprintf(stderr, "ec_recorder: cannot open %s\n", path);
    return;
  }
  fprintf(out, "seq,planned_ns,woke_ns,recv_ns,send_ns,state_call_ns,wc,wc_state\n");
  /* Map the ring before the first record: page faults in the bus thread would show up as long cycles. */
  if (mlock(ring, sizeof(ring)) != 0) {
    memset(ring, 0, sizeof(ring));
  }
  atomic_store(&running, 1);
  if (pthread_create(&writer, NULL, writerMain, NULL) != 0) {
    atomic_store(&running, 0);
    fclose(out);
    out = NULL;
  }
}

/* Started at the first ecrt_master_receive(), not in the constructor: LD_PRELOAD also loads the recorder into
 * helper processes (shells, ldd), which must not open the file or start a thread. */
static void recorderStart(void) {
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  pthread_once(&once, recorderOpen);
}

__attribute__((destructor)) static void recorderStop(void) {
  if (out == NULL || !atomic_load(&running)) {
    return;
  }
  atomic_store(&running, 0);
  pthread_join(writer, NULL);
  fprintf(stderr, "ec_recorder: %llu cycles, %llu records lost\n", (unsigned long long) atomic_load(&cycles),
          (unsigned long long) atomic_load(&lost));
  fclose(out);
  out = NULL;
}

int clock_nanosleep(clockid_t clock, int flags, const struct timespec *req, struct timespec *rem) {
  if (!busThread || clock != CLOCK_MONOTONIC || !(flags & TIMER_ABSTIME)) {
    return realNanosleep(clock, flags, req, rem);
  }
  cur.planned = (int64_t) req->tv_sec * 1000000000LL + req->tv_nsec;
  const int ret = realNanosleep(clock, flags, req, rem);
  cur.woke = nowNs();
  return ret;
}

int ecrt_master_receive(ec_master_t *master) {
  if (!busThread) {
    int expected = 0;
    if (atomic_compare_exchange_strong(&busThreadClaimed, &expected, 1)) {
      busThread = 1;
      pthread_setspecific(busThreadKey, &busThread);
      recorderStart();
    }
  }
  if (busThread) {
    cur.recv = nowNs();
  }
  return realReceive(master);
}

int ecrt_domain_process(ec_domain_t *domain) {
  const int ret = realProcess(domain);
  if (busThread && realState != NULL) {
    ec_domain_state_t state;
    const int64_t start = nowNs();
    realState(domain, &state);
    cur.stateNs = nowNs() - start;
    cur.wc = state.working_counter;
    cur.wcState = state.wc_state;
  }
  return ret;
}

int ecrt_master_send(ec_master_t *master) {
  const int ret = realSend(master);
  if (busThread && out != NULL) {
    cur.send = nowNs();
    cur.seq = atomic_fetch_add(&cycles, 1);
    const uint64_t index = atomic_load(&head);
    if (index - atomic_load(&tail) < RING_SIZE) {
      ring[index % RING_SIZE] = cur;
      atomic_store(&head, index + 1);
    } else {
      atomic_fetch_add(&lost, 1);
    }
    memset(&cur, 0, sizeof(cur));
  }
  return ret;
}
