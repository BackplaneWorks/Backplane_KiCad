#!/bin/bash
# Real Xvfb captures of the Multi-Board Design UI, driven through the built KiCad project manager
# with keyboard shortcuts (xdotool) and grabbed from the X server (ffmpeg x11grab).
#
#   capture_ui.sh <kicad install prefix> <fixture dir> <output dir>
#
# Needs Xvfb, twm, xdotool and ffmpeg.  The fixture is copied to a temporary folder first, so the
# ECO steps never touch the checked-in files.
set -u
STAGE=${1:?install prefix}; FIXTURE=${2:?fixture}; OUT=${3:?output dir}
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
export LD_LIBRARY_PATH="$STAGE/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
WORK=$(mktemp -d /tmp/mbcap.XXXXXX)
cp -r "$FIXTURE" "$WORK/design"
export KICAD_CONFIG_HOME="$WORK/config"
mkdir -p "$KICAD_CONFIG_HOME"
cp -r "$HERE/config-seed/." "$KICAD_CONFIG_HOME/"
DISP=:$(( 90 + RANDOM % 9 ))
W=1600; H=1000
Xvfb "$DISP" -screen 0 ${W}x${H}x24 -nolisten tcp >/dev/null 2>&1 &
XPID=$!
export DISPLAY=$DISP
sleep 1
twm -display "$DISP" -f "$HERE/twmrc" >/dev/null 2>&1 &
WMPID=$!
KPID=
cleanup() { [ -n "$KPID" ] && kill $KPID 2>/dev/null; sleep 1; [ -n "$KPID" ] && kill -9 $KPID 2>/dev/null; kill $WMPID $XPID 2>/dev/null; rm -rf "$WORK"; }
trap cleanup EXIT

shot() { sleep 1; ffmpeg -loglevel error -y -f x11grab -video_size ${W}x${H} -i "$DISP" -frames:v 1 "$OUT/$1.png" && echo "captured $OUT/$1.png"; }
waitwin() { for i in $(seq 1 ${2:-60}); do w=$(xdotool search --onlyvisible --name "$1" 2>/dev/null | tail -1); [ -n "$w" ] && { echo "$w"; return 0; }; sleep 1; done; echo "timeout waiting for '$1'" >&2; return 1; }
gonewin() { for i in $(seq 1 ${2:-20}); do [ -z "$(xdotool search --onlyvisible --name "$1" 2>/dev/null)" ] && return 0; sleep 1; done; return 1; }
focus() { xdotool windowraise "$1" 2>/dev/null; xdotool windowfocus --sync "$1" 2>/dev/null; sleep 0.7; }
key() { xdotool key --clearmodifiers "$@"; }
place() { xdotool windowmove "$1" "$2" "$3"; [ $# -ge 5 ] && xdotool windowsize "$1" "$4" "$5"; sleep 1; }
# Close a dialog the way a person would: click its bottom-right "Close" button.
closedlg() {
    focus "$1"
    eval "$(xdotool getwindowgeometry --shell "$1")"
    xdotool mousemove --window "$1" $(( WIDTH - 55 )) $(( HEIGHT - 26 )) click 1
    gonewin "$2" 6 || { focus "$1"; key Escape; gonewin "$2" 6; }
}

"$STAGE/bin/kicad" "$WORK/design/sensor_system.kicad_pro" > "$OUT/kicad.log" 2>&1 &
KPID=$!

MGR=$(waitwin "KiCad" 90) || exit 1
sleep 4
place "$MGR" 0 0 1240 820
shot 01-project-manager

# Tools > Multi-Board Design (Ctrl+Shift+B) opens the project's .kicad_mbsch
focus "$MGR"; key ctrl+shift+b
MB=$(waitwin "Multi-Board Design" 90) || exit 1
place "$MB" 0 0 $W $(( H - 24 ))
sleep 3
shot 02-system-schematic-stale

# Import Changes: preview with Add / Remove / Update rows, then apply the checked actions
focus "$MB"; key ctrl+shift+i
ECO=$(waitwin "Import Changes" 60) || exit 1
place "$ECO" 90 120
shot 03-eco-import-preview
focus "$ECO"; key Return; sleep 3
shot 04-eco-import-applied
closedlg "$ECO" "Import Changes"

focus "$MB"; key Home; sleep 2
shot 05-system-schematic

# Connection Manager with every pin of every connection, statuses and ERC findings
focus "$MB"; key ctrl+shift+m
CM=$(waitwin "Connection Manager" 60) || exit 1
place "$CM" 70 60
shot 06-connection-manager
closedlg "$CM" "Connection Manager" || { shot debug-cm-not-closed; xdotool getwindowgeometry "$CM"; }

# Update Child Boards: the reverse ECO, previewed then written into the child .kicad_pcb

focus "$MB"; key ctrl+shift+p
UP=$(waitwin "Update Child Boards" 60) || exit 1
place "$UP" 90 120
shot 07-eco-update-child-boards-preview
focus "$UP"; key Return; sleep 4
shot 08-eco-update-child-boards-applied
closedlg "$UP" "Update Child Boards"
focus "$MB"; sleep 2
shot 09-system-schematic-after-update

# 3D Assembly: child boards exported with KiCad's STEP exporter, mated and checked
focus "$MB"; key alt+3
sleep ${MB_3D_WAIT:-45}
shot 10-3d-assembly

echo done
