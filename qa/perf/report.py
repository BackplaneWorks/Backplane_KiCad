#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Rank complete cells by median process or stage wall time, excluding profiles."""
import argparse
from collections import Counter
import csv
import json
from math import ceil
from pathlib import Path
from statistics import median

import bench
import hotspots


def p95(values):
    return sorted(values)[ceil(len(values)*.95)-1]


def timing(rows):
    wall = [x["wall_ns"]/1e6 for x in rows]
    cpu = [x["cpu_ns"]/1e6 for x in rows]
    return dict(n=len(rows), wall_ms=median(wall), p95_ms=p95(wall),
                cpu_ms=median(cpu), cpu_p95_ms=p95(cpu))


def profile(dirs):
    counts = Counter()
    for directory in dirs:
        saved = directory / "hotspots.json"
        if not saved.exists():
            hotspots.summarize(directory, bench.SOURCE)
        for h in json.loads(saved.read_text()):
            counts[h["where"], h["function"]] += h["samples"]
    n = sum(counts.values())
    locations = [(where, c) for (where, name), c in counts.most_common()
                 if ":" in where and not where.startswith("/usr/")]
    return dict(samples=n, top=" | ".join(f"{k} {100*v/n:.2f}%" for k, v in locations[:3]),
                unknown=sum(c for (k, name), c in counts.items() if ":" not in k))


def summarize(root):
    rows = []
    pending = []
    for project in ["hubble", "miner", "jetson", "libraries"]:
        stages = bench.LIB if project == "libraries" else bench.ENGINE + bench.CLI
        for stage in stages:
            path = root / project / stage
            records = {p.parent.name: json.loads(p.read_text()) for p in path.glob("*/result.json")}
            good = {name: r for name, r in records.items() if r["timing_complete"]}
            profiles = [path / k for k in sorted(good) if k.startswith("profile")]
            profile_data = profile(profiles)
            if not profile_data["samples"]:
                pending.append((project, stage, "profile"))
            for kind in ("warm", "cold"):
                group = [v for name, v in good.items() if name.startswith(kind)]
                if len(group) < 3:
                    pending.append((project, stage, kind))
                    continue
                row = dict(project=project, stage=stage, cache=kind, **timing(group), **profile_data)
                row["assertions"] = sum(x.get("assertions", 0) for x in group)
                row["min_resident_pct"] = min(100*r["cache"]["resident"]/r["cache"]["total"] for r in group)
                row["max_resident_pct"] = max(100*r["cache"]["resident"]/r["cache"]["total"] for r in group)
                row["raw_variants"] = len({json.dumps(r["artifacts"], sort_keys=True) for r in group})
                row["move_ms"] = row["move_p95_ms"] = row["moves"] = ""
                if stage in ("walkaround", "shove"):
                    moves = [event[0]/1e6 for v in group for event in v["events_ns"]]
                    row.update(move_ms=median(moves), move_p95_ms=p95(moves), moves=len(moves))
                rows.append(row)
    rows.sort(key=lambda r: r["wall_ms"], reverse=True)
    if rows:
        with (root / "timings.csv").open("w", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
    (root / "pending.json").write_text(json.dumps(pending, indent=2))
    return rows, pending


def main():
    args = argparse.ArgumentParser()
    args.add_argument("run", type=Path)
    root = args.parse_args().run
    rows, pending = summarize(root)
    print(f"{len(rows)} timing cells, {len(pending)} missing timings or profiles")
    header = ["Project", "Operation", "Cache", "n", "Wall ms", "p95 ms", "CPU ms", "CPU p95 ms",
              "Samples", "Assertions", "Top source lines (% of all CPU samples)"]
    lines = ["| " + " | ".join(header) + " |", "|" + "---|"*len(header)]
    for r in rows:
        values = [r["project"], r["stage"], r["cache"], str(r["n"])]
        values += [f'{r[key]:.3f}' for key in ["wall_ms", "p95_ms", "cpu_ms", "cpu_p95_ms"]]
        values += [str(r["samples"]), str(r["assertions"]), r["top"].replace(" | ", "<br>") or "unresolved"]
        lines.append("| " + " | ".join(values) + " |")
    (root / "ranking.md").write_text("\n".join(lines) + "\n")
    print("\n".join(lines[:14]))
    if pending or any(r["assertions"] for r in rows):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
