#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
W=$(cd "$(dirname "$0")/../.." && pwd)
B=$(realpath -m "$1")
export CCACHE_DIR="$B/ccache" CCACHE_MAXSIZE=30G CCACHE_SLOPPINESS=pch_defines,time_macros
cd "$W"
cmake -S "$W" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
 -DCMAKE_PROJECT_kicad_INCLUDE="$W/qa/perf/pch.cmake" \
 -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=mold -DCMAKE_MODULE_LINKER_FLAGS=-fuse-ld=mold -DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=mold \
 -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
 -DCMAKE_CXX_FLAGS_RELEASE="-O3 -DNDEBUG -gline-tables-only" \
 -DCMAKE_C_FLAGS_RELEASE="-O3 -DNDEBUG -gline-tables-only" \
 -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
 -DKICAD_BUILD_QA_TESTS=ON -DKICAD_BUILD_I18N=OFF -DKICAD_USE_SENTRY=OFF -DKICAD_USE_PCH=ON \
 -DKICAD_VERSION_EXTRA=bp.17.3 -DBACKPLANE_FORK_VERSION="$(cat BACKPLANE_VERSION)" \
 -DBACKPLANE_UPSTREAM_COMMIT="$(cat BACKPLANE_UPSTREAM)" -DCMAKE_INSTALL_PREFIX="$B/stage" \
 -DCMAKE_JOB_POOLS=link=1 -DCMAKE_JOB_POOL_LINK=link -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
ninja -C "$B" -j8 -k 3 kicad-cli cvpcb_kiface gerbview_kiface pcbnew_kiface eeschema_kiface kiface_sym_links qa_pcbnew_tools qa_eeschema_tools qa_drc_benchmark qa_common qa_pcbnew qa_eeschema
python3 -B qa/perf/build_probes.py "$B"
