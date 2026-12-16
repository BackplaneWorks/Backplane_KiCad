#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Export measurements without any project content, command lines or paths."""
import argparse
import csv
import json
from pathlib import Path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run", type=Path)
    run = ap.parse_args().run
    rows = []
    for path in sorted(run.glob("*/*/[cw]*[0-9]/result.json")):
        r = json.loads(path.read_bytes())
        if not r["timing_complete"]:
            raise ValueError(path)
        row = {k: r[k] for k in ("project", "stage", "trial", "wall_ns", "cpu_ns")}
        row.update(resident_pages=r["cache"]["resident"], input_pages=r["cache"]["total"],
                   load_1m=r["load"][0], io_some_avg10=r["pressure"].split()[1].split("=")[1],
                   exit_code=r["process"]["returncode"], assertions=r.get("assertions", 0),
                   moves=r.get("moves", ""))
        rows.append(row)
    if len(rows) != 330:
        raise ValueError("incomplete trials")
    with (run / "measurements.csv").open("w", newline="") as out:
        writer = csv.DictWriter(out, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


if __name__ == "__main__":
    main()
