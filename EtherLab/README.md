# EtherLab

EtherCAT examples for 4diac IDE and 4diac FORTE on the IgH EtherCAT master and on EtherLab FakeEtherCAT. The system
`EtherLab.sys` holds two topics, each with its own applications and devices; this file gives a short abstract per
topic, the details are in the comment blocks of each application in 4diac IDE. The EtherCAT device types in
`Type Library` are generated with the 4diac IDE ESI importer from the Beckhoff ESI files (the EtherCAT device
descriptions published by Beckhoff) and are shared by all applications. All devices except `ForteSim` use
`localhost:61499`: deploy one device at a time.

## Bus fault recovery

Shows how an application reacts to EtherCAT bus faults, such as a pulled cable, with the `ECController` outputs
`BUSSTATE` and `BUSSTATUS`. By default the bus recovers by itself; the applications `RecoveryTest`, `Latch`, `Hold`
and `BusStateBranch`, each on its own device, show automatic recovery, a fail state with safe values until an
acknowledge, holding the bus cycle until an acknowledge and a reaction chosen by the `BUSSTATE` number. The
application `RecoveryTest` comes with a hardware test case for a cable pull. Tested on a Raspberry Pi 4 with the
IgH EtherCAT master 1.6 (generic driver) and EK1100, EL1008 and EL2008.

## Loop latency benchmark

Measures the EtherCAT module of 4diac FORTE on a small bus of Beckhoff terminals, either on the real bus or on a
simulated one. Each output of three terminal pairs is wired to the input with the same channel number, and each of
these 26 loops is measured. The application uses standard function blocks only; FORTE is measured from outside,
without code that only serves the measurement. The suite measures and reports, it does not judge the results.

### What is measured

- **Real-time cycle jitter:** the processing time of the FORTE bus thread per cycle, from waking up to sending the
  frame (p90, p99, p99.99, maximum), missed cycles and dropped input events.
- **Bus synchronisation** (real bus only): cycles with an incomplete working counter and lost frames per minute.
- **Determinism:** the response time from an output written to the process image to the changed input reported
  by the wired loop (p90, p99, p99.99, maximum).

### Contents

The application `BenchmarkApp` in `EtherLab.sys`: the subapp `EtherCatBus` configures the controller and the
terminals; one `LoopLatency` per channel toggles the output and measures the loop, one `LoopLog` per channel writes
the edges to a CSV file. The devices `ForteSim` (simulated bus, default mapping) and `ForteHw` (real bus) are
prepared. The comments in the application and in the subapp types explain it.

The tools used for the measurements are in `tools/`, each with a short README:

| Folder | Content |
| --- | --- |
| [tools/run](tools/run/README.md) | `etherlab.sh` starts, measures, collects and evaluates a run; `deploy_sys.py` deploys without the IDE |
| [tools/recorder](tools/recorder/README.md) | records every bus cycle at the interface to the EtherCAT master library (`LD_PRELOAD`) |
| [tools/analysis](tools/analysis/README.md) | evaluates a run directory and prints the results |
| [tools/ecsim](tools/ecsim/README.md) | field side of the simulated bus: the terminals and the 26 wires |

### Tested hardware

Intel Core i5-1235U, Debian 13 with a PREEMPT_RT kernel, IgH EtherCAT master 1.6 with an Intel I226-V; bus with
EK1100, EL1002, EL2002, EL1008, EL2008, EL1809 and EL2809. The simulated bus ran on the same PC with EtherLab
`libfakeethercat` 1.7 and ecsim.
