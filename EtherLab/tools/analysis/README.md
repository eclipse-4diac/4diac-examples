# Analysis

`analyze.py` evaluates one run directory of `../run/etherlab.sh`. It reads `run.txt`, `recorder.csv`, the
`bench_*.csv` files, `forte.log` and, depending on the mode, `ecsim-summary.json` or `master.log`. It writes
`analysis.json` into the run directory and prints a report: every result, the wake-up latency, send period deviation
and overhead of the recorder, and every failed plausibility check. It does not judge the results.

Only the measurement window counts: from 5 s after the start of the measured bus session (`--warmup-s`) to the stop
of the measurement. Percentiles are nearest-rank over 0.1 µs bins. A run is valid when the recorder lost no
records, there is one bus session in the window, every cycle has wake-up ≤ receive ≤ send, the period is constant,
there are at least 100 000 cycles and 100 000 edges (`--min-samples`), all 26 channels have alternating levels, the
FORTE log is there, on the simulated bus every wire changed, and on the real bus the run lasted at least 60 minutes
(`--min-minutes`) with `ethercat master` read every minute.

`csv_header` is the header line `etherlab.sh collect` puts in front of the CSV files of the application, which
writes none.

## Start

From the `EtherLab` folder:

```bash
python3 tools/analysis/analyze.py results/<run>
```

`etherlab.sh collect` calls it and saves the report as `report.txt`. Exit code 0 means the run is valid, 2 that a
plausibility check failed.

## Check that it runs

From the `EtherLab` folder:

```bash
python3 -m unittest discover tools/analysis
```

The tests generate small run directories and check the results, the plausibility checks and the report.
