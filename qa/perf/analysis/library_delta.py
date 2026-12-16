#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check all outputs of the focused library and downstream CLI runs against Phase 1."""
import argparse
import csv
import json
from pathlib import Path

from audit import fingerprint

parser = argparse.ArgumentParser()
parser.add_argument("root", type=Path)
parser.add_argument("name")
parser.add_argument("output", type=Path)
args = parser.parse_args()


def timings(name):
    with (args.root / name / "timings.csv").open() as stream:
        return {(r["project"], r["stage"], r["cache"]): r for r in csv.DictReader(stream)}


old, new = timings("baseline"), timings(args.name)
rows = []
for project, stages in (("libraries", ("fp_search", "sym_search", "fp_table", "sym_table")),
                        *((p, ("drc_cli", "erc")) for p in ("jetson", "hubble", "miner"))):
    for stage in stages:
        checks = []
        for name in ("baseline", args.name):
            path = args.root / name / project / stage
            outputs = [fingerprint(p, stage) for p in sorted(path.glob("[cw]*[0-9]/result.json"))]
            if len(outputs) != 6 or not all(ok for _, _, ok in outputs):
                raise ValueError(path)
            checks.extend(outputs)
        if len({norm for _, norm, _ in checks}) != 1:
            raise ValueError(f"output mismatch for {stage} on {project}")
        exact = len({raw for raw, _, _ in checks}) == 1
        if project == "libraries" and not exact:
            raise ValueError(f"library bytes differ for {stage}")
        for mode, pct in (("warm", 100), ("cold", 0)):
            k = project, stage, mode
            a, b = old[k], new[k]
            for r in (a, b):
                if (int(r["n"]) != 3 or int(r["assertions"]) or float(r["min_resident_pct"]) != pct
                        or float(r["max_resident_pct"]) != pct):
                    raise ValueError(k)
            x, y = float(a["wall_ms"]), float(b["wall_ms"])
            row = dict(project=project, stage=stage, mode=mode, before_ms=x, after_ms=y,
                       speedup=x/y, reduction_pct=100*(1-y/x),
                       match="byte exact" if exact else "normalized", digest=checks[0][1])
            for metric in ("p95_ms", "cpu_ms", "cpu_p95_ms"):
                row["before_"+metric], row["after_"+metric] = a[metric], b[metric]
            rows.append(row)
with args.output.open("w", newline="") as out:
    writer = csv.DictWriter(out, fieldnames=rows[0], lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
