#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Alternate saved QA executables on the same host with verified file residency."""
import argparse
import csv
import json
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench
import audit
from router_evidence import write


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    ap.add_argument("build", type=Path)
    ap.add_argument("dest", type=Path)
    ap.add_argument("--run", default="w2")
    ap.add_argument("--repeat-slow", action="store_true",
                    help="compare engine cases more than 10%% slower in both measured runs")
    args = ap.parse_args()
    root, build = args.root.resolve(), args.build.resolve()
    tag = args.run + "-pairs" if args.repeat_slow else "load-pairs"
    dest = root / tag
    cases = [("hubble", stage, "cold") for stage in ("pcb_load", "sch_load")]
    if args.repeat_slow:
        engine = {"pcb_load", "sch_load", "connectivity", "ratsnest", "fill", "drc_engine"}
        with (args.dest / "confirmation.csv").open() as f:
            cases = [(r["project"], r["stage"], r["cache"]) for r in csv.DictReader(f)
                     if r["stage"] in engine and float(r["repeat_to_baseline"]) > 1.1
                     and float(r["main_ms"]) > 1.1 * float(r["baseline_ms"])]
        if not cases:
            print("No persistent slowdown in core engine stages")
            return
    home = dest / "home"
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True, exist_ok=True)
    for table in ("sym-lib-table", "fp-lib-table"):
        shutil.copyfile(root / "stock/template" / table, config / table)
    executables = {"baseline": build / "ref", args.run: build}
    for name, directory in executables.items():
        manifest = json.loads((root / name / "manifest.json").read_bytes())
        for binary in ("qa_pcbnew", "qa_eeschema"):
            if bench.digest(directory / "perf" / binary) != manifest["binaries"][binary]:
                raise ValueError(f"wrong {binary} in {name}")
    # Only vary the executable. These processes share the current dynamic libraries.
    env = bench.make_env(root, build, home)
    rows = []
    for board, stage, mode in cases:
        pcb, layers, _ = bench.facts(root, board, env)
        files = sorted(p for p in pcb.parent.rglob("*") if p.is_file() and p.suffix != ".lck")
        if board == "miner":
            files += sorted((root / "inputs/mech").glob("*.step"))
        ref = root / "baseline" / board / stage / (mode + "1") / "result.json"
        # Preserve byte identity for the original load cases.
        index = 0 if stage in ("pcb_load", "sch_load") else 1
        expected = audit.fingerprint(ref, stage)[index]
        for pair in range(1, 7):
            names = list(executables)
            if pair % 2 == 0:
                names.reverse()
            for order, name in enumerate(names, 1):
                trial = f"{mode}{pair}"
                out = dest / name
                if stage == "drc_engine" and not (out / (board + ".net")).exists():
                    out.mkdir(exist_ok=True)
                    shutil.copyfile(root / "baseline" / (board + ".net"), out / (board + ".net"))
                bench.trial(root, executables[name], out, env, board, stage, pcb, layers, trial, files)
                path = out / board / stage / trial / "result.json"
                info = json.loads(path.read_bytes())
                resident = info["cache"]["total"] if mode == "warm" else 0
                if (not info["checks_passed"] or info["cache"]["resident"] != resident
                        or audit.fingerprint(path, stage)[index] != expected):
                    raise ValueError(f"invalid comparison at {out} {stage} {trial}")
                extra = dict(project=board, cache=mode) if args.repeat_slow else {}
                rows.append(dict(**extra, stage=stage, pair=pair, order=order, executable=name,
                                 wall_ns=info["wall_ns"], cpu_ns=info["cpu_ns"],
                                 pages=info["cache"]["total"], resident=info["cache"]["resident"],
                                 io_some_avg10=info["pressure"].split()[1].split("=")[1]))
    write(args.dest / (tag + ".csv"), rows)


if __name__ == "__main__":
    main()
