# SPDX-License-Identifier: GPL-3.0-or-later
"""Retain every sample, including unresolved frames, in the denominator."""
import collections
import functools
import json
from pathlib import Path
import shutil
import struct
import subprocess


def mappings(pid, destination, stop):
    records = set()
    try:
        while not stop.is_set():
            for line in Path(f"/proc/{pid}/maps").read_text().splitlines():
                columns = line.split(maxsplit=5)
                if len(columns) == 6 and "x" in columns[1]:
                    records.add(line)
            stop.wait(.01)
    except (FileNotFoundError, ProcessLookupError):
        pass
    destination.write_text("\n".join(sorted(records)))


@functools.cache
def load_segments(obj):
    segments = []
    for line in subprocess.check_output(["readelf", "-lW", obj], text=True).splitlines():
        fields = line.split()
        if fields and fields[0] == "LOAD" and "E" in line:
            offset, base = (int(n, 16) for n in fields[1:3])
            segments.append((offset, offset + int(fields[4], 16), base - offset))
    return segments


def summarize(directory, source):
    samples = collections.Counter(x for x, in struct.iter_unpack("<Q", (directory / "pcs").read_bytes()))
    frames = collections.Counter()
    by_object = collections.defaultdict(collections.Counter)
    regions = []
    for line in (directory / "maps").read_text().splitlines():
        span, _, offset, _, _, obj = line.split(maxsplit=5)
        if obj.startswith("/") and Path(obj).is_file():
            lo, hi = [int(v, 16) for v in span.split("-")]
            regions.append((lo, hi, int(offset, 16), obj))
    for pc, count in samples.items():
        matches = {(obj, pc - lo + off) for lo, hi, off, obj in regions if lo <= pc < hi}
        if len(matches) != 1:
            frames["[unmapped or ambiguous]", "?"] += count
            continue
        obj, file_offset = matches.pop()
        for start, end, delta in load_segments(obj):
            if start <= file_offset < end:
                by_object[obj][file_offset + delta] += count
                break
        else:
            frames[Path(obj).name, "?"] += count
    tool = shutil.which("llvm-symbolizer") or "llvm-symbolizer-21"
    for obj, counts in by_object.items():
        addresses = "".join(f"{addr:#x}\n" for addr in counts)
        output = subprocess.check_output([tool, "--no-inlines", "--demangle", "--obj", obj],
                                         input=addresses, text=True)
        groups = output.strip().split("\n\n")
        for pair, count in zip(groups, counts.values(), strict=True):
            function, pos = pair.splitlines()[:2]
            location = pos.rsplit(":", 1)[0].removeprefix(str(source) + "/")
            if location.startswith("??"):
                location = Path(obj).name
            frames[location, function] += count
    assert sum(frames.values()) == sum(samples.values())
    result = [{"where": loc, "function": fn, "samples": n, "pct": 100*n/sum(samples.values())}
              for (loc, fn), n in frames.most_common()]
    (directory / "hotspots.json").write_text(json.dumps(result, indent=2))
    return result
