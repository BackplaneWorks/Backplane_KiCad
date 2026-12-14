#!/usr/bin/env python3
"""Compare two `qa_pcbnew_tools interact_bench <board> N --json` results.

    bp138_bench_compare.py before.json after.json [--fail-over PCT] [--stat median_us|p95_us|max_us]

Each file holds the tool's output; the last line starting with '{' is read.  Exits 1 when
any stage got slower than --fail-over percent (default 15) on the chosen statistic.
"""
import argparse
import json
import sys


def load(path):
    with open(path) as f:
        lines = [l for l in f if l.startswith("{")]
    if not lines:
        sys.exit(f"{path}: no JSON result line")
    return json.loads(lines[-1])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("before")
    ap.add_argument("after")
    ap.add_argument("--fail-over", type=float, default=15.0)
    ap.add_argument("--stat", default="median_us", choices=["median_us", "p95_us", "max_us"])
    args = ap.parse_args()

    a, b = load(args.before), load(args.after)
    worse = []

    print(f"{a['board']}: {args.stat}")
    print(f"{'stage':<22}{'before ms':>12}{'after ms':>12}{'change':>10}")

    for name, sa in a["stages"].items():
        sb = b["stages"].get(name)
        if sb is None:
            print(f"{name:<22}{sa[args.stat] / 1000:>12.3f}{'-':>12}{'gone':>10}")
            continue
        va, vb = sa[args.stat], sb[args.stat]
        pct = (vb - va) / va * 100 if va > 0 else 0.0
        print(f"{name:<22}{va / 1000:>12.3f}{vb / 1000:>12.3f}{pct:>+9.1f}%")
        # Stages under 50 us are timer noise as far as a threshold goes
        if pct > args.fail_over and max(va, vb) >= 50:
            worse.append(name)

    for name, sa in a["stages"].items():
        sb = b["stages"].get(name, {})
        if "move_ok" in sa or "move_ok" in sb:
            q = lambda d: "/".join(str(d.get(k, "-")) for k in ("move_ok", "at_cursor", "reached_target"))
            print(f"{name:<22}ok/at-cursor/reached-pad of {sa.get('n')}: {q(sa)} -> {q(sb)}")
            # Fewer heads following the cursor is a loss whatever the timing says
            if "at_cursor" in sa and "at_cursor" in sb and sb["at_cursor"] < sa["at_cursor"] * 0.97:
                worse.append(name + " (quality)")

    if worse:
        print("SLOWER: " + ", ".join(worse))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
