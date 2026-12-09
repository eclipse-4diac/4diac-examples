#!/usr/bin/env python3
#*******************************************************************************
# Copyright (c) 2026 MSR Software GmbH
#
# This program and the accompanying materials are made available under the
# terms of the Eclipse Public License 2.0 which is available at
# http://www.eclipse.org/legal/epl-2.0.
#
# SPDX-License-Identifier: EPL-2.0 AND CC0-1.0
#
# AI Disclosure: This file was largely generated with Anthropic Claude.
# The AI-generated portions are made available under CC0-1.0.
#
# Contributors:
#   Moritz Pflaum - initial implementation
#*******************************************************************************
"""Evaluates one run directory of tools/run/etherlab.sh: writes RUN_DIR/analysis.json and prints a report.

Inputs in RUN_DIR: run.txt (setup and measurement window), recorder.csv (bus cycle recorder), bench_*.csv (the
application, with header), forte.log (dropped events), ecsim-summary.json (sim, copied before the undeploy) and
master.log (hw, one `ethercat master` output per minute).

Only the measurement window counts: from --warmup-s after the start of the measured bus session to the stop. The
measured session is the last one that started while deploy_sys.py ran, else the first one after it (on the IgH
master the bus starts several seconds after the deploy); without a deploy in run.txt (deploy from the IDE) it is the
last one before the stop. Recorder times and the t_us column of the application are both CLOCK_MONOTONIC. Percentiles are nearest-rank over 0.1 µs bins, reported as the upper
edge of the bin; the maximum is exact.

The report lists every result and the wake-up latency, send period deviation and overhead of the recorder, without
a verdict. Exit code 0 if the run is valid, 2 if a plausibility check failed.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import re
import sys
from collections import Counter
from pathlib import Path

EC_WC_COMPLETE = 2
BIN_NS = 100
MINUTE_NS = 60_000_000_000
QUANTILES = (("p90", 0.90), ("p99", 0.99), ("p99_99", 0.9999))
LOST_EVENT_LINES = {"external": "External event queue is full", "internal": "Event queue is full"}


class Distribution:
    """Nearest-rank percentiles over BIN_NS bins of non-negative ns values."""

    def __init__(self) -> None:
        self.bins: Counter[int] = Counter()
        self.n = 0
        self.max_ns = 0
        self.sum_ns = 0

    def add(self, value_ns: int) -> None:
        self.bins[max(value_ns, 0) // BIN_NS] += 1
        self.n += 1
        self.sum_ns += value_ns
        self.max_ns = max(self.max_ns, value_ns)

    def summary_us(self) -> dict | None:
        if self.n == 0:
            return None
        result = {"n": self.n, "mean": round(self.sum_ns / self.n / 1000, 2)}
        keys = sorted(self.bins)
        for name, q in QUANTILES:
            rank, seen = math.ceil(q * self.n), 0
            for key in keys:
                seen += self.bins[key]
                if seen >= rank:
                    result[name] = round(min((key + 1) * BIN_NS, self.max_ns) / 1000, 1)
                    break
        result["max"] = round(self.max_ns / 1000, 1)
        return result


def read_run_txt(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in path.read_text().splitlines():
        key, sep, value = line.partition("=")
        if sep and key not in values:
            values[key] = value
    return values


def bus_session_start(path: Path, deploy_from_ns: int | None, deploy_until_ns: int | None,
                      end_ns: int) -> int | None:
    """Receive time of the first record of the measured bus session (see the module description)."""
    last = None
    with path.open() as f:
        next(f)
        for line in f:
            fields = line.split(",")
            if len(fields) != 8:
                continue
            recv = int(fields[3])
            if end_ns and recv > end_ns:
                break
            if deploy_from_ns is not None and recv > deploy_until_ns and last is not None:
                break
            if fields[1] != "0" or (deploy_from_ns is not None and recv < deploy_from_ns):
                continue
            last = recv
            if deploy_from_ns is not None and recv > deploy_until_ns:
                break
    return last


def analyze_recorder(path: Path, start_ns: int, end_ns: int) -> tuple[dict, dict[int, dict]]:
    """Streams the recorder file; a cycle is missed when its send ends after the next planned wake-up."""
    processing, wake, recv_send, overhead, period_dev = (Distribution() for _ in range(5))
    per_minute: dict[int, dict] = {}
    previous_seq = None
    previous = None  # planned, send and minute of the previous cycle of the same session in the window
    period_ns = 0
    records = sessions = lost = order_errors = missed = wc_incomplete = irregular = 0
    with path.open() as f:
        next(f)
        for line in f:
            fields = line.split(",")
            if len(fields) != 8 or not fields[7].strip():
                continue  # last line cut off by a killed process
            seq, planned, woke, recv, send, state_ns, _wc, wc_state = map(int, fields)
            if previous_seq is not None and seq != previous_seq + 1:
                lost += seq - previous_seq - 1
            previous_seq = seq
            if recv < start_ns or (end_ns and send > end_ns):
                previous = None
                continue
            records += 1
            if planned == 0:
                sessions += 1
                previous = None
                continue
            if not planned <= woke <= recv <= send:
                order_errors += 1
            processing.add(send - woke)
            wake.add(woke - planned)
            recv_send.add(send - recv)
            overhead.add(state_ns)
            minute = per_minute.setdefault((recv - start_ns) // MINUTE_NS,
                                           {"cycles": 0, "missed_cycles": 0, "wc_incomplete": 0})
            minute["cycles"] += 1
            if wc_state != EC_WC_COMPLETE:
                wc_incomplete += 1
                minute["wc_incomplete"] += 1
            if previous is not None:
                last_planned, last_send, last_minute = previous
                period_ns = period_ns or planned - last_planned
                irregular += planned - last_planned != period_ns
                period_dev.add(abs(send - last_send - period_ns))
                if last_send > planned:
                    missed += 1
                    last_minute["missed_cycles"] += 1
            previous = (planned, send, minute)
    result = {
        "records": records, "lost_records": lost, "sessions_started": sessions, "order_errors": order_errors,
        "period_us": period_ns / 1000, "irregular_periods": irregular, "missed_cycles": missed,
        "wc_incomplete": wc_incomplete, "processing_time_us": processing.summary_us(),
        "wake_latency_us": wake.summary_us(), "receive_to_send_us": recv_send.summary_us(),
        "send_period_deviation_us": period_dev.summary_us(), "recorder_overhead_us": overhead.summary_us(),
    }
    return result, per_minute


def analyze_app(run: Path, start_us: int, end_us: int) -> dict:
    response = Distribution()
    counts: dict[str, int] = {}
    level_repeats = 0
    for path in sorted(run.glob("bench_*.csv")):
        n, last_level = 0, None
        with path.open(newline="") as f:
            reader = csv.reader(f, delimiter=";", skipinitialspace=True)
            next(reader)
            for row in reader:
                if len(row) < 4:
                    continue
                t_us, level, latency_us = int(row[0]), row[2].strip(), int(row[3])
                if t_us < start_us or (end_us and t_us > end_us):
                    continue
                if level == last_level:
                    level_repeats += 1
                last_level = level
                response.add(latency_us * 1000)
                n += 1
        counts[path.stem] = n
    return {
        "channels": len(counts), "edges": response.n, "edges_per_channel": counts,
        "channel_sample_spread": max(counts.values()) - min(counts.values()) if counts else None,
        "level_repeats": level_repeats, "response_time_us": response.summary_us(),
    }


def lost_events(log: Path) -> dict | None:
    if not log.exists():
        return None
    text = log.read_text(errors="replace")
    return {kind: text.count(line) for kind, line in LOST_EVENT_LINES.items()}


def master_minutes(log: Path) -> list[dict]:
    """Per-minute differences of the `ethercat master` counters (the snapshot of minute 0 is the baseline)."""
    snapshots = []
    for block in re.split(r"^minute=", log.read_text(), flags=re.M)[1:]:
        minute = int(block.split()[0])
        common = block.split("Common:")[-1]
        lost = re.search(r"Lost frames:\s*(\d+)", common)
        tx = re.search(r"Tx frames:\s*(\d+)", common)
        errors = re.search(r"Tx errors:\s*(\d+)", block)
        snapshots.append((minute, int(lost.group(1)) if lost else None, int(tx.group(1)) if tx else None,
                          int(errors.group(1)) if errors else None))
    rows = []
    for (_, lost0, tx0, err0), (minute, lost1, tx1, err1) in zip(snapshots, snapshots[1:]):
        rows.append({"minute": minute, "lost_frames": lost1 - lost0, "tx_frames": tx1 - tx0,
                     "tx_errors": err1 - err0})
    return rows


def describe(value) -> str:
    if value is None:
        return "not applicable"
    if isinstance(value, dict):
        return " ".join(f"{k}={v}" for k, v in value.items())
    return str(value)


def print_report(analysis: dict) -> None:
    duration_s = analysis["window"]["duration_s"] or 0
    print(f"run {analysis['run']} ({analysis['mode']}), {duration_s / 60:.1f} min")
    for name, value in analysis["results"].items():
        print(f"  {name}: {describe(value)}")
    for name in ("wake_latency_us", "send_period_deviation_us", "recorder_overhead_us"):
        print(f"  recorder {name}: {describe(analysis['recorder'][name])}")
    for name, ok in analysis["plausibility"]["checks"].items():
        if not ok:
            print(f"  run not valid: {name}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("run", type=Path)
    parser.add_argument("--warmup-s", type=float, default=5.0,
                        help="cut after the start of the bus session (default 5 s)")
    parser.add_argument("--min-samples", type=int, default=100_000, help="cycles and edges a valid run needs")
    parser.add_argument("--min-minutes", type=float, default=60.0, help="length of a valid hw run")
    args = parser.parse_args()
    run = args.run
    setup = read_run_txt(run / "run.txt")
    mode = setup.get("mode", "sim")
    end_ns = int(setup.get("measurement_stopped_monotonic_ns", 0))
    deploy_from = setup.get("deploy_started_monotonic_ns")
    deploy_until = setup.get("deployed_monotonic_ns")
    bus_start = bus_session_start(run / "recorder.csv", int(deploy_from) if deploy_from else None,
                                  int(deploy_until or deploy_from or 0), end_ns)
    start_ns = (bus_start or int(deploy_until or 0)) + int(args.warmup_s * 1e9)

    recorder, per_minute = analyze_recorder(run / "recorder.csv", start_ns, end_ns)
    app = analyze_app(run, start_ns // 1000, end_ns // 1000)
    dropped = lost_events(run / "forte.log")
    hw = mode == "hw"
    master = master_minutes(run / "master.log") if hw and (run / "master.log").exists() else []
    for row in master:
        per_minute.setdefault(row["minute"] - 1, {}).update(lost_frames=row["lost_frames"], tx_errors=row["tx_errors"])
    ecsim = None
    if (run / "ecsim-summary.json").exists():
        ecsim = json.loads((run / "ecsim-summary.json").read_text())

    minutes = [dict(minute=m + 1, **per_minute[m]) for m in sorted(per_minute)]
    full_minutes = [m for m in minutes if m.get("cycles", 0) > 0]
    duration_s = (end_ns - start_ns) / 1e9 if end_ns else None
    results = {
        "processing_time_us": recorder["processing_time_us"],
        "missed_cycles": recorder["missed_cycles"],
        "dropped_input_events": dropped["external"] if dropped else None,
        "channel_sample_spread": app["channel_sample_spread"],
        "wc_incomplete_per_minute_max": max((m["wc_incomplete"] for m in full_minutes), default=None) if hw else None,
        "lost_frames_per_minute_max": max((m["lost_frames"] for m in minutes if "lost_frames" in m), default=None)
        if hw else None,
        "response_time_us": app["response_time_us"],
    }
    checks = {
        "recorder: bus session of the deploy found": bus_start is not None,
        "recorder: no lost records": recorder["lost_records"] == 0,
        "recorder: one bus session in the window": recorder["sessions_started"] == 0,
        "recorder: woke <= receive <= send in every cycle": recorder["order_errors"] == 0,
        "recorder: constant planned period": recorder["irregular_periods"] == 0,
        f"recorder: at least {args.min_samples} cycles": recorder["records"] >= args.min_samples,
        f"application: at least {args.min_samples} edges": app["edges"] >= args.min_samples,
        "application: all 26 channels": app["channels"] == 26,
        "application: levels alternate in every channel": app["level_repeats"] == 0,
        "FORTE log present": dropped is not None,
    }
    if hw:
        checks[f"hw: at least {args.min_minutes:g} minutes"] = duration_s is not None and duration_s >= args.min_minutes * 60 - 60
        checks["hw: ethercat master read every minute"] = len(master) >= len(full_minutes) - 1
    if ecsim is not None:
        checks["sim: ecsim saw changes on every wire"] = ecsim.get("links_without_change") == 0
    report = {
        "schema": "etherlab-analysis/1",
        "run": run.name,
        "mode": mode,
        "window": {"bus_session_start_monotonic_ns": bus_start, "start_monotonic_ns": start_ns, "end_monotonic_ns": end_ns, "duration_s": duration_s,
                   "warmup_s": args.warmup_s},
        "results": results,
        "recorder": recorder,
        "wc_meaningful": hw,
        "application": app,
        "dropped_events": dropped,
        "ecsim": None if ecsim is None else {k: ecsim.get(k) for k in (
            "cycles", "late_cycles", "max_lateness_us", "work_avg_us", "work_max_us", "links",
            "links_without_change", "changes")},
        "per_minute": minutes,
        "plausibility": {"valid": all(checks.values()), "checks": checks},
    }
    if not hw:
        report["note"] = ("sim: FakeEtherCAT always reports a complete working counter and loses no frames, so "
                          "wc_incomplete_per_minute_max and lost_frames_per_minute_max are not meaningful and left out")
    (run / "analysis.json").write_text(json.dumps(report, indent=2) + "\n")
    print_report(report)
    return 0 if report["plausibility"]["valid"] else 2


if __name__ == "__main__":
    sys.exit(main())
