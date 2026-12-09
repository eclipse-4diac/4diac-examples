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
"""Tests of analyze.py (results, plausibility, report) on small generated run directories.

Run from the EtherLab folder: python3 -m unittest discover tools/analysis
"""
from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ANALYZE = HERE / "analyze.py"
HEADER = (HERE / "csv_header").read_text()

PERIOD = 1_000_000
PER_SECOND = 1_000_000_000 // PERIOD
START = 1_000_000_000_000  # deploy, CLOCK_MONOTONIC ns
WARMUP_S = 1
MIN_SAMPLES = 1000


def make_run(base: Path, mode: str = "sim", minutes: int = 1, missed_at: int | None = None,
             gap_at: int | None = None, lost_frames: tuple[int, ...] = (), dropped: int = 0,
             bus_delay_s: int = 0) -> Path:
    """A run directory like etherlab.sh collect writes it: cycles of 1 ms, 26 channels with an edge every 20 ms.

    The bus session starts at START. With bus_delay_s the deploy ends that long before (IgH master) and the
    working counter is incomplete in the first 100 cycles; without it run.txt has no deploy (IDE)."""
    run = base / f"run-{mode}"
    run.mkdir()
    cycles = (minutes * 60 + WARMUP_S + 1) * PER_SECOND
    end = START + cycles * PERIOD
    deploy = (f"deploy_started_monotonic_ns={START - (bus_delay_s + 1) * 1_000_000_000}\n"
              f"deployed_monotonic_ns={START - bus_delay_s * 1_000_000_000}\n") if bus_delay_s else ""
    (run / "run.txt").write_text(f"mode={mode}\n{deploy}measurement_stopped_monotonic_ns={end}\n")
    with (run / "recorder.csv").open("w") as f:
        f.write("seq,planned_ns,woke_ns,recv_ns,send_ns,state_call_ns,wc,wc_state\n")
        f.write(f"0,0,0,{START - 50_000},{START - 20_000},200,6,2\n")
        seq = 1
        for i in range(1, cycles):
            planned = START + i * PERIOD
            work = 30_000 + (i % 10) * 1000  # 30..39 µs
            if i == missed_at:
                work = PERIOD + 10_000
            if i == gap_at:
                seq += 3
            wc_state = 1 if bus_delay_s and i <= 100 else 2
            f.write(f"{seq},{planned},{planned + 10_000},{planned + 11_000},{planned + 10_000 + work},200,6,"
                    f"{wc_state}\n")
            seq += 1
    for channel in range(1, 27):
        lines = [HEADER]
        for k in range(0, (end - START) // 20_000_000):
            t_us = (START + k * 20_000_000) // 1000 + 500
            lines.append(f"{t_us}; 'EL2809.{channel}->EL1809.{channel}'; {'TRUE' if k % 2 == 0 else 'FALSE'}; "
                         f"{400 + k % 100}; \n")
        (run / f"bench_EL2809_EL1809_ch{channel:02d}.csv").write_text("".join(lines))
    (run / "forte.log").write_text("External event queue is full, external event dropped!\n" * dropped)
    if mode == "hw":
        total, tx, blocks = 0, 0, []
        for minute in range(minutes + 1):
            total += lost_frames[minute - 1] if 0 < minute <= len(lost_frames) else 0
            tx += 60 * PER_SECOND if minute else 0
            blocks.append(f"minute={minute} t=x\nMaster0\n  Ethernet devices:\n    Main: x\n      Tx errors:   0\n"
                          f"    Common:\n      Tx frames:   {tx}\n      Lost frames: {total}\n")
        (run / "master.log").write_text("".join(blocks))
    return run


def run_analyze(run: Path, minutes: float = 1) -> tuple[int, dict, list[str]]:
    """Exit code, analysis.json and the first word of every report line after the title."""
    out = subprocess.run([sys.executable, ANALYZE, run, "--warmup-s", str(WARMUP_S), "--min-samples",
                          str(MIN_SAMPLES), "--min-minutes", str(minutes)], capture_output=True, text=True)
    if out.returncode not in (0, 2):
        raise RuntimeError(out.stderr)
    report = json.loads((run / "analysis.json").read_text())
    return out.returncode, report, [line.split()[0] for line in out.stdout.splitlines()[1:]]


def analyze(run: Path, minutes: float = 1) -> dict:
    return run_analyze(run, minutes)[1]


class AnalysisTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name)

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_valid_run(self) -> None:
        report = analyze(make_run(self.base))
        self.assertTrue(report["plausibility"]["valid"], report["plausibility"])
        processing = report["results"]["processing_time_us"]
        self.assertEqual((processing["p90"], processing["max"]), (38.1, 39.0))  # upper edge of the 0.1 µs bin
        self.assertEqual(report["results"]["missed_cycles"], 0)
        self.assertEqual(report["application"]["channels"], 26)
        self.assertEqual(report["results"]["channel_sample_spread"], 0)
        self.assertIsNone(report["results"]["wc_incomplete_per_minute_max"])

    def test_window_starts_with_the_bus_session(self) -> None:
        report = analyze(make_run(self.base, mode="hw", bus_delay_s=10))
        self.assertTrue(report["plausibility"]["valid"], report["plausibility"])
        self.assertEqual(report["window"]["start_monotonic_ns"], START - 50_000 + WARMUP_S * 1_000_000_000)
        self.assertEqual(report["results"]["wc_incomplete_per_minute_max"], 0)

    def test_missed_cycle(self) -> None:
        report = analyze(make_run(self.base, missed_at=5000))
        self.assertEqual(report["results"]["missed_cycles"], 1)
        self.assertEqual(report["results"]["processing_time_us"]["max"], 1010.0)

    def test_lost_records_make_the_run_invalid(self) -> None:
        code, report, lines = run_analyze(make_run(self.base, gap_at=5000))
        self.assertEqual(report["recorder"]["lost_records"], 3)
        self.assertFalse(report["plausibility"]["valid"])
        self.assertEqual(code, 2)
        self.assertIn("run", lines)

    def test_hw_per_minute(self) -> None:
        report = analyze(make_run(self.base, mode="hw", minutes=2, lost_frames=(0, 4), dropped=2), minutes=2)
        self.assertTrue(report["plausibility"]["valid"], report["plausibility"])
        self.assertEqual([m.get("lost_frames") for m in report["per_minute"][:2]], [0, 4])
        self.assertEqual(report["results"]["lost_frames_per_minute_max"], 4)
        self.assertEqual(report["results"]["wc_incomplete_per_minute_max"], 0)
        self.assertEqual(report["results"]["dropped_input_events"], 2)

    def test_report(self) -> None:
        code, _, lines = run_analyze(make_run(self.base, mode="hw"))
        self.assertEqual(code, 0)
        self.assertIn("missed_cycles:", lines)
        self.assertEqual(lines.count("recorder"), 3)
        self.assertNotIn("run", lines)


if __name__ == "__main__":
    unittest.main()
