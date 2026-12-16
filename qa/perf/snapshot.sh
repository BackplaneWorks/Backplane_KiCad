#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
umask 077
root=$1
shift
mkdir "$root/inputs"
for spec in "$@"; do
    name=${spec%%=*}
    board=$(realpath "${spec#*=}")
    dest=$root/inputs/$name
    mkdir "$dest"
    src=$(dirname "$board")
    rsync -aL --exclude='*.lck' --exclude='*.kicad_prl' --include='/lib/***' --include='/sheets/***' --include='/*.kicad_*' \
        --include='/*-lib-table' --exclude='*' "$src/" "$dest/"
    (cd "$dest" && find . -type f -print0 | sort -z | xargs -0 sha256sum) > "$root/$name.sha256"
    (cd "$src" && sha256sum --quiet -c "$root/$name.sha256")
    if [[ "$name" == miner && -d "$src/../mech" ]]; then
        mkdir "$root/inputs/mech"
        for part in RVF0040A j2_xy_ph y1_sit1602b pa3784_envelope usb4110_clearance u7_g2_trial u25_dyy_limit; do
            cp -p "$src/../mech/$part.step" "$root/inputs/mech/"
            cmp "$src/../mech/$part.step" "$root/inputs/mech/$part.step"
        done
    fi
    test -s "$dest/$(basename "$board")"
    test -s "$dest/$(basename "${board%.kicad_pcb}").kicad_sch"
done
(cd "$root/inputs" && find . -type f -print0 | sort -z | xargs -0 sha256sum) > "$root/inputs.sha256"

mkdir "$root/stock"
cp -a /usr/share/kicad/{footprints,symbols,template} "$root/stock/"
(cd "$root/stock" && find . -type f -print0 | sort -z | xargs -0 sha256sum) > "$root/stock.sha256"
