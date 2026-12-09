# Run script

`etherlab.sh` runs the benchmark: it starts FORTE with the bus cycle recorder (and ecsim on the simulated bus),
deploys `BenchmarkApp` of `EtherLab.sys`, measures, collects the files into a run directory and evaluates them with
`../analysis/analyze.py`. `deploy_sys.py` deploys what is mapped to one device of a system file over the FORTE
management protocol, as the IDE does; `--source-device` deploys the mapping of another device (on the real bus
`etherlab.sh` deploys the `ForteSim` mapping to `ForteHw`), `--dry-run` prints the flattened network.

## Requirements

- FORTE with `FORTE_IO`, `FORTE_COM_LOCAL`, `FORTE_MODULE_ETHERCAT`, `FORTE_MODULE_IEC61131`, `FORTE_MODULE_UTILS`
  and `FORTE_MODULE_CONVERT`.
- Simulated bus (`--mode sim`, device `ForteSim`, port 61500): a FORTE build with `FORTE_MODULE_ETHERCAT_FAKE`,
  which provides the launcher `forte-fakeethercat` (`--forte-build DIR`), against `libfakeethercat` of EtherLab
  1.7, and a built ecsim (`../ecsim`).
- Real bus (`--mode hw`, device `ForteHw`, port 61499): a working `forte.service` with the IgH master, FORTE linked
  dynamically against `libethercat.so.1`, and sudo.
- The recorder built with `../recorder/build.sh`.
- `Beckhoff EK11xx.xml`, `Beckhoff EL1xxx.xml` and `Beckhoff EL2xxx.xml` from the Beckhoff ESI download in
  `EtherLab/esi/` (not checked in).

## Start

```bash
cd EtherLab
./tools/run/etherlab.sh up --mode sim             # FORTE with recorder (and ecsim), new results/<time>-sim
./tools/run/etherlab.sh run --minutes 2 --mode sim  # deploy, measure, collect, evaluate
./tools/run/etherlab.sh down --mode sim
```

Instead of `run`, deploy `EtherLab.sys` from the IDE and end the measurement with `collect`. `status` shows the
state, `stop` ends the measurement, `collect RUN_DIR` evaluates an old run again; `--help` lists all options. On
the real bus, `up` adds a drop-in with the recorder to `forte.service` and restarts it; `down` removes it again.

Each run directory `results/<time>-<mode>/` (not checked in) contains `run.txt` (mode, commits, master library,
host, kernel, CPU, times of deploy and stop), `recorder.csv`, the 26 `bench_*.csv` with header, `forte.log`,
`analysis.json` and `report.txt`; on the simulated bus also the ecsim log and statistics, on the real bus
`master.log` (`ethercat master` once per minute).

## Check that it runs

- `status` shows FORTE and ecsim running and the ecsim state `running` (sim), or `Phase: Operation` (hw).
- After the deploy there are 26 CSV files, and they grow while the measurement runs.
- `report.txt` lists all results and no line `run not valid`; `etherlab.sh` then ends with exit code 0.
