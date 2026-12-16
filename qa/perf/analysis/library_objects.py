#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare native lazy and eager library loads in fresh processes via the real adapters."""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench
from router_evidence import write


def main():
    ap = argparse.ArgumentParser()
    for key in ("root", "build", "dest"):
        ap.add_argument(key, type=Path)
    ap.add_argument("--name", default="objects5")
    args = ap.parse_args()
    root = args.root.resolve()
    dest = root / args.name
    build = args.build.resolve()
    home = dest / "home"
    (home / "tmp").mkdir(parents=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True)
    for table in ("sym-lib-table", "fp-lib-table"):
        shutil.copyfile(root / "stock/template" / table, config / table)
    env = bench.make_env(root, build, home)
    rows = []
    for stage, module in (("fp_search", "pcbnew"), ("sym_search", "eeschema")):
        program = build / "perf" / ("qa_" + module)
        before = set(home.rglob("native-index/*"))
        for label in ("first", "indexed"):
            out = dest / (module + "-" + label)
            env.update(KPERF_LIBRARY_OBJECTS="1", KPERF_STAGE=stage,
                       KPERF_OUTPUT=str(out), KPERF_INPUT="None")
            with out.with_suffix(".log").open("wb") as log:
                subprocess.run([program, "--run_test=PerfStage", "--color_output=no"], cwd=dest,
                               env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
            data = out.read_bytes()
            libs, entries, hits = map(int, data.split(b"\n", 1)[0].split())
            count = len(set(home.rglob("native-index/*")) - before)
            if not 0 < count <= libs or not entries or not hits:
                raise ValueError(f"no validated libraries for {module}")
            rows.append(dict(stage=stage, process=label, libraries=libs, entries=entries,
                             matches=hits, receipts=count, bytes=len(data), sha256=bench.digest(out)))
        if rows[-1]["sha256"] != rows[-2]["sha256"]:
            raise ValueError(f"{module} objects differ")
    write(args.dest / "library-objects.csv", rows)


if __name__ == "__main__":
    main()
