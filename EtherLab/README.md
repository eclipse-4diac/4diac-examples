# EtherLab

EtherCAT examples for 4diac IDE and 4diac FORTE on the IgH EtherCAT master, one system per topic. This file gives a short abstract per system; the details are in the comment blocks of each system in 4diac IDE. The EtherCAT device types in `Type Library` are generated with the 4diac IDE ESI importer from the Beckhoff ESI files (the EtherCAT device descriptions published by Beckhoff) and are shared by all systems.

## BusFaultRecovery

Shows how an application reacts to EtherCAT bus faults, such as a pulled cable, with the `ECController` outputs `BUSSTATE` and `BUSSTATUS`. By default the bus recovers by itself; the applications show automatic recovery, a fail state with safe values until an acknowledge, and holding the bus cycle until an acknowledge. The application `RecoveryTest` comes with a hardware test case for a cable pull.
