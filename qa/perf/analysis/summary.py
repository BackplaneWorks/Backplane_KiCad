#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize both cache modes side by side, accounting for unlocated samples."""
import argparse
from collections import Counter
import csv
import json
import os
from pathlib import Path
import re


def load(path):
    with path.open() as f:
        return list(csv.DictReader(f))


def locations(path):
    hits = Counter()
    unlocated = Counter()
    by_func = Counter()
    total = 0
    for profile in sorted(path.glob("profile*/hotspots.json")):
        for row in json.loads(profile.read_bytes()):
            n = row["samples"]
            total += n
            key = os.path.normpath(row["where"])
            if key.startswith("/usr/"):
                key = key.split("/include/")[-1].removeprefix("/usr/")
            if re.search(r":[1-9]\d*$", key):
                hits[key] += n
            else:
                unlocated[key] += n
            if "TEMP_CLEARANCE_CACHE_KEY" in row["function"]:
                by_func["temporary clearance key"] += n
    def fmt(pairs):
        return "<br>".join(f"{k} {100*n/total:.2f}%" for k, n in pairs)
    if not total:
        raise ValueError(f"no profile for {path}")
    return total, fmt(hits.most_common(3)), fmt(unlocated.most_common(1)), fmt(by_func.items())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run", type=Path)
    args = ap.parse_args()
    root = args.run.resolve()
    rows = load(root / "timings.csv")
    audit = load(root / "audit.csv")
    if len(rows) != 110 or len(audit) != 55 or json.loads((root / "pending.json").read_bytes()):
        raise ValueError("incomplete baseline")
    cols = {(r["project"], r["stage"], r["cache"]): r for r in rows}
    checks = {(a["project"], a["stage"]): a for a in audit}
    warm = sorted([r for r in rows if r["cache"] == "warm"], key=lambda r: -float(r["wall_ms"]))
    title = ["Project", "Operation", "Warm wall", "Cold wall", "Warm CPU", "Cold CPU",
             "Samples", "Top source lines", "Largest unmapped file or line", "Outputs"]
    lines = [
        "# Phase 1 baseline", "",
        "Ranked by median warm wall time. Each time cell shows median / nearest-rank p95 in ms "
        "for three fresh processes. CPU includes worker threads. The p95 is the sample maximum.",
        "",
        "Source lines use exclusive CPU samples from separate warm profiles. Percentages include "
        "all samples in the denominator. The next column shows the largest group with no precise source line. "
        "A line numbered zero has no line attribution. See the methodology for profile scope and input availability.",
        "",
        "Output counts cover the six measured processes. Matching hashes refer to the recorded artifacts. "
        "A match after normalization permits only the transformations documented in the audit. "
        "Routing times are the sum of Move calls per replay. Failed checks remain visible.",
        "",
        "| " + " | ".join(title) + " |", "|" + "---|"*len(title),
    ]
    pns = []
    for w in warm:
        project, stage = w["project"], w["stage"]
        c = cols[project, stage, "cold"]
        a = checks[project, stage]
        if a["n"] != "6" or c["n"] != "3" or w["n"] != "3":
            raise ValueError("wrong trial count")
        if float(c["max_resident_pct"]) != 0 or float(w["min_resident_pct"]) != 100:
            raise ValueError(f"cache state {project} {stage}")
        n, top, unresolved, cache = locations(root / project / stage)
        if n != int(w["samples"]):
            raise ValueError("profile sample count changed")
        output = "exact" if a["raw"] == "1" else "normalized" if a["normalized"] == "1" else a["normalized"] + " variants"
        if int(a["failed"]):
            output += " (" + a["failed"] + " failed)"
        def pair(r, cpu=False):
            x, y = ("cpu_ms", "cpu_p95_ms") if cpu else ("wall_ms", "p95_ms")
            return f"{float(r[x]):.3f} / {float(r[y]):.3f}"
        items = [project, stage, pair(w), pair(c), pair(w, True), pair(c, True), str(n), top, unresolved, output]
        lines.append("| " + " | ".join(items) + " |")
        if w["moves"]:
            for r in (w, c):
                pns.append(f'| {project} | {stage} | {r["cache"]} | {int(r["moves"])//3} | '
                           f'{float(r["move_ms"]):.3f} | {float(r["move_p95_ms"]):.3f} | '
                           f'{r["assertions"]} | {cache} |')
    lines += ["", "## Per-move latency", "",
              "Move percentiles pool all three trials per cache mode. The last column includes functions "
              "whose symbol contains TEMP_CLEARANCE_CACHE_KEY. Each mode shares the same CPU profile.", "",
              "| Project | Router | Cache | Moves per run | Median ms | p95 ms | Assertions | CPU samples |",
              "|---|---|---|---|---|---|---|---|", *pns]
    (root / "phase1.md").write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
