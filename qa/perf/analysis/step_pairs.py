#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Alternate two isolated CLI builds and compare every STEP graph with Phase 1."""
import argparse
import json
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench
from audit import fingerprint
from router_evidence import write


def main():
    p = argparse.ArgumentParser()
    p.add_argument("root", type=Path)
    p.add_argument("before", type=Path)
    p.add_argument("after", type=Path)
    p.add_argument("dest", type=Path)
    p.add_argument("--name", default="step-pairs5")
    args = p.parse_args()
    root = args.root.resolve()
    dest = root / args.name
    home = dest / "home"
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True, exist_ok=True)
    for table in ("sym-lib-table", "fp-lib-table"):
        shutil.copyfile(root / "stock/template" / table, config / table)
    builds = dict(w4=args.before.resolve(), w5=args.after.resolve())
    manifest = json.loads((root / "w4/manifest.json").read_bytes())
    for name in ("kicad-cli", "_pcbnew.kiface"):
        if bench.digest(builds["w4"] / "kicad" / name) != manifest["binaries"][name]:
            raise ValueError(f"Unexpected Wave 4 binary {name}")
    board, stage = "miner", "step"
    expected = fingerprint(root / "baseline" / board / stage / "warm1/result.json", stage)[1]
    rows = []
    for pair in range(1, 7):
        order = list(builds) if pair % 2 else list(reversed(builds))
        for position, name in enumerate(order, 1):
            build = builds[name]
            env = bench.make_env(root, build, home)
            env["LD_LIBRARY_PATH"] = str(build / "common") + ":" + env.get("LD_LIBRARY_PATH", "")
            pcb, layers, _ = bench.facts(root, board, env)
            files = sorted(p for p in pcb.parent.rglob("*") if p.is_file() and p.suffix != ".lck")
            files += sorted((root / "inputs/mech").glob("*.step"))
            trial = f"warm{pair}"
            bench.trial(root, build, dest / name, env, board, stage, pcb, layers, trial, files)
            path = dest / name / board / stage / trial / "result.json"
            result = json.loads(path.read_bytes())
            cache = result["cache"]
            _, normalized, valid = fingerprint(path, stage)
            if (not result["checks_passed"] or not valid or normalized != expected
                    or cache["resident"] != cache["total"]):
                raise ValueError(f"invalid trial at {path}")
            rows.append(dict(pair=pair, position=position, build=name, wall_ns=result["wall_ns"],
                             cpu_ns=result["cpu_ns"], pages=cache["total"], resident=cache["resident"],
                             io_avg10=result["pressure"].split()[1].split("=")[1], digest=normalized))
    write(args.dest / "step-pairs.csv", rows)


if __name__ == "__main__":
    main()
