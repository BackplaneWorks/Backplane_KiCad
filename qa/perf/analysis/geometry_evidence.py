#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify ear replays and export per-board scalar vs optimized render hashes and phase totals."""
import argparse
from collections import Counter
from pathlib import Path
import re

from audit import fingerprint, sha
from router_evidence import write

parser = argparse.ArgumentParser()
parser.add_argument("root", type=Path)
parser.add_argument("dest", type=Path)
parser.add_argument("--ears", required=True)
parser.add_argument("--captures", nargs="+", required=True)
parser.add_argument("--run")
args = parser.parse_args()
names = ("load", "scene", "layers", "bvh", "preview", "trace", "shading", "blur", "png")
ears, images = [], []
for project in ("jetson", "hubble", "miner"):
    for stage in ("connectivity", "fill", "drc_engine"):
        rel = Path(project) / stage
        trial = args.root / args.ears / rel / "timer"
        ref = args.root / "baseline" / rel / "warm1"
        raw, _, ok = fingerprint(trial / "result.json", stage)
        expected, _, passed = fingerprint(ref / "result.json", stage)
        if not ok or not passed or raw != expected:
            raise ValueError(f"replay differs at {trial}")
        n, = re.findall(rb"^KPERF_RECHECKED (\d+)$", (trial / "stderr").read_bytes(), re.M)
        ears.append(dict(project=project, stage=stage, candidates=int(n), baseline_artifact_hash=expected,
                         replay_artifact_hash=raw))
    hashes = set()
    for tag in args.captures:
        folder = args.root / ("radiance-" + tag) / project / "render/timer"
        linear = (folder / "linear.f32").read_bytes()
        png = (folder / "output/render.png").read_bytes()
        if len(linear) != 1568*872*4*4:
            raise ValueError(folder)
        totals = Counter()
        for phase, ns in re.findall(rb"^PROFILE_PHASE (\d+) (\d+)$", (folder / "stderr").read_bytes(), re.M):
            totals[names[int(phase)]] += int(ns)
        if set(names) != set(totals):
            raise ValueError(f"missing phases in {folder}")
        hashes.add((sha(png), sha(linear)))
        images.append(dict(project=project, capture=tag, png_sha256=sha(png), linear_sha256=sha(linear),
                           **{name+"_ms": totals[name]/1e6 for name in names}))
    if len(hashes) != 1:
        raise ValueError(f"scalar or optimized captures differ for {project}")
    if args.run:
        trials = list((args.root / args.run / project / "render").glob("[cw]*[0-9]/output/render.png"))
        expected_png, _ = hashes.pop()
        if len(trials) != 6 or any(sha(trial.read_bytes()) != expected_png for trial in trials):
            raise ValueError(f"trial PNGs differ for {project}")

write(args.dest / "ear-checks.csv", ears)
write(args.dest / "render-phases.csv", images)
