#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Collect diagnostics from the untimed handler builds, with no project paths."""
import argparse
import csv
import json
import re
import sys
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("root", type=Path)
parser.add_argument("runs", nargs="+")
args = parser.parse_args()
output = csv.writer(sys.stdout, lineterminator="\n")
output.writerow(["run", "project", "stage", "phase", "ms"])
for run in args.runs:
    for path in sorted((args.root / run).glob("*/*/timer/result.json")):
        record = json.loads(path.read_bytes())
        if not record["checks_passed"]:
            raise ValueError(path)
        key = [run, record["project"], record["stage"]]
        text = path.with_name("stderr").read_text(errors="replace")
        phases = re.findall(r"^KPERF_JOB (\w+) (\d+)$", text, re.M)
        for name, ns in phases:
            output.writerow([*key, name, int(ns)/1e6])
        if phases and record["project"] != "libraries":
            remainder = record["wall_ns"] - sum(int(ns) for _, ns in phases)
            output.writerow([*key, "outside_handler", remainder/1e6])
        output.writerow([*key, "measured", record["wall_ns"]/1e6])
