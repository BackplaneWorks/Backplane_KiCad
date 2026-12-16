#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Symbolize inclusive CPU samples. Count a function at most once per stack."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench
import hotspots


def resolve(folder, addresses):
    maps = []
    for line in (folder / "maps").read_text().splitlines():
        span, _, off, _, _, obj = line.split(maxsplit=5)
        if obj.startswith("/") and Path(obj).is_file():
            lo, hi = [int(s, 16) for s in span.split("-")]
            maps.append((lo, hi, int(off, 16), obj))
    lookup = {}
    objects = defaultdict(dict)
    for pc in addresses:
        owners = {(obj, pc-lo+off) for lo, hi, off, obj in maps if lo <= pc < hi}
        lookup[pc] = ("[unmapped]", "?")
        if len(owners) == 1:
            obj, offset = owners.pop()
            for start, end, delta in hotspots.load_segments(obj):
                if start <= offset < end:
                    objects[obj][pc] = offset+delta
                    break
    tool = shutil.which("llvm-symbolizer") or "llvm-symbolizer-21"
    for obj, pcs in objects.items():
        result = subprocess.check_output([tool, "--obj", obj, "--no-inlines", "--demangle"],
                                         input="".join(f"{x:#x}\n" for x in pcs.values()), text=True)
        for pc, group in zip(pcs, result.strip().split("\n\n"), strict=True):
            fn, pos = group.splitlines()[:2]
            loc = pos.rsplit(":", 1)[0].removeprefix(str(bench.SOURCE) + "/")
            lookup[pc] = (Path(obj).name if fn == "??" else fn, loc)
    return lookup


def analyze(folder):
    rec = json.loads((folder / "result.json").read_bytes())
    events = rec.get("events_ns", [])
    samples = [(s[0], [pc for pc in s[2:] if pc]) for s in
               struct.iter_unpack("<50Q", (folder / "stacks").read_bytes())]
    info = resolve(folder, {p for _, chain in samples for p in chain})
    folded = Counter()
    calls = defaultdict(Counter)
    lines = defaultdict(Counter)
    totals = Counter()
    per_move = defaultdict(Counter)
    for event, pcs in samples:
        frames = [info[pc] for pc in pcs]
        names = {fn for fn, _ in frames}
        folded[";".join(f"{name} @ {loc}".replace(";", ",") for name, loc in reversed(frames))] += 1
        keys = ["all"]
        if rec.get("moves"):
            if not 1 <= event <= len(events):
                raise ValueError(event)
            keys.append("slow" if events[event-1][0] > 50000000 else "fast")
            per_move[event].update(names)
        for group in keys:
            calls[group].update(names)
            lines[group].update(set(frames))
            totals[group] += 1
    with (folder / "stacks.folded").open("w") as out:
        for trace, n in folded.items():
            print(trace, n, file=out)
    result = {}
    for group, n in totals.items():
        result[group] = dict(samples=n, inclusive=[(name, count, 100*count/n)
                               for name, count in calls[group].most_common()],
                             sites=[(*key, count, 100*count/n) for key, count in lines[group].most_common()])
    if rec.get("moves"):
        result["moves"] = [dict(event=i, ms=w/1e6, callers=per_move[i].most_common(25))
                           for i, (w, c) in enumerate(events, 1) if w > 50000000]
    (folder / "inclusive.json").write_text(json.dumps(result, indent=1))
    print(rec["project"], rec["stage"], len(samples), "samples", flush=True)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    args = ap.parse_args()
    for file in sorted(args.root.glob("*/*/profile*/stacks")):
        if not file.with_name("inclusive.json").exists():
            analyze(file.parent)
