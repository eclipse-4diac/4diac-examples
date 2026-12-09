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
 *   Moritz Pflaum - initial implementation
 *******************************************************************************/
// ecsim: field side for a 4diac FORTE instance started with forte-fakeethercat (EtherLab FakeEtherCAT).
// See ../README.md.
#include "esi.h"
#include "simulator.h"
#include "stats.h"
#include "topology.h"
#include "wiring.h"

#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace ecsim;

namespace {
  volatile std::sig_atomic_t gRunning = 1;
  volatile std::sig_atomic_t gResetWindow = 0;

  struct Options {
      std::string homeDir;
      unsigned int master = 0;
      std::string controllerName = "ethercat-sim";
      std::vector<std::string> esiDirs;
      std::string wiringFile;
      unsigned int periodUs = 1000;
      std::string statsDir;
      double statsIntervalS = 5.0;
      int priority = 0;
      int cpu = -1;
  };

  int64_t nowNs(clockid_t paClock) {
    timespec ts{};
    clock_gettime(paClock, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
  }

  void usage(const char *paName) {
    std::fprintf(stderr,
                 "usage: %s --esi-dir DIR [--esi-dir DIR]... [options]\n"
                 "  --homedir DIR           FakeEtherCAT directory (default $FAKE_EC_HOMEDIR or /tmp/FakeEtherCAT)\n"
                 "  --master N              EtherCAT controller index (default 0)\n"
                 "  --controller-name NAME  FAKE_EC_NAME of the FORTE instance (default ethercat-sim)\n"
                 "  --wiring FILE           wires and constants (see ../README.md)\n"
                 "  --period-us N           cycle time (default 1000)\n"
                 "  --stats-dir DIR         statistics output (default <homedir>/<master>/ecsim)\n"
                 "  --stats-interval S      summary file interval in seconds (default 5)\n"
                 "  --priority N            SCHED_FIFO priority (default: normal scheduling)\n"
                 "  --cpu N                 pin to CPU N\n"
                 "SIGUSR1 starts a new statistics window.\n",
                 paName);
  }

  bool parseOptions(int argc, char **argv, Options &paOptions) {
    const char *home = std::getenv("FAKE_EC_HOMEDIR");
    paOptions.homeDir = home != nullptr && home[0] != '\0' ? home : "/tmp/FakeEtherCAT";
    for (int i = 1; i < argc; ++i) {
      const std::string arg = argv[i];
      auto value = [&]() -> std::string {
        if (i + 1 >= argc) {
          throw std::runtime_error(arg + " needs a value");
        }
        return argv[++i];
      };
      if (arg == "--homedir") {
        paOptions.homeDir = value();
      } else if (arg == "--master") {
        paOptions.master = static_cast<unsigned int>(std::stoul(value()));
      } else if (arg == "--controller-name") {
        paOptions.controllerName = value();
      } else if (arg == "--esi-dir") {
        paOptions.esiDirs.push_back(value());
      } else if (arg == "--wiring") {
        paOptions.wiringFile = value();
      } else if (arg == "--period-us") {
        paOptions.periodUs = static_cast<unsigned int>(std::stoul(value()));
      } else if (arg == "--stats-dir") {
        paOptions.statsDir = value();
      } else if (arg == "--stats-interval") {
        paOptions.statsIntervalS = std::stod(value());
      } else if (arg == "--priority") {
        paOptions.priority = std::stoi(value());
      } else if (arg == "--cpu") {
        paOptions.cpu = std::stoi(value());
      } else {
        return false;
      }
    }
    if (paOptions.statsDir.empty()) {
      paOptions.statsDir = paOptions.homeDir + "/" + std::to_string(paOptions.master) + "/ecsim";
    }
    return !paOptions.esiDirs.empty() && paOptions.periodUs > 0;
  }

  int64_t mtimeNs(const std::string &paPath) {
    struct stat st{};
    if (stat(paPath.c_str(), &st) != 0) {
      return -1;
    }
    return static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec;
  }

  // Remembers what this simulator published last (also across restarts) to tell whether the controller
  // subscribed to it: FakeEtherCAT inputs only connect to signals published before the subscriber activated.
  struct StatusFile {
      std::string path;
      std::string publishedTopology;
      int64_t controllerActivatedNs = -1; // newest controller activation processed

      void load() {
        std::ifstream in(path);
        std::stringstream content;
        content << in.rdbuf();
        std::smatch match;
        const std::string text = content.str();
        static const std::regex published(R"re("published_topology":\s*"([0-9a-f]*)")re");
        if (std::regex_search(text, match, published)) {
          publishedTopology = match[1];
        }
      }

      void write(const char *paState,
                 unsigned int paGeneration,
                 const Simulator::Setup &paSetup,
                 bool paControllerNeedsReactivation) const {
        const std::string tmp = path + ".tmp";
        std::FILE *out = std::fopen(tmp.c_str(), "w");
        if (out == nullptr) {
          return;
        }
        std::fprintf(out,
                     "{\n  \"state\": \"%s\",\n  \"generation\": %u,\n  \"published_topology\": \"%s\",\n"
                     "  \"controller_activated_ns\": %" PRId64 ",\n  \"devices\": %zu,\n  \"unknown_positions\": [",
                     paState, paGeneration, publishedTopology.c_str(), controllerActivatedNs, paSetup.devices);
        for (size_t i = 0; i < paSetup.unknown.size(); ++i) {
          std::fprintf(out, "%s%u", i != 0 ? ", " : "", paSetup.unknown[i]);
        }
        std::fprintf(out,
                     "],\n  \"controller_needs_reactivation\": %s,\n  \"warnings\": %zu,\n  \"updated_ns\": %" PRId64
                     "\n}\n",
                     paControllerNeedsReactivation ? "true" : "false", paSetup.warnings.size(),
                     nowNs(CLOCK_REALTIME));
        std::fclose(out);
        std::rename(tmp.c_str(), path.c_str());
      }
  };

  // Writes ecsim-summary.json in a thread of its own: a rename on ext4 can block for milliseconds.
  class SummaryWriter {
    public:
      explicit SummaryWriter(std::string paPath) : mPath(std::move(paPath)), mThread([this] { run(); }) {
      }

      ~SummaryWriter() {
        {
          std::lock_guard<std::mutex> lock(mMutex);
          mStop = true;
        }
        mWake.notify_one();
        mThread.join();
      }

      // Cycle loop: hands over a copy without waiting; skipped while the writer copies the previous one.
      void post(const StatsHeader &paHeader, const CycleStats &paCycles, const std::vector<LinkStats> &paLinks) {
        std::unique_lock<std::mutex> lock(mMutex, std::try_to_lock);
        if (!lock.owns_lock()) {
          return;
        }
        mHeader = paHeader;
        mCycles = paCycles;
        mLinks = paLinks;
        mPending = true;
        lock.unlock();
        mWake.notify_one();
      }

    private:
      void run() {
        StatsHeader header{};
        CycleStats cycles;
        std::vector<LinkStats> links;
        std::unique_lock<std::mutex> lock(mMutex);
        while (true) {
          mWake.wait(lock, [this] { return mStop || mPending; });
          if (mStop) {
            return;
          }
          header = mHeader;
          cycles = mCycles;
          links = mLinks;
          mPending = false;
          lock.unlock();
          writeStatsJson(mPath, header, cycles, links, false);
          lock.lock();
        }
      }

      std::string mPath;
      std::mutex mMutex;
      std::condition_variable mWake;
      StatsHeader mHeader{};
      CycleStats mCycles;
      std::vector<LinkStats> mLinks;
      bool mPending = false;
      bool mStop = false;
      std::thread mThread; // last: starts after the members above exist
  };

  void setRealtime(const Options &paOptions) {
    if (paOptions.cpu >= 0) {
      cpu_set_t set;
      CPU_ZERO(&set);
      CPU_SET(paOptions.cpu, &set);
      if (sched_setaffinity(0, sizeof(set), &set) != 0) {
        std::fprintf(stderr, "ecsim: CPU %d: %s\n", paOptions.cpu, std::strerror(errno));
      }
    }
    if (paOptions.priority > 0) {
      sched_param param{};
      param.sched_priority = paOptions.priority;
      if (sched_setscheduler(0, SCHED_FIFO, &param) != 0) {
        std::fprintf(stderr, "ecsim: SCHED_FIFO %d: %s\n", paOptions.priority, std::strerror(errno));
      }
      mlockall(MCL_CURRENT | MCL_FUTURE);
    }
  }
} // namespace

int main(int argc, char **argv) {
  Options options;
  try {
    if (!parseOptions(argc, argv, options)) {
      usage(argv[0]);
      return 2;
    }
  } catch (const std::exception &e) {
    std::fprintf(stderr, "ecsim: %s\n", e.what());
    usage(argv[0]);
    return 2;
  }
  setenv("FAKE_EC_HOMEDIR", options.homeDir.c_str(), 1);
  setenv("FAKE_EC_NAME", "ecsim", 0);
  const std::string ownName = std::getenv("FAKE_EC_NAME");

  EsiCatalog catalog;
  const size_t layouts = catalog.load(options.esiDirs);
  Wiring wiring;
  std::string error;
  if (!options.wiringFile.empty() && !readWiring(options.wiringFile, wiring, error)) {
    std::fprintf(stderr, "ecsim: %s\n", error.c_str());
    return 2;
  }
  std::error_code fsError;
  std::filesystem::create_directories(options.statsDir, fsError);
  SummaryWriter summary(options.statsDir + "/ecsim-summary.json"); // before setRealtime: keeps normal scheduling
  setRealtime(options);
  std::signal(SIGINT, [](int) { gRunning = 0; });
  std::signal(SIGTERM, [](int) { gRunning = 0; });
  std::signal(SIGUSR1, [](int) { gResetWindow = 1; });

  const std::string masterDir = options.homeDir + "/" + std::to_string(options.master) + "/";
  const TopologyFiles files = topologyFiles(options.homeDir, options.master, options.controllerName);
  const std::string ownConf = masterDir + ownName + ".conf";
  StatusFile status{masterDir + "ecsim.status", {}};
  status.load();
  std::printf("ecsim: %zu ESI device layouts, %zu wires, %zu constants; waiting for %s\n", layouts,
              wiring.wires.size(), wiring.constants.size(), files.conf.c_str());
  std::fflush(stdout);

  std::unique_ptr<Simulator> simulator;
  Simulator::Setup setup;
  std::string topologyHash;
  unsigned int generation = 0;
  bool controllerNeedsReactivation = false;
  CycleStats cycles;
  int64_t windowStartNs = nowNs(CLOCK_REALTIME);
  std::string seenStamp;
  std::string appliedStamp;
  int64_t seenAtNs = 0;
  int64_t nextCheckNs = 0;
  int64_t nextSummaryNs = nowNs(CLOCK_MONOTONIC) + static_cast<int64_t>(options.statsIntervalS * 1e9);
  const int64_t periodNs = static_cast<int64_t>(options.periodUs) * 1000;
  int64_t wakeNs = nowNs(CLOCK_MONOTONIC);

  auto header = [&]() {
    return StatsHeader{generation,    topologyHash,  options.periodUs, windowStartNs, nowNs(CLOCK_REALTIME),
                       setup.devices, setup.unknown.size()};
  };
  auto dump = [&]() {
    if (simulator != nullptr) {
      writeStatsJson(options.statsDir + "/ecsim-stats.json", header(), cycles, simulator->links(), true);
    }
  };
  auto resetWindow = [&]() {
    cycles = {};
    windowStartNs = nowNs(CLOCK_REALTIME);
    if (simulator != nullptr) {
      for (auto &link : simulator->links()) {
        link = LinkStats{link.from, link.to, link.bitLength};
      }
    }
  };

  while (gRunning) {
    const int64_t monoNs = nowNs(CLOCK_MONOTONIC);
    if (monoNs >= nextCheckNs) {
      nextCheckNs = monoNs + 200000000LL;
      const std::string stamp = files.stamp();
      if (stamp != seenStamp) {
        seenStamp = stamp;
        seenAtNs = monoNs;
      } else if (!stamp.empty() && stamp != appliedStamp && monoNs - seenAtNs >= 300000000LL) {
        Topology topology;
        if (!readTopology(files, topology, error)) {
          std::fprintf(stderr, "ecsim: %s\n", error.c_str());
        } else {
          // libfakeethercat rewrites <name>_slaves.json on every activation, <name>.conf only when it changes.
          const int64_t controllerActivatedNs = std::max(mtimeNs(files.conf), mtimeNs(files.slavesJson));
          status.controllerActivatedNs = controllerActivatedNs;
          const int64_t ownConfNs = mtimeNs(ownConf);
          const bool subscribed =
              status.publishedTopology == topology.hash && ownConfNs >= 0 && ownConfNs <= controllerActivatedNs;
          if (topology.hash != topologyHash || simulator == nullptr) {
            dump();
            simulator.reset();
            simulator = std::make_unique<Simulator>(catalog, wiring, options.master);
            setup = {};
            ++generation;
            if (!simulator->start(topology, setup, error)) {
              std::fprintf(stderr, "ecsim: generation %u: %s\n", generation, error.c_str());
              simulator.reset();
              status.write("error", generation, setup, true);
              appliedStamp = stamp;
              continue;
            }
            topologyHash = topology.hash;
            status.publishedTopology = topology.hash;
            resetWindow();
            for (const auto &warning : setup.warnings) {
              std::fprintf(stderr, "ecsim: warning: %s\n", warning.c_str());
            }
            std::printf("ecsim: generation %u topology %s: %zu devices, %zu wires, %zu unknown\n", generation,
                        topology.hash.c_str(), setup.devices, simulator->links().size(), setup.unknown.size());
          }
          controllerNeedsReactivation = !subscribed;
          if (controllerNeedsReactivation) {
            std::printf("ecsim: the controller activated before this configuration was published; its inputs "
                        "connect after its next activation (redeploy or ECController QI FALSE->TRUE)\n");
          }
          std::fflush(stdout);
          status.write("running", generation, setup, controllerNeedsReactivation);
        }
        appliedStamp = stamp;
      }
    }

    if (simulator == nullptr) {
      timespec pause{0, 100000000};
      nanosleep(&pause, nullptr);
      wakeNs = nowNs(CLOCK_MONOTONIC);
      continue;
    }
    if (gResetWindow) {
      gResetWindow = 0;
      resetWindow();
    }

    wakeNs += periodNs;
    timespec wake{static_cast<time_t>(wakeNs / 1000000000LL), static_cast<long>(wakeNs % 1000000000LL)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, nullptr);
    const int64_t startNs = nowNs(CLOCK_MONOTONIC);
    simulator->cycle(nowNs(CLOCK_REALTIME));
    const int64_t endNs = nowNs(CLOCK_MONOTONIC);
    cycles.update(startNs - wakeNs, endNs - startNs, periodNs);
    if (endNs - wakeNs > 10 * periodNs) {
      wakeNs = endNs; // fell far behind: resynchronise instead of running a burst of cycles
    }
    if (endNs >= nextSummaryNs) {
      nextSummaryNs = endNs + static_cast<int64_t>(options.statsIntervalS * 1e9);
      summary.post(header(), cycles, simulator->links());
    }
  }
  dump();
  status.write("stopped", generation, setup, controllerNeedsReactivation);
  return 0;
}
