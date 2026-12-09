#!/usr/bin/env bash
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
# Runs the EtherLab benchmark: wiring (ecsim, sim only), FORTE with the bus cycle recorder, deploy, measurement,
# collection and evaluation. See README.md next to this script.
#
#   etherlab.sh up      [--mode sim|hw] [options]   sim: start ecsim and forte-fakeethercat, prime ecsim
#                                                   hw: recorder drop-in for forte.service, restart (sudo)
#   etherlab.sh deploy  [--mode sim|hw]             deploy EtherLab.sys (ForteSim mapping) without the IDE
#   etherlab.sh run     [--mode sim|hw] [--minutes N]   deploy, measure N minutes (default 5), collect
#   etherlab.sh status  [--mode sim|hw]             processes, bus, CSV sizes
#   etherlab.sh stop    [--mode sim|hw]             end the measurement (delete IoRt, then Logging: files closed)
#   etherlab.sh collect [--mode sim|hw] [RUN_DIR]   stop, copy CSVs with header, analyze.py, report
#   etherlab.sh down    [--mode sim|hw]             stop; sim: end FORTE and ecsim; hw: remove the drop-in, restart
#
# Options: --forte-build DIR (sim: build with forte-fakeethercat, default ~/forte-build-etherlab-sim; hw: build the
# installed FORTE came from, for run.txt, default ~/forte-build-etherlab-hw), --esi-dir DIR (Beckhoff ESIs, default
# EtherLab/esi), --period-us N (ecsim, default 250).
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tools=$root/tools
system=$root/EtherLab.sys
recorder=$tools/recorder/libec_recorder.so

cmd=${1:-}
shift || true
mode=sim
minutes=5
arg=""
forte_build=""
esi_dir=$root/esi
period_us=250
while [[ $# -gt 0 ]]; do
  case $1 in
    --mode) mode=$2; shift 2 ;;
    --minutes) minutes=$2; shift 2 ;;
    --forte-build) forte_build=$2; shift 2 ;;
    --esi-dir) esi_dir=$2; shift 2 ;;
    --period-us) period_us=$2; shift 2 ;;
    -h|--help) sed -n '17,31p' "$0"; exit 0 ;;
    *) arg=$1; shift ;;
  esac
done

case $mode in
  sim) port=61500; device=ForteSim; forte_build=${forte_build:-$HOME/forte-build-etherlab-sim} ;;
  hw) port=61499; device=ForteHw; forte_build=${forte_build:-$HOME/forte-build-etherlab-hw} ;;
  *) echo "etherlab: --mode sim or hw" >&2; exit 2 ;;
esac
state=${ETHERLAB_STATE:-$HOME/.local/state/etherlab}/$mode
home=$state/home
workdir=/run/forte-etherlab
recorder_dir=/var/tmp/forte-etherlab # recorder.csv: about 1.2 GB per hour at 250 us, too large for /run
dropin=/etc/systemd/system/forte.service.d/recorder.conf
installed_recorder=/usr/local/lib/etherlab/libec_recorder.so
mkdir -p "$state"

fail() { echo "etherlab: $*" >&2; exit 1; }
monotonic_ns() { python3 -c 'import time; print(time.monotonic_ns())'; }
current_run() { cat "$state/rundir" 2>/dev/null || true; }
alive() { [[ -f $state/$1.pid ]] && kill -0 "$(cat "$state/$1.pid")" 2>/dev/null; }
forte_pid() {
  if [[ $mode == sim ]]; then cat "$state/forte.pid"; else systemctl show forte.service -p MainPID --value; fi
}
note() { echo "$1=$2" >>"$(current_run)/run.txt"; }
asroot() { if [[ $mode == hw ]]; then sudo "$@"; else "$@"; fi; }

# Setup record: which code ran on which machine.
record_setup() {
  local run=$1 maps src
  maps=$(asroot cat "/proc/$(forte_pid)/maps")
  {
    echo "started=$(date --iso-8601=seconds)"
    echo "mode=$mode"
    echo "device=$device"
    echo "examples_commit=$(git -C "$root" rev-parse HEAD)$(git -C "$root" diff --quiet HEAD -- . || echo -dirty)"
    if [[ -f $forte_build/CMakeCache.txt ]]; then
      src=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$forte_build/CMakeCache.txt")
      echo "forte_source=$src"
      echo "forte_branch=$(git -C "$src" rev-parse --abbrev-ref HEAD)"
      echo "forte_commit=$(git -C "$src" rev-parse HEAD)"
    fi
    echo "libethercat=$(grep -m1 -o '/[^ ]*lib\(fake\)\?ethercat\.so[^ ]*' <<<"$maps")"
    if [[ $mode == sim ]]; then echo "ecsim_period_us=$period_us"; fi
    echo "host=$(hostname)"
    echo "kernel=$(uname -r)"
    echo "cpu=$(LC_ALL=C lscpu | sed -n 's/^Model name: *//p')"
    if [[ $mode == hw ]]; then ethercat slaves | sed 's/^/slave=/'; fi
  } >"$run/run.txt"
}

new_run() {
  local run
  run=$root/results/$(date +%Y-%m-%d_%H%M%S)-$mode
  mkdir -p "$run/csv"
  echo "$run" >"$state/rundir"
  echo "$run"
}

stop_measurement() {
  local run
  run=$(current_run)
  python3 "$here/deploy_sys.py" "$system" --device "$device" --port "$port" --undeploy
  if [[ -n $run ]] && ! grep -q '^measurement_stopped=' "$run/run.txt" 2>/dev/null; then
    note measurement_stopped "$(date --iso-8601=seconds)"
    note measurement_stopped_monotonic_ns "$(monotonic_ns)"
  fi
}

deploy() {
  local run status
  run=$(current_run)
  [[ -n $run && -f $run/run.txt ]] || fail "no run directory, run: $0 up --mode $mode"
  if [[ $mode == sim ]]; then
    rm -f "$run"/csv/bench_*.csv
  else
    sudo find "$workdir" -maxdepth 1 -name 'bench_*.csv' -delete
  fi
  note deploy_started_monotonic_ns "$(monotonic_ns)"
  if [[ $mode == sim ]]; then
    python3 "$here/deploy_sys.py" "$system" --device "$device" --port "$port" --wait-ecsim "$home"
    status=$(python3 -c "import json,sys; print(json.load(open(sys.argv[1])).get('controller_needs_reactivation'))" \
      "$home/0/ecsim.status")
    if [[ $status != False ]]; then
      echo "etherlab: ecsim published a new topology, deploying once more"
      python3 "$here/deploy_sys.py" "$system" --device "$device" --port "$port" --wait-ecsim "$home"
    fi
    kill -USR1 "$(cat "$state/ecsim.pid")"
  else
    python3 "$here/deploy_sys.py" "$system" --device "$device" --source-device ForteSim --port "$port"
  fi
  note deployed_monotonic_ns "$(monotonic_ns)"
  note deployed "$(date --iso-8601=seconds)"
  if [[ $mode == hw ]]; then
    # the IgH bus starts several seconds after the deploy (ESI catalog, devices to OP)
    for _ in $(seq 120); do
      grep -q 'Phase: Operation' <<<"$(ethercat master)" && break
      sleep 1
    done
    grep -q 'Phase: Operation' <<<"$(ethercat master)" || fail "the bus did not start within 120 s"
    sleep 1
  fi
}

collect() {
  local run=${arg:-$(current_run)} f
  [[ -n $run && -d $run ]] || fail "no run directory (pass one)"
  if [[ -z $arg ]]; then
    if [[ $mode == sim ]]; then
      # ecsim keeps running and counting after the undeploy: keep its summary of the measurement
      sleep 6 # one more ecsim summary interval
      cp "$run/ecsim/ecsim-summary.json" "$run/ecsim-summary.json" || true
    fi
    stop_measurement
    if [[ $mode == hw ]]; then
      sudo find "$workdir" -maxdepth 1 -name 'bench_*.csv' -exec cp -t "$run/csv" {} +
      sudo cp "$recorder_dir/recorder.csv" "$run/recorder.csv"
      sudo chown -R "$(id -u):$(id -g)" "$run"
      journalctl -u forte.service --since "$(sed -n 's/^started=//p' "$run/run.txt")" -o cat >"$run/forte.log"
    fi
  fi
  for f in "$run"/csv/bench_*.csv; do
    [[ -e $f ]] || fail "no CSV files in $run/csv"
    cat "$tools/analysis/csv_header" "$f" >"$run/$(basename "$f")"
  done
  echo "collected=$(date --iso-8601=seconds)" >>"$run/run.txt"
  echo "etherlab: results in $run"
  python3 "$tools/analysis/analyze.py" "$run" | tee "$run/report.txt"
}

sim_up() {
  local launcher=$forte_build/forte-fakeethercat devices lib run ecsim
  ecsim=${ECSIM:-$tools/ecsim/build/ecsim}
  [[ -x $launcher ]] || fail "no $launcher (FORTE built with FORTE_MODULE_ETHERCAT_FAKE, --forte-build)"
  [[ -x $ecsim ]] || fail "no ecsim at $ecsim (see tools/ecsim/README.md)"
  [[ -f $recorder ]] || fail "no $recorder (run tools/recorder/build.sh)"
  lib=$(readlink -f "$forte_build/fake-ethercat/libethercat.so.1")
  [[ $lib =~ libfakeethercat\.so\.1\.([0-9]+) && ${BASH_REMATCH[1]} -ge 3 ]] ||
    fail "$lib is not libfakeethercat of EtherLab 1.7 (.so.1.3 or newer); 1.6 cannot register PDOs by position"
  if alive forte || alive ecsim; then fail "already running, run: $0 down --mode sim"; fi
  devices=$(dirname "$(readlink -f "$forte_build/forte")")/devices
  mkdir -p "$devices"
  for esi in "Beckhoff EK11xx.xml" "Beckhoff EL1xxx.xml" "Beckhoff EL2xxx.xml"; do
    if [[ -f $esi_dir/$esi ]]; then cp "$esi_dir/$esi" "$devices/"; fi
    [[ -f $devices/$esi ]] || fail "missing $esi in $esi_dir (Beckhoff ESI download, see tools/run/README.md)"
  done
  run=$(new_run)
  rm -rf "$home"
  mkdir -p "$home"
  env -u LD_PRELOAD FAKE_EC_HOMEDIR="$home" nohup "$ecsim" --homedir "$home" --esi-dir "$devices" \
    --wiring "$tools/ecsim/bench.wiring" --period-us "$period_us" --stats-dir "$run/ecsim" \
    >"$run/ecsim.log" 2>&1 &
  echo $! >"$state/ecsim.pid"
  (cd "$run/csv" && LD_PRELOAD=$recorder EC_RECORDER_FILE=$run/recorder.csv FAKE_EC_HOMEDIR=$home \
    exec nohup "$launcher" -c "0.0.0.0:$port" >"$run/forte.log" 2>&1) &
  echo $! >"$state/forte.pid"
  sleep 1
  if ! alive forte || ! alive ecsim; then
    sim_down
    fail "start failed, see $run/forte.log and $run/ecsim.log"
  fi
  record_setup "$run"
  # FakeEtherCAT connects FORTE's inputs only to signals ecsim published before the bus was activated. One
  # deploy/undeploy here makes ecsim publish this topology, so the first deploy from the IDE works directly.
  echo "etherlab: priming ecsim with the bus topology ..."
  python3 "$here/deploy_sys.py" "$system" --device "$device" --port "$port" --wait-ecsim "$home"
  python3 "$here/deploy_sys.py" "$system" --device "$device" --port "$port" --undeploy >/dev/null
  rm -f "$run"/csv/bench_*.csv
  echo "etherlab: run directory $run; forte-fakeethercat on port $port, ecsim running"
  echo "etherlab: deploy EtherLab.sys to ForteSim from the IDE or with: $0 deploy (or run --minutes N)"
}

sim_down() {
  for p in forte ecsim; do
    if alive $p; then
      kill "$(cat "$state/$p.pid")" || true
      for _ in $(seq 50); do alive $p || break; sleep 0.1; done
    fi
    rm -f "$state/$p.pid"
  done
}

hw_up() {
  local pid maps run
  [[ -f $recorder ]] || fail "no $recorder (run tools/recorder/build.sh)"
  sudo install -D -m 644 "$recorder" "$installed_recorder"
  sudo mkdir -p "$recorder_dir"
  printf '%s\n' '[Service]' '# EtherLab benchmark (4diac-examples EtherLab/tools/run/etherlab.sh): bus cycle recorder,' \
    '# CSV files of the application in memory (tmpfs /run). Removed by etherlab.sh down --mode hw.' \
    "RuntimeDirectory=$(basename "$workdir")" "WorkingDirectory=$workdir" \
    "Environment=LD_PRELOAD=$installed_recorder" "Environment=EC_RECORDER_FILE=$recorder_dir/recorder.csv" |
    sudo tee "$dropin" >/dev/null
  sudo systemctl daemon-reload
  sudo systemctl restart forte.service
  sleep 2
  pid=$(forte_pid)
  maps=$(sudo cat "/proc/$pid/maps")
  grep -q libec_recorder.so <<<"$maps" || fail "forte.service did not load the recorder (static binary?)"
  grep -q 'libethercat\.so' <<<"$maps" ||
    fail "FORTE does not load libethercat.so.1 dynamically, the recorder cannot see the bus cycle"
  ! grep -q libfakeethercat <<<"$maps" || fail "forte.service loads libfakeethercat, not the IgH master"
  run=$(new_run)
  record_setup "$run"
  echo "etherlab: forte.service runs with the recorder (pid $pid), run directory $run"
}

case $cmd in
  up)
    if [[ $mode == sim ]]; then sim_up; else hw_up; fi
    ;;
  deploy)
    deploy
    ;;
  run)
    [[ -n $(current_run) ]] || fail "run: $0 up --mode $mode first"
    deploy
    sleep 6 # analyze.py cuts the first 5 s of the bus session
    echo "etherlab: measuring $minutes min ..."
    if [[ $mode == hw ]]; then
      { echo "minute=0 t=$(date --iso-8601=seconds)"; ethercat master; } >"$(current_run)/master.log"
    fi
    for ((m = 1; m <= minutes; m++)); do
      sleep 60
      if [[ $mode == hw ]]; then
        { echo "minute=$m t=$(date --iso-8601=seconds)"; ethercat master; } >>"$(current_run)/master.log"
      elif ! alive forte || ! alive ecsim; then
        fail "FORTE or ecsim ended during the measurement"
      fi
    done
    collect
    ;;
  status)
    if [[ $mode == sim ]]; then
      for p in forte ecsim; do
        if alive $p; then echo "$p: running (pid $(cat "$state/$p.pid"))"; else echo "$p: stopped"; fi
      done
      cat "$home/0/ecsim.status" 2>/dev/null || true
    else
      systemctl status forte.service --no-pager | sed -n '1,5p'
      ethercat master | sed -n 's/^ *\(Phase\|Active\|Lost frames\):/\1:/p'
    fi
    run=$(current_run)
    if [[ -n $run ]]; then
      echo "run directory: $run"
      echo "CSV files: $(find "$run/csv" "$workdir" -maxdepth 1 -name 'bench_*.csv' 2>/dev/null | wc -l)"
    fi
    ;;
  stop)
    stop_measurement
    ;;
  collect)
    collect
    ;;
  down)
    if [[ $mode == sim ]]; then
      alive forte && stop_measurement
      sim_down
    else
      stop_measurement || true
      sudo rm -f "$dropin"
      sudo systemctl daemon-reload
      sudo systemctl restart forte.service
    fi
    rm -f "$state/rundir"
    echo "etherlab: $mode stopped"
    ;;
  *)
    sed -n '17,31p' "$0" >&2
    exit 2
    ;;
esac
