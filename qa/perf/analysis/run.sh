#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Usage: run.sh SNAPSHOT_ROOT BUILD_DIR RUN_NAME
set -euo pipefail
umask 077
unset WAYLAND_DISPLAY DISPLAY
ulimit -c 0
export KPERF_VIRTUAL_DISPLAY=1 LC_ALL=C.UTF-8 PYTHONDONTWRITEBYTECODE=1
perf_dir=$(cd "$(dirname "$0")/.." && pwd)
root=$(realpath "$1")
build=$(realpath "$2")
name=$3
[[ "$name" =~ ^[[:alnum:]_-]+$ ]]
run=$root/$name
mkdir -p "$run"
display=(xvfb-run -a -s '-screen 0 1920x1080x24 -nolisten tcp +extension GLX')
status=0
for suite in core exports libraries interaction; do
    case "$suite" in
        core) stages=(pcb_load sch_load connectivity ratsnest fill drc_engine);;
        exports) stages=(drill gerbers svg pdf erc drc_cli render step opengl);;
        libraries) stages=(sym_table fp_table sym_search fp_search);;
        interaction) stages=(shove walkaround);;
    esac
    # bench.py runs matching stages in its fixed order. Keep assertion evidence.
    "${display[@]}" python3 "$perf_dir/bench.py" "$root" "$build" "$name" \
        --projects jetson miner hubble libraries --keep-going --stages "${stages[@]}" || status=1
done
"${display[@]}" python3 "$perf_dir/analysis/supplement.py" "$run" "$build" || status=1
python3 "$perf_dir/report.py" "$run" || status=1
python3 "$perf_dir/analysis/audit.py" "$run" || status=1
python3 "$perf_dir/analysis/stability.py" "$run"
python3 "$perf_dir/analysis/trials.py" "$run"
python3 "$perf_dir/analysis/summary.py" "$run"
exit "$status"
