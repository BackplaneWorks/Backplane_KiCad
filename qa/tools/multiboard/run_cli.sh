#!/bin/bash
# kicad-cli multiboard on the fixture: ERC (report + json), netlist, BOM, ECO preview,
# unified STEP and a PNG render.   run_cli.sh <kicad install prefix> <fixture dir> <output dir>
set -u
STAGE=${1:?install prefix}; FIXTURE=${2:?fixture}; OUT=${3:?output dir}
mkdir -p "$OUT"
export LD_LIBRARY_PATH="$STAGE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
WORK=$(mktemp -d /tmp/mbcli.XXXXXX)
trap 'rm -rf "$WORK"' EXIT
cp -r "$FIXTURE" "$WORK/design"
export KICAD_CONFIG_HOME="$WORK/config"
mkdir -p "$KICAD_CONFIG_HOME"
cp -r "$(dirname "$0")/config-seed/." "$KICAD_CONFIG_HOME/"
CLI="$STAGE/bin/kicad-cli"
D="$WORK/design"
run() { echo "\$ kicad-cli $*" ; "$CLI" "$@"; echo "[exit $?]"; echo; }
{
run multiboard eco "$D/sensor_system.kicad_mbsch"
run multiboard eco "$D/sensor_system.kicad_mbsch" --apply
run multiboard erc "$D/sensor_system.kicad_mbsch" --exit-code-violations
run multiboard erc "$D/sensor_system.kicad_mbasm" --format json -o "$OUT/erc.json"
run multiboard erc "$D/sensor_system.kicad_mbasm" -o "$OUT/erc.rpt"
cat "$OUT/erc.rpt"; echo
run multiboard eco "$D/sensor_system.kicad_mbsch" --update-children
run multiboard netlist "$D/sensor_system.kicad_mbsch" -o "$OUT/system.net"
run multiboard bom "$D/sensor_system.kicad_mbsch" -o "$OUT/connections_bom.csv"
cat "$OUT/connections_bom.csv"; echo
run multiboard export-step "$D/sensor_system.kicad_mbasm" -o "$OUT/sensor_system_assembly.step"
run multiboard render "$D/sensor_system.kicad_mbasm" -o "$OUT/assembly_render.png" --width 1600 --height 1000
run multiboard render "$D/sensor_system.kicad_mbasm" -o "$OUT/assembly_render_side.png" --width 1600 --height 1000 --yaw -90 --pitch 4
cp "$D/sensor_system.kicad_mbsch" "$OUT/sensor_system.imported.kicad_mbsch"
} 2>&1 | tee "$OUT/cli.log"
