#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check Hubble previews against a separate build without classified-line reuse."""
import argparse
from pathlib import Path
from compare import trace_records
from router_evidence import rows, write


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("dest", type=Path)
    parser.add_argument("control")
    parser.add_argument("previous")
    parser.add_argument("current")
    args = parser.parse_args()
    evidence = []
    summary = []
    for stage in ("shove", "walkaround"):
        rel = Path("hubble") / stage
        timer = args.root / args.control / rel / "timer"
        keys = rows(timer / "stderr", "KPERF_LINES")
        clocks = rows(timer / "stderr", "PROFILE_MOVE")
        control = []
        schedule = []
        for line in (timer / "output/data.txt").read_text().splitlines():
            if line.startswith(("job ", "start failed")):
                schedule.append(line)
            fields = line.split()
            if fields and fields[0].isdigit():
                control.append(tuple(fields[:2] + fields[4:]))
        groups = []
        for name in (args.previous, args.current):
            trials = list(trace_records(args.root / name / rel))
            if len(trials) != 6 or any(s != tuple(schedule) for s, _ in trials):
                raise ValueError(f"schedule changed for {stage}")
            groups.append([set(m) for m in zip(*(t for _, t in trials), strict=True)])
        changed = conflicts = decisions = matches = expired = 0
        for serial, (prev, new, fresh, counts, clock) in enumerate(
                zip(*groups, control, keys, clocks, strict=True), 1):
            if serial != clock[0] or serial != counts[0] or len(new) != 1:
                raise ValueError(f"control misaligned or unstable for {stage} move {serial}")
            decisions += counts[1]
            conflicts += counts[2]
            changed += int(prev != new)
            matches += int(fresh in new)
            expired += int(bool(clock[-1]))
            if prev != new or fresh not in new:
                evidence.append(dict(stage=stage, move=serial, changed=int(prev != new),
                                     matches_current=int(fresh in new), fresh_line_calls=counts[1],
                                     endpoint_key_conflicts=counts[2], control_expired=clock[-1],
                                     control_ns=clock[1]))
        summary.append(dict(stage=stage, moves=len(keys), changed=changed, control_matches=matches,
                            expired_moves=expired, fresh_line_calls=decisions,
                            endpoint_key_conflicts=conflicts))
    write(args.dest / "line-control.csv", summary)
    write(args.dest / "line-differences.csv", evidence)
    if any(e["changed"] and not e["matches_current"] for e in evidence):
        raise ValueError("control differs on changed previews")


if __name__ == "__main__":
    main()
