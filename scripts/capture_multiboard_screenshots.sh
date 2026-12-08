#!/usr/bin/env bash
# Reproducible Xvfb screenshot capture script for Backplane_KiCad Multi-Board UI
set -euo pipefail

BUILD_DIR="${1:-/data/kicad-test/build-mb-p3-neon}"
OUT_DIR="${2:-/data/kicad-test/screenshots-p3-neon}"
WORKTREE="$(cd "$(dirname "$0")/.." && pwd)"
FIXTURE="$WORKTREE/demos/multiboard-mezzanine"
KICAD_BIN="$BUILD_DIR/kicad/kicad"

mkdir -p "$OUT_DIR"

# Run inside bwrap with the read-only /usr overlay so Xvfb, xdotool, and built KiCad libs resolve cleanly
run_xvfb_capture() {
    local out_png="$1"
    local wait_sec="$2"
    local mb_action="$3"
    local target_file="$4"
    local win_title_re="$5"
    local win_w="${6:-}"
    local win_h="${7:-}"

    echo "[capture] $out_png (action=${mb_action:-none}) -> $target_file"
    bwrap --ro-bind / / \
        --bind "$WORKTREE" "$WORKTREE" \
        --bind "$BUILD_DIR" "$BUILD_DIR" \
        --bind "$OUT_DIR" "$OUT_DIR" \
        --bind /tmp /tmp \
        --dev-bind /dev /dev \
        --proc /proc \
        --overlay-src /usr \
        --overlay-src /data/kicad-test/build-mb-p1-astra/sdk/usr \
        --overlay-src /data/kicad-test/tools-p3-neon/root/usr \
        --ro-overlay /usr \
        env HOME="$OUT_DIR/fake-home" \
            XDG_CONFIG_HOME="$OUT_DIR/fake-home/.config" \
            XDG_DATA_HOME="$OUT_DIR/fake-home/.local/share" \
            KICAD_CONFIG_HOME="$OUT_DIR/fake-home/.config/kicad" \
            LIBGL_ALWAYS_SOFTWARE=1 \
            GDK_BACKEND=x11 \
            BACKPLANE_MB_ACTION="$mb_action" \
            LD_LIBRARY_PATH="$BUILD_DIR/common:$BUILD_DIR/common/gal:$BUILD_DIR/api:$BUILD_DIR/3d-viewer/3d_cache/sg:$BUILD_DIR/plugins/3d:$BUILD_DIR/libs/core:$BUILD_DIR/libs/kiplatform:$BUILD_DIR/libs/kimath:$BUILD_DIR/libs/sexpr:$BUILD_DIR/kicad:/usr/lib/x86_64-linux-gnu" \
        bash -c '
            set -euo pipefail
            mkdir -p "$HOME/.config/kicad/10.99"
            cat > "$HOME/.config/kicad/10.99/kicad_common.json" << "JSON"
{
  "appearance": { "color_theme": "_builtin_default" },
  "do_not_show_again": {
    "data_collection_prompt": true,
    "update_check_prompt": true
  },
  "system": { "first_run_shown": true }
}
JSON
            cat > "$HOME/.config/kicad/10.99/kicad.json" << "JSON"
{
  "aui": { "show_git_commit_pane": false }
}
JSON
            echo "(sym_lib_table (version 7))" > "$HOME/.config/kicad/10.99/sym-lib-table"
            echo "(fp_lib_table (version 7))" > "$HOME/.config/kicad/10.99/fp-lib-table"
            echo "(design_block_lib_table (version 7))" > "$HOME/.config/kicad/10.99/design-block-lib-table"
            DISP=":98"
            rm -f /tmp/.X98-lock /tmp/.X11-unix/X98 2>/dev/null || true
            Xvfb "$DISP" -screen 0 1440x900x24 -ac +extension GLX +render -noreset >/dev/null 2>&1 &
            XVFB_PID=$!
            trap "kill $XVFB_PID 2>/dev/null || true" EXIT
            sleep 1.2
            export DISPLAY="$DISP"
            "'"$KICAD_BIN"'" "'"$target_file"'" >/dev/null 2>&1 &
            APP_PID=$!
            sleep "'"$wait_sec"'"
            # Focus, resize (if requested), and position the target window
            WID=""
            if [ -n "'"$win_title_re"'" ]; then
                WID=$(xdotool search --onlyvisible --name "'"$win_title_re"'" 2>/dev/null | tail -1 || true)
            fi
            if [ -z "$WID" ]; then
                WID=$(xdotool search --onlyvisible --pid "$APP_PID" 2>/dev/null | tail -1 || true)
            fi
            if [ -n "$WID" ]; then
                xdotool windowactivate "$WID" 2>/dev/null || true
                if [ -n "'"$win_w"'" ] && [ -n "'"$win_h"'" ]; then
                    xdotool windowsize "$WID" "'"$win_w"'" "'"$win_h"'" 2>/dev/null || true
                fi
                xdotool windowmove "$WID" 20 20 2>/dev/null || true
                sleep 0.7
                if [ "'"$mb_action"'" = "open-tools-menu" ]; then
                    eval "$(xdotool getwindowgeometry --shell "$WID" 2>/dev/null || true)"
                    TX=$(( ${X:-97} + 141 ))
                    TY=$(( ${Y:-143} + 13 ))
                    xdotool mousemove "$TX" "$TY" click 1 2>/dev/null || true
                    sleep 0.6
                fi
            elif [ "'"$mb_action"'" = "open-tools-menu" ]; then
                xdotool mousemove 238 156 click 1 2>/dev/null || true
                sleep 0.6
            fi
            import -window root "'"$out_png"'"
            kill "$APP_PID" 2>/dev/null || true
            wait "$APP_PID" 2>/dev/null || true
        '
}

# Copy fixture outside the git worktree for Project Manager capture so the Git pane does not collapse the Project Tree
PM_FIXTURE="$OUT_DIR/pm-fixture"
rm -rf "$PM_FIXTURE"
cp -a "$FIXTURE" "$PM_FIXTURE"
rm -f "$PM_FIXTURE"/~*.lck

run_xvfb_capture "$OUT_DIR/01_project_manager.png" 4 "" "$PM_FIXTURE/multiboard_system.kicad_pro" "KiCad" 1220 840
run_xvfb_capture "$OUT_DIR/02_system_schematic.png" 4 "" "$FIXTURE/system.kicad_mbsch" "Multi-Board System Schematic"
run_xvfb_capture "$OUT_DIR/03_connection_manager_conflicts.png" 5 "connmgr" "$FIXTURE/system_conflicts.kicad_mbsch" "Connection Manager"
run_xvfb_capture "$OUT_DIR/04_eco_preview.png" 5 "eco-import" "$FIXTURE/system_conflicts.kicad_mbsch" "ECO Preview"
run_xvfb_capture "$OUT_DIR/04b_eco_push_preview.png" 5 "eco-push" "$FIXTURE/system_conflicts.kicad_mbsch" "ECO Preview"
run_xvfb_capture "$OUT_DIR/04c_post_eco_applied.png" 5 "eco-applied" "$FIXTURE/system_conflicts.kicad_mbsch" "Connection Manager"
run_xvfb_capture "$OUT_DIR/05_3d_assembly_mated.png" 5 "" "$FIXTURE/system.kicad_mbasm" "3D Assembly"
run_xvfb_capture "$OUT_DIR/06_3d_assembly_collision.png" 6 "collision" "$FIXTURE/system.kicad_mbasm" "3D Assembly"

rm -rf "$PM_FIXTURE"
ls -lh "$OUT_DIR"/*.png
