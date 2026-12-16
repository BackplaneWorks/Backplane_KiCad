#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Cross-reference preview differences with measured latencies and diagnostic clocks."""
import argparse
from pathlib import Path

from compare import load, trace_records
from router_evidence import rows, write
from stability import measured


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    ap.add_argument("dest", type=Path)
    ap.add_argument("previous")
    ap.add_argument("candidate")
    args = ap.parse_args()
    out = []
    for board in ("jetson", "hubble", "miner"):
        for stage in ("shove", "walkaround"):
            rel = Path(board) / stage
            schedules = set()
            traces = []
            times = []
            clocks = []
            for run in ("baseline", args.previous, args.candidate):
                folder = args.root / run / rel
                group = list(trace_records(folder))
                schedules.update((s, tuple(m[0] for m in moves)) for s, moves in group)
                traces.append([set(t) for t in zip(*(m for _, m in group), strict=True)])
                trials = [load(d / "result.json")["events_ns"] for d in measured(folder)]
                times.append([max(t[0] for t in event) for event in zip(*trials, strict=True)])
                tag = "base" if run == "baseline" else run
                diagnostic = args.root / ("timings-" + tag) / rel / "timer/stderr"
                clock = rows(diagnostic, "PROFILE_MOVE")
                if [t[0] for t in clock] != list(range(1, len(traces[-1]) + 1)):
                    raise ValueError(f"bad timer sequence at {diagnostic}")
                clocks.append(clock)
            if len(schedules) != 1:
                raise ValueError(f"changed schedule for {rel}")
            for i, (base, prev, new) in enumerate(zip(*traces, strict=True)):
                if base == prev == new and len(new) == 1 and not any(c[i][-1] for c in clocks):
                    continue
                row = dict(board=board, stage=stage, move=i+1,
                           outside_baseline=len(new - base), outside_previous=len(new - prev),
                           cursor_min=min(int(v[2]) for v in new), cursor_max=max(int(v[2]) for v in new))
                for j, name in enumerate(("baseline", "previous", "candidate")):
                    row[name+"_variants"] = len(traces[j][i])
                    row[name+"_max_ns"] = times[j][i]
                    row[name+"_diagnostic_expired"] = clocks[j][i][-1]
                out.append(row)
    if out:
        write(args.dest / "preview-changes.csv", out)


if __name__ == "__main__":
    main()
