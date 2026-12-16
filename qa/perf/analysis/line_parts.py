#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Distribute full classified-line evaluations over independent native-budget replays."""
import argparse
import csv
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench
from compare import trace_records
from router_evidence import rows, write


def main():
    ap = argparse.ArgumentParser()
    for arg in ("root", "build", "dest"):
        ap.add_argument(arg, type=Path)
    ap.add_argument("--parts", type=int, default=16)
    ap.add_argument("--run", default="w5")
    args = ap.parse_args()
    root, build = args.root.resolve(), args.build.resolve() / "full-lines"
    dest = root / f"line-parts-{args.parts}"
    home = dest / "home"
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True, exist_ok=True)
    for table in ("sym-lib-table", "fp-lib-table"):
        shutil.copyfile(root / "stock/template" / table, config / table)
    env = bench.make_env(root, build, home)
    board = "hubble"
    pcb, layers, _ = bench.facts(root, board, env)
    files = sorted(p for p in pcb.parent.rglob("*") if p.is_file())
    with (args.dest / "preview-changes.csv").open() as f:
        changes = {(r["stage"], int(r["move"])) for r in csv.DictReader(f)
                   if r["board"] == board and r["outside_previous"] == "1"}
    evidence, totals = [], []
    for mode in ("shove", "walkaround"):
        schedule, moves = next(trace_records(root / args.run / board / mode))
        for part in range(args.parts):
            trial = f"part{part}"
            env["KPERF_LINE_PART"] = f"{part}/{args.parts}"
            bench.trial(root, build, dest, env, board, mode, pcb, layers, trial, files)
            path = dest / board / mode / trial
            counts = rows(path / "stderr", "KPERF_PART")
            clocks = rows(path / "stderr", "PROFILE_MOVE")
            text = (path / "output/data.txt").read_text().splitlines()
            if tuple(r for r in text if r.startswith(("job ", "start failed"))) != schedule:
                raise ValueError(f"changed schedule at {path}")
            control = [tuple(r[:2] + r[4:]) for r in map(str.split, text) if r and r[0].isdigit()]
            mismatches = checked = expired = 0
            for i, (expected, actual, counter, clock) in enumerate(
                    zip(moves, control, counts, clocks, strict=True), 1):
                serial, n, fresh, conflicts, errors = counter
                if (serial != i or clock[0] != i or errors
                        or fresh != len(range(part, n, args.parts))):
                    raise ValueError(f"failed decision check {mode} {part} {i}")
                mismatches += int(expected != actual)
                checked += fresh
                expired += int(bool(clock[-1]))
                if (mode, i) in changes or expected != actual:
                    evidence.append(dict(stage=mode, move=i, part=part, queries=n, checked=fresh,
                                         endpoint_conflicts=conflicts, differences=errors,
                                         matches_current=int(expected == actual), expired=clock[-1]))
            print(mode, part, "trace differences", mismatches, "fresh", checked, flush=True)
            totals.append(dict(stage=mode, part=part, moves=len(moves), mismatches=mismatches,
                               fresh_calls=checked, expired_moves=expired))
    write(args.dest / "line-parts.csv", totals)
    write(args.dest / "line-probes.csv", evidence)
    for mode, i in changes:
        match = [r for r in evidence if (r["stage"], r["move"]) == (mode, i)]
        if (len(match) != args.parts or len({r["queries"] for r in match}) != 1
                or sum(r["checked"] for r in match) != match[0]["queries"]
                or any(not r["matches_current"] or r["expired"] for r in match)):
            raise ValueError(f"changed move not verified {mode} {i}")


if __name__ == "__main__":
    main()
