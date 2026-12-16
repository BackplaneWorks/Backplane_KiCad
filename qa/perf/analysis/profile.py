#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent stack profiles. Never pool stack-sampled times with bench.py trials."""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    ap.add_argument("build", type=Path)
    ap.add_argument("name")
    ap.add_argument("--projects", nargs="+", default=["jetson", "miner", "hubble"])
    ap.add_argument("--stages", nargs="+", default=["render", "shove", "walkaround"])
    ap.add_argument("--timers", action="store_true")
    ap.add_argument("--drc-profile", action="store_true",
                    help="record provider timings in a separate --timers pass")
    ap.add_argument("--validate-pns", action="store_true")
    args = ap.parse_args()
    root, build = args.root.resolve(), args.build.resolve()
    dest = root / args.name
    home = dest / "home"
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True, exist_ok=True)
    for table in ("fp-lib-table", "sym-lib-table"):
        shutil.copyfile(root / "stock/template" / table, config / table)
    env = bench.make_env(root, build, home)
    if args.drc_profile:
        if not args.timers:
            ap.error("--drc-profile requires --timers")
        env["KICAD_DRC_PROFILE"] = "1"
    if args.validate_pns:
        env["KPERF_VALIDATE_PNS"] = "1"
    for stage in args.stages:
        # Table and search stages have a single library corpus, independent
        # of the boards selected for other stages of a mixed profile.
        for project in (["libraries"] if stage in bench.LIB else args.projects):
            pcb, layers, models = bench.facts(root, project, env)
            files = sorted(p for p in pcb.parent.rglob("*") if p.is_file()) if pcb else []
            if project == "miner":
                files += sorted((root / "inputs/mech").glob("*.step"))
            if stage == "drc_engine":
                shutil.copyfile(root / "baseline" / (project + ".net"), dest / (project + ".net"))
            if args.timers or args.validate_pns:
                bench.trial(root, build, dest, env, project, stage, pcb, layers, "timer", files)
                continue
            folder = dest / project / stage / "profile1"
            bench.trial(root, build / "stacks", dest, env, project, stage, pcb, layers, "profile1", files)
            if not (folder / "stacks").exists():
                (folder / "pcs").rename(folder / "stacks")
                raw = (folder / "stacks").read_bytes()
                leaf = b"".join(struct.pack("<Q", v[2]) for v in struct.iter_unpack("<50Q", raw))
                (folder / "pcs").write_bytes(leaf)
                record = folder / "result.json"
                info = json.loads(record.read_bytes())
                info["samples"] = len(leaf)//8
                record.write_text(json.dumps(info, indent=2))
                print(len(leaf)//8, "stack samples", flush=True)


if __name__ == "__main__":
    main()
