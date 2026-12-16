#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure native parser first-use cost separately from content-verified name scans."""
import argparse
import json
import os
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from audit import fingerprint
import bench
from router_evidence import write


def main():
    ap = argparse.ArgumentParser()
    for key in ("root", "build", "dest"):
        ap.add_argument(key, type=Path)
    ap.add_argument("--name", default="first-use5")
    args = ap.parse_args()
    root, build = args.root.resolve(), args.build.resolve()
    rows = []
    for stage, kind in (("sym_search", "symbols"), ("fp_search", "footprints")):
        table = "sym-lib-table" if kind == "symbols" else "fp-lib-table"
        files = sorted(f for f in (root / "stock" / kind).rglob("*") if f.is_file())
        ref = root / "baseline/libraries" / stage / "warm1/result.json"
        expected = fingerprint(ref, stage)[0]
        for cache in ("warm", "cold"):
            for repeat in range(1, 4):
                dest = root / args.name / stage / f"{cache}{repeat}"
                home = dest / "home"
                (home / "tmp").mkdir(parents=True)
                config = home / "config/kicad/10.99"
                config.mkdir(parents=True)
                for name in ("sym-lib-table", "fp-lib-table"):
                    shutil.copyfile(root / "stock/template" / name, config / name)
                    # Linux cannot evict a dirty, newly copied table.
                    with (config / name).open("rb") as stream:
                        os.fsync(stream.fileno())
                env = bench.make_env(root, build, home)
                index = home / "cache/kicad/10.99/native-index"
                for i, state in enumerate(("first", "indexed"), 1):
                    count = len(list(index.glob("*")))
                    if (i == 1) != (count == 0):
                        raise ValueError(f"unexpected initial index at {index}")
                    trial = f"{cache}{i}"
                    bench.trial(root, build, dest, env, "libraries", stage, None, [], trial,
                                [config / table, *files])
                    path = dest / "libraries" / stage / trial / "result.json"
                    record = json.loads(path.read_bytes())
                    pages = record["cache"]
                    raw, _, valid = fingerprint(path, stage)
                    if (not valid or not record["checks_passed"] or raw != expected
                            or pages["resident"] != (pages["total"] if cache == "warm" else 0)):
                        raise ValueError(f"failed identity or residency at {path}")
                    rows.append(dict(stage=stage, mode=cache, pair=repeat, state=state,
                                     initial_receipts=count, wall_ns=record["wall_ns"],
                                     cpu_ns=record["cpu_ns"], resident=pages["resident"],
                                     pages=pages["total"], raw=raw))
    write(args.dest / "library-trials.csv", rows)


if __name__ == "__main__":
    main()
