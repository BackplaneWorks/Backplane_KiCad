#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Alternate saved QA executables on the same host with cold Hubble input files."""
import argparse
import json
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench
from router_evidence import write


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    ap.add_argument("build", type=Path)
    ap.add_argument("dest", type=Path)
    args = ap.parse_args()
    root, build = args.root.resolve(), args.build.resolve()
    dest = root / "load-pairs"
    home = dest / "home"
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True, exist_ok=True)
    for table in ("sym-lib-table", "fp-lib-table"):
        shutil.copyfile(root / "stock/template" / table, config / table)
    executables = {"baseline": build / "ref", "w2": build}
    for name, directory in executables.items():
        manifest = json.loads((root / name / "manifest.json").read_bytes())
        for binary in ("qa_pcbnew", "qa_eeschema"):
            if bench.digest(directory / "perf" / binary) != manifest["binaries"][binary]:
                raise ValueError(f"wrong {binary} in {name}")
    # Only vary the executable. These processes share the current dynamic libraries.
    env = bench.make_env(root, build, home)
    pcb, layers, _ = bench.facts(root, "hubble", env)
    files = sorted(p for p in pcb.parent.rglob("*") if p.is_file() and p.suffix != ".lck")
    rows = []
    for stage in ("pcb_load", "sch_load"):
        ref = root / "baseline/hubble" / stage / "cold1/result.json"
        expected = json.loads(ref.read_bytes())["artifacts"]
        for pair in range(1, 7):
            names = list(executables)
            if pair % 2 == 0:
                names.reverse()
            for order, name in enumerate(names, 1):
                trial = f"cold{pair}"
                out = dest / name
                bench.trial(root, executables[name], out, env, "hubble", stage, pcb, layers, trial, files)
                info = json.loads((out / "hubble" / stage / trial / "result.json").read_bytes())
                if (not info["checks_passed"] or info["cache"]["resident"]
                        or info["artifacts"] != expected):
                    raise ValueError(f"invalid comparison at {out} {stage} {trial}")
                rows.append(dict(stage=stage, pair=pair, order=order, executable=name,
                                 wall_ns=info["wall_ns"], cpu_ns=info["cpu_ns"],
                                 pages=info["cache"]["total"], resident=info["cache"]["resident"],
                                 io_some_avg10=info["pressure"].split()[1].split("=")[1]))
    write(args.dest / "load-pairs.csv", rows)


if __name__ == "__main__":
    main()
