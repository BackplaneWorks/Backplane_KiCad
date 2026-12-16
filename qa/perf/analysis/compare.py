#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare two complete harness runs. Preserve variable traces and strict failures."""
import argparse
import csv
import json
from pathlib import Path

from router_evidence import write
from stability import measured


def load(path):
    return json.loads(path.read_bytes())


def keyed(path, fields):
    with path.open() as stream:
        rows = list(csv.DictReader(stream))
    result = {tuple(row[k] for k in fields): row for row in rows}
    if len(result) != len(rows):
        raise ValueError(f"duplicate rows in {path}")
    return result


def collect(path):
    if load(path / "pending.json"):
        raise ValueError(f"missing timings or samples in {path}")
    timings = keyed(path / "timings.csv", ("project", "stage", "cache"))
    audits = keyed(path / "audit.csv", ("project", "stage"))
    if len(timings) != 110 or len(audits) != 55:
        raise ValueError("expected 55 workloads and two cache modes")
    for key, row in timings.items():
        pct = 100 if key[2] == "warm" else 0
        if (int(row["n"]) != 3 or int(row["samples"]) < 1
                or float(row["min_resident_pct"]) != pct or float(row["max_resident_pct"]) != pct):
            raise ValueError(f"incomplete timing or invalid page residency for {key}")
    for key, row in audits.items():
        if int(row["n"]) != 6:
            raise ValueError(f"missing outputs for {key}")
    return timings, audits, load(path / "stability.json")


def trace_records(path):
    for trial in measured(path):
        lines = (trial / "output/data.txt").read_text().splitlines()
        schedule = tuple(line for line in lines if line.startswith(("job ", "start failed")))
        # Ignore only the separately audited cumulative assertion counter.
        moves = [tuple(row[:2] + row[4:]) for row in map(str.split, lines) if row and row[0].isdigit()]
        yield schedule, moves


def compare_routes(base, run, key, before, after):
    board, mode = key
    old = list(trace_records(base / board / mode))
    new = list(trace_records(run / board / mode))
    if len({(s, tuple(r[0] for r in m)) for s, m in old + new}) != 1:
        raise ValueError(f"route schedule changed for {key}")
    novel, gains, losses = [], [], []
    new_at_cursor, new_at_target, changed_width = [], [], []
    for index, values in enumerate(zip(*(moves for _, moves in old + new), strict=True), 1):
        ref, candidate = set(values[:6]), set(values[6:])
        if candidate - ref:
            novel.append(index)
            if any(v[2] == "1" for v in candidate - ref):
                new_at_cursor.append(index)
                if values[0][0] == "16":
                    new_at_target.append(index)
            widths = lambda group: {v[6] for v in group if len(v) > 6 and v[5] == "line"}
            if widths(candidate) - widths(ref):
                changed_width.append(index)
        if min(v[2] for v in candidate) > max(v[2] for v in ref):
            gains.append(index)
        if min(v[2] for v in candidate) < min(v[2] for v in ref):
            losses.append(index)
    row = dict(project=board, stage=mode)
    ok = not losses and not changed_width
    for field in ("moves", "successful", "at_cursor", "targets", "start_failures", "assertions"):
        for group, suite in (("before", before), ("after", after)):
            values = [trial[field] for trial in suite[board][mode]["trials"]]
            row[group+"_"+field] = " ".join(map(str, values))
        if field in ("successful", "at_cursor", "targets"):
            ok &= min(values) >= max(trial[field] for trial in before[board][mode]["trials"])
        if field in ("start_failures", "assertions"):
            ok &= not any(values)
    row.update(before_variable=len(before[board][mode]["variable_moves"]),
               after_variable=len(after[board][mode]["variable_moves"]),
               new_traces=len(novel), new_trace_moves=" ".join(map(str, novel)),
               cursor_gains=" ".join(map(str, gains)), cursor_losses=" ".join(map(str, losses)),
               new_at_cursor=" ".join(map(str, new_at_cursor)),
               new_at_target=" ".join(map(str, new_at_target)),
               changed_width=" ".join(map(str, changed_width)), outcome_gate=ok)
    return row


def table(dest, timings, label):
    rows = ["# Combined before and after timings", "",
            "All times are median wall milliseconds. Each cell uses three fresh processes. "
            "Speedup divides the Phase 1 median by the combined median. "
            "Negative reductions indicate slower measurements. "
            f"[CPU times, p95, move tails and assertions]({label}.csv) accompany the table. "
            f"The [verification notes]({label}.md) describe the output checks and their limits.", ""]
    for mode in ("warm", "cold"):
        rows.extend([f"## {mode.title()} input files", "",
                     "| Board | Operation | Before ms | After ms | Speedup | Reduction | Check |",
                     "|---|---|---:|---:|---:|---:|---|"])
        for t in timings:
            if t["cache"] == mode:
                rows.append(f"| {t['project']} | {t['stage']} | {t['before_ms']} | {t['after_ms']} "
                            f"| {t['speedup']:.3f}× | {t['reduction_pct']:.2f}% | {t['comparison']} |")
        rows.append("")
    (dest / "comparison.md").write_text("\n".join(rows))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("name")
    parser.add_argument("dest", type=Path)
    parser.add_argument("--plot-control", default="plot-control")
    parser.add_argument("--wave", type=int, default=2, help="wave number for filenames and links")
    args = parser.parse_args()
    base, run = args.root / "baseline", args.root / args.name
    args.dest.mkdir(exist_ok=True, parents=True)
    old, ref, before = collect(base)
    new, current, after = collect(run)
    if old.keys() != new.keys() or ref.keys() != current.keys():
        raise ValueError("workload lists changed")
    m0, m1 = [load(p / "manifest.json") for p in (base, run)]
    for attr in ("inputs", "stock", "cpu", "kernel"):
        if m0[attr] != m1[attr]:
            raise ValueError(f"different {attr}")
    for board in ("jetson", "hubble", "miner"):
        if load(base / (board + ".models.json")) != load(run / (board + ".models.json")):
            raise ValueError(f"different model inventory for {board}")
    controls = load(args.root / args.plot_control / "plots.json")
    if controls["pcbnew"] != m1["binaries"]["_pcbnew.kiface"]:
        raise ValueError("control was run against different pcbnew code")
    images = load(run / "images.json")
    checks, routes, frames, failures = {}, [], [], []
    for key, audit in current.items():
        board, stage = key
        old_hashes = json.loads(ref[key]["normalized_sha256_counts"])
        new_hashes = json.loads(audit["normalized_sha256_counts"])
        old_record, new_record = [load(d / board / stage / "warm1/result.json") for d in (base, run)]
        kind = "different"
        if int(audit["failed"]):
            failures.append((key, "failed trials"))
        if stage in ("shove", "walkaround"):
            row = compare_routes(base, run, key, before, after)
            routes.append(row)
            kind = "preview counts" if row["outcome_gate"] else "preview gate failed"
            if not row["outcome_gate"]:
                failures.append((key, "preview outcomes"))
        elif stage == "render":
            stats = images[board]
            if len(new_hashes) != 1 or after[board]["render"]["max_changed_pixels"] != 0:
                failures.append((key, "unstable pixels"))
            kind = "seeded scalar"
            for domain, values in (("PNG", stats["png_vs_original"]),
                                   ("linear", [stats["linear_vs_original"]])):
                for i, metrics in enumerate(values):
                    frames.append(dict(project=board, domain=domain, comparison=i+1, **metrics))
        elif len(old_hashes) == 1 and old_hashes == new_hashes:
            kind = ("byte exact" if ref[key]["raw"] == audit["raw"] == "1"
                    and old_record["artifacts"] == new_record["artifacts"] else "normalized")
        elif stage in ("gerbers", "drill", "svg", "pdf"):
            control = controls["checks"][board + "/" + stage]
            if (len(old_hashes) == len(new_hashes) == 1 and control["equal"]
                    and control["control"] == control["baseline"] == next(iter(old_hashes))):
                kind = "version control"
        if kind == "different":
            failures.append((key, "unexplained output difference"))
        checks[key] = dict(project=board, stage=stage, comparison=kind,
                           before_raw=ref[key]["raw"], after_raw=audit["raw"],
                           before_failed=ref[key]["failed"], after_failed=audit["failed"],
                           before_normalized=ref[key]["normalized"], after_normalized=audit["normalized"],
                           before_hash_counts=ref[key]["normalized_sha256_counts"],
                           after_hash_counts=audit["normalized_sha256_counts"],
                           before_counts=json.dumps(old_record["counts"], sort_keys=True),
                           after_counts=json.dumps(new_record["counts"], sort_keys=True))
    timings = []
    for key, a in old.items():
        b = new[key]
        first, last = float(a["wall_ms"]), float(b["wall_ms"])
        row = dict(project=key[0], stage=key[1], cache=key[2], before_ms=a["wall_ms"],
                   after_ms=b["wall_ms"], speedup=first/last, reduction_pct=100*(1-last/first),
                   target_met=last <= first/10, comparison=checks[key[:2]]["comparison"])
        for field in ("p95_ms", "cpu_ms", "cpu_p95_ms", "move_ms", "move_p95_ms", "assertions"):
            row["before_"+field] = a[field]
            row["after_"+field] = b[field]
        timings.append(row)
    label = f"wave{args.wave}"
    table(args.dest, timings, label)
    (args.dest / f"{label}-measurements.csv").write_bytes((run / "measurements.csv").read_bytes())
    write(args.dest / f"{label}.csv", timings)
    write(args.dest / "equivalence.csv", list(checks.values()))
    write(args.dest / "routes.csv", routes)
    write(args.dest / "images.csv", frames)
    print("Compared", len(timings), "timing cells and", len(checks), "workloads")
    if failures:
        raise SystemExit(failures)


if __name__ == "__main__":
    main()
