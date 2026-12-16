#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent repeats of slowdowns, kept separate from the preregistered trial matrix."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import subprocess
import sys

import audit
import bench
import report
from compare import keyed, load
from router_evidence import write


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    ap.add_argument("build", type=Path)
    ap.add_argument("name")
    ap.add_argument("dest", type=Path)
    ap.add_argument("--all-slow", action="store_true",
                    help="repeat every median above baseline, including increases of 10%% or less")
    ap.add_argument("--also", nargs="+", default=[], help="repeat these stages on every applicable board")
    args = ap.parse_args()
    root, build = args.root.resolve(), args.build.resolve()
    primary = root / args.name
    repeat = root / (args.name + "-confirmation")
    fields = ("project", "stage", "cache")
    old, new = [keyed(folder / "timings.csv", fields) for folder in (root / "baseline", primary)]
    selected = defaultdict(set)
    threshold = 1.0 if args.all_slow else 1.1
    for key, reference in old.items():
        board, stage, _ = key
        if stage in args.also or float(new[key]["wall_ms"]) > float(reference["wall_ms"]) * threshold:
            selected[board].add(stage)
    selected["miner"].add("render")
    results = []
    for board, operations in sorted(selected.items()):
        cmd = [sys.executable, "-B", str(bench.HERE / "bench.py"), str(root), str(build),
               repeat.name, "--projects", board, "--stages", *sorted(operations)]
        subprocess.run(cmd, check=True)
        if load(primary / "manifest.json") != load(repeat / "manifest.json"):
            raise ValueError("different host, inputs, binaries or harness")
        for stage in sorted(operations):
            path = repeat / board / stage
            ref = primary / board / stage
            for mode in ("warm", "cold"):
                trials = sorted(path.glob(mode + "[123]/result.json"))
                data = [json.loads(p.read_bytes()) for p in trials]
                if len(data) != 3 or any(not r["checks_passed"] or r["cache"]["resident"] !=
                                          (r["cache"]["total"] if mode == "warm" else 0) for r in data):
                    raise ValueError(f"incomplete confirmation at {path}")
                target = audit.fingerprint(ref / "warm1/result.json", stage)[1]
                if any(audit.fingerprint(p, stage)[1] != target for p in trials):
                    raise ValueError(f"different output at {path}")
                key = (board, stage, mode)
                timing = report.timing(data)
                results.append(dict(project=board, stage=stage, cache=mode,
                                    baseline_ms=old[key]["wall_ms"], main_ms=new[key]["wall_ms"],
                                    repeat_ms=timing["wall_ms"], repeat_p95_ms=timing["p95_ms"],
                                    repeat_cpu_ms=timing["cpu_ms"],
                                    repeat_to_baseline=timing["wall_ms"]/float(old[key]["wall_ms"]),
                                    times_ns=" ".join(str(r["wall_ns"]) for r in data),
                                    io_some_avg10=" ".join(r["pressure"].split()[1].split("=")[1] for r in data)))
    write(args.dest / "confirmation.csv", results)


if __name__ == "__main__":
    main()
