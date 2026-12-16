#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Export diagnostic move times and independent inclusive stack samples."""
import argparse
import csv
import json
from pathlib import Path


def rows(path, prefix):
    return [list(map(int, line.split()[1:])) for line in path.read_text().splitlines()
            if line.startswith(prefix + " ")]


def write(dest, records):
    with dest.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(records[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(records)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("dest", type=Path)
    parser.add_argument("--run", default="w2")
    parser.add_argument("--validity", default="validity-after")
    args = parser.parse_args()
    root = args.root
    summary, details, stacks, sites = [], [], [], []
    for board in ("jetson", "hubble", "miner"):
        for mode in ("shove", "walkaround"):
            path = Path(board) / mode
            for name in ("base", args.run):
                keys = dict(board=board, mode=mode, run=name)
                timer = root / ("timings-" + name) / path / "timer"
                phases = rows(timer / "stderr", "PROFILE_MOVE")
                expected = 400 if board == "jetson" else 432
                if [r[0] for r in phases] != list(range(1, expected+1)):
                    raise ValueError(f"missing timer events in {timer}")
                slow = [r for r in phases if r[1] > 50_000_000]
                for serial, total, calls, walk, wc, shove, sc, opt, oc, head, hc, _, checks, expired in slow:
                    details.append(dict(**keys, move=serial, total_ns=total, walk_ns=walk, walk_calls=wc,
                                        shove_ns=shove, shove_calls=sc, optimize_ns=opt, optimize_calls=oc,
                                        head_ns=head, head_calls=hc, deadline_checks=checks,
                                        expired_checks=expired))
                profile = root / ("inclusive-" + name) / path / "profile1/inclusive.json"
                sampled = json.loads(profile.read_bytes())
                # Keep source locations below the outer router frames, too.
                # Limit paths to the source tree. Inclusive sites overlap.
                for group in ("all", "slow"):
                    if group not in sampled:
                        continue
                    relevant = [(fn, loc, n, pct) for fn, loc, n, pct in sampled[group]["sites"]
                                if loc.startswith(("pcbnew/router/", "pcbnew/drc/", "libs/kimath/"))
                                and not loc.endswith(":0")]
                    for fn, loc, count, percent in relevant[:40]:
                        sites.append(dict(**keys, group=group, location=loc, caller=fn.split("(")[0],
                                          count=count, samples=sampled[group]["samples"],
                                          inclusive_pct=round(percent, 3)))
                for item in sampled["moves"]:
                    callers = [f"{fn.split('(')[0]} {n}" for fn, n in item["callers"]
                               if fn.startswith(("PNS", "SEG::", "SHAPE_", "DRC_"))]
                    stacks.append(dict(**keys, move=item["event"], wall_ms=item["ms"],
                                       callers=" | ".join(callers)))
                sampled.setdefault("slow", {"samples": 0, "inclusive": []})
                inclusive = sampled["slow"]["inclusive"]
                def pct(prefix):
                    return round(max((percent for fn, count, percent in inclusive
                                      if fn.startswith(prefix + "(")), default=0), 3)
                validity = root / ("validity-base" if name == "base" else args.validity) / path / "timer"
                probes = rows(validity / "stderr", "KPERF_VALID")
                if [r[0] for r in probes] != list(range(1, expected+1)):
                    raise ValueError(f"incomplete previews in {validity}")
                summary.append(dict(**keys, moves=expected, over50=len(slow),
                    expired=sum(bool(r[-1]) for r in phases),
                    slow_pct=round(100*sum(r[1] for r in slow)/sum(r[1] for r in phases), 3),
                    slow_samples=sampled["slow"]["samples"],
                    query_pct=pct("PNS::NODE::QueryColliding"),
                    clearance_pct=pct("PNS_PCBNEW_RULE_RESOLVER::Clearance"),
                    cluster_pct=pct("PNS::TOPOLOGY::AssembleCluster"),
                    walk_pct=pct("PNS::WALKAROUND::Route"), graph_pct=pct("PNS::LINE::Walkaround"),
                    self_pct=pct("SHAPE_LINE_CHAIN::SelfIntersecting"), shove_pct=pct("PNS::SHOVE::Run"),
                    merge_pct=pct("PNS::OPTIMIZER::mergeStep"),
                    nonempty=sum(r[1] > 0 for r in probes),
                    collisions=" ".join(str(r[0]) for r in probes if r[2]),
                    solid_collisions=sum(r[3] for r in probes),
                    cursor_collisions=sum(r[2] and r[4] for r in probes)))
    write(args.dest / "router.csv", summary)
    write(args.dest / "slow-moves.csv", details)
    write(args.dest / "slow-stacks.csv", stacks)
    write(args.dest / "router-sites.csv", sites)


if __name__ == "__main__":
    main()
