# Bus cycle recorder

`libec_recorder.so` is loaded into FORTE with `LD_PRELOAD`; FORTE is not changed. It wraps `clock_nanosleep`,
`ecrt_master_receive` and `ecrt_master_send` of the EtherCAT master library (IgH `libethercat` or
`libfakeethercat`) and writes one line per bus cycle to the file in `EC_RECORDER_FILE`: planned and actual wake-up,
receive, send, the recorder's own overhead, working counter and its state, all on `CLOCK_MONOTONIC`. The columns
are described at the top of `ec_recorder.c`.

A writer thread empties a ring buffer into the file, so the bus thread never waits for the file; a gap in `seq`
shows lost records. The first thread that calls `ecrt_master_receive` is the bus thread; when it ends, the next one
takes over and starts a new session (a line with `planned_ns` 0), so one file covers several deploys.

## Start

```bash
./build.sh                             # ecrt.h from /usr/include
./build.sh /opt/etherlab-1.7/include   # or from another EtherLab prefix
```

One build works with both master libraries. `../run/etherlab.sh up` loads it into FORTE; by hand:

```bash
LD_PRELOAD=$PWD/libec_recorder.so EC_RECORDER_FILE=/tmp/recorder.csv forte -c localhost:61499
```

FORTE must be linked dynamically against `libethercat.so.1`, otherwise the recorder sees no bus cycle.

## Check that it runs

`recorder.csv` is created at the first bus cycle, when an application with an `ECController` starts, and grows by
one line per bus cycle (4000 lines per second at 250 µs). `../analysis/analyze.py` reports lost records and checks the
order of the times in every cycle.
