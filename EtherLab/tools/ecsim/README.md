# ecsim: field side for FakeEtherCAT

ecsim simulates the EtherCAT devices behind a FORTE that runs against EtherLab FakeEtherCAT (`libfakeethercat`)
instead of the IgH master. It is a second process on the same FakeEtherCAT folder (`FAKE_EC_HOMEDIR`): it reads
the bus configuration FORTE activated, configures the same devices from the same ESI files with the directions
reversed, reads the outputs of FORTE and writes its inputs as given by a wiring file. `bench.wiring` connects the
26 loops of this project. The field side shares no code with FORTE, so it cannot hide faults of the EtherCAT module.

## Start

ecsim needs `libfakeethercat` of EtherLab 1.7 (branch `stable-1.7`); 1.6 cannot register PDO entries by position,
which FORTE does. Further packages: `librtipc`, `libtinyxml-dev`, `cmake`, `g++`. From the `EtherLab` folder:

```bash
cmake -S tools/ecsim -B tools/ecsim/build -DETHERLAB_PREFIX=/opt/etherlab-1.7
cmake --build tools/ecsim/build -j
```

`../run/etherlab.sh up --mode sim` starts ecsim before FORTE. By hand:

```text
ecsim --esi-dir DIR [--esi-dir DIR]... [--homedir DIR] [--master N] [--controller-name NAME]
      [--wiring FILE] [--period-us N] [--stats-dir DIR] [--stats-interval S] [--priority N] [--cpu N]
```

FakeEtherCAT connects the inputs of FORTE only to signals ecsim published before FORTE activated the bus. After a
topology change FORTE needs a second activation (deploy again); `etherlab.sh up` deploys and deletes the application
once for this.

Wiring file, one entry per line, `#` starts a comment:

```text
wire <pos>:<index>:<subindex> <pos>:<index>:<subindex>   output entry of FORTE -> input entry of FORTE
set  <pos>:<index>:<subindex> <value>                    input entry held at a constant value
```

## Check that it runs

`<homedir>/<master>/ecsim.status` shows `"state": "running"` and the number of devices;
`"controller_needs_reactivation": true` asks for a second deploy. The statistics in `--stats-dir`
(`ecsim-summary.json` every `--stats-interval` seconds, `ecsim-stats.json` with one entry per wire) give `cycles`,
`late_cycles` (cycles started more than half a period late), `max_lateness_us`, `work_avg_us`, `work_max_us`,
`links`, `links_without_change` and `changes`. While the application runs, `changes` grows and
`links_without_change` is 0.
