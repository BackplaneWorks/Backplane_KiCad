#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the evidence on disk and count exact and normalized output variants."""
import argparse
from collections import Counter
import csv
from functools import lru_cache
from hashlib import sha256
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench


def sha(data):
    return sha256(data).hexdigest()


def encode(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":")).encode()


def step(data):
    """KiCad OCCT text format. Retain geometry byte for byte and label the style DAG.

    Only renumber the presentation suffix, keeping its ordered edges, shared
    nodes and all references back to the original geometry. Reject unsupported
    layouts instead of approximating general STEP equivalence.
    """
    data = re.sub(rb"(?m)^(FILE_NAME\('board.step',')\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d'", rb"\1'", data)
    marker = re.search(rb"(?m)^#(\d+) = MECHANICAL_DESIGN_GEOMETRIC_PRESENTATION_REPRESENTATION", data)
    if marker is None:
        return data
    start = int(marker[1])
    prefix = data[:marker.start()]
    if any(int(n) >= start for n in re.findall(rb"#(\d+)", prefix)):
        raise ValueError("forward reference into the presentation section")
    end = b"ENDSEC;\nEND-ISO-10303-21;\n"
    if not data.endswith(end):
        raise ValueError("unexpected STEP trailer")
    suffix = data[marker.start():-len(end)]
    nodes, targets = {}, set()
    # Preserve all quoted strings. These exports wrap lines only between tokens.
    pattern = re.compile(rb"'(?:[^']|'')*'|#(\d+)|\s+")
    for n, record in enumerate(suffix.split(b";\n")[:-1], start):
        label, body = record.split(b" = ", 1)
        if label != b"#%d" % n or b";" in body or b"\x00" in body:
            raise ValueError("unexpected STEP record")
        edges = []

        def replace(match):
            if match[1]:
                target = int(match[1])
                if target >= start:
                    edges.append(target)
                    targets.add(target)
                    return b"\x00"
                return match[0]
            if match[0].startswith(b"'"):
                return match[0]
            return b""

        normalized = pattern.sub(replace, body)
        nodes[n] = normalized, edges
    if not suffix.endswith(b";\n") or not targets.issubset(nodes):
        raise ValueError("broken presentation section")

    @lru_cache(None)
    def signature(n):
        text, refs = nodes[n]
        return sha(text + b"".join(signature(child).encode() for child in refs))

    # Give each node a canonical index in a root-first walk. Reuse the same
    # index on repeated visits so even changed sharing changes the digest.
    labels = {}
    records = []

    def visit(n):
        if n not in labels:
            labels[n] = len(labels)
            text, refs = nodes[n]
            edges = [visit(ref) for ref in refs]
            records.append((labels[n], sha(text), edges))
        return labels[n]

    roots = [visit(n) for n in sorted(nodes.keys() - targets, key=signature)]
    if len(labels) != len(nodes):
        raise ValueError("unreachable presentation record")
    return prefix + encode([roots, records]) + end


DATE = rb"\d{4}-\d\d-\d\d[T ]\d\d:\d\d:\d\d"


def canonical(path, stage, data):
    if stage in ("drc_cli", "erc"):
        report = json.loads(data)
        del report["date"]
        for group in [report] + report.get("sheets", []):
            for key in ("violations", "schematic_parity", "unconnected_items"):
                if key in group:
                    group[key].sort(key=encode)
        return encode(report)
    if path.name == "models.json":
        models = json.loads(data)
        if Path(models["output"]) != path.with_name("board.step"):
            raise ValueError("model report belongs to another export")
        del models["output"]
        return encode(models)
    if stage == "step":
        return step(data)
    if stage == "pdf":
        return re.sub(rb"(?m)^/CreationDate \(D:\d{4}(:\d\d){5}\)$", b"/CreationDate", data)
    if stage == "svg":
        return re.sub(rb"(?m)^(<title>SVG Image created as .*? date )" + DATE + rb" </title>", rb"\1</title>", data)
    if path.suffix == ".gbrjob":
        job = json.loads(data)
        del job["Header"]["CreationDate"]
        return encode(job)
    if stage in ("drill", "gerbers"):
        data = re.sub(rb"(?m)^((?:; #@! |%)TF\.CreationDate,)" + DATE, rb"\1", data)
        return re.sub(rb"(?m)^((?:G04 Created by KiCad |; DRILL file KiCad ).*? date )" + DATE, rb"\1", data)
    return data


def fingerprint(path, stage):
    record = json.loads(path.read_bytes())
    if not record["timing_complete"]:
        raise ValueError(f"missing measurement {path}")
    out = path.parent / "output"
    artifacts = record["artifacts"]
    if {str(p.relative_to(out)) for p in out.rglob("*") if p.is_file()} != set(artifacts):
        raise ValueError(f"artifact inventory changed {path}")
    hashes = {}
    for name, info in artifacts.items():
        data = (out / name).read_bytes()
        if len(data) != info["bytes"] or sha(data) != info["sha256"]:
            raise ValueError(f"artifact changed {path} {name}")
        hashes[name] = sha(canonical(out / name, stage, data))
    return sha(encode(artifacts)), sha(encode(hashes)), record["checks_passed"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run", type=Path)
    args = ap.parse_args()
    run = args.run.resolve()
    rows = []
    for project in ("jetson", "miner", "hubble", "libraries"):
        for stage in bench.LIB if project == "libraries" else bench.ENGINE + bench.CLI:
            folder = run / project / stage
            values = [fingerprint(p, stage) for p in sorted(folder.glob("[cw]*[0-9]/result.json"))]
            normalized = Counter(item[1] for item in values)
            rows.append(dict(project=project, stage=stage, n=len(values),
                             failed=sum(not item[2] for item in values),
                             raw=len({item[0] for item in values}), normalized=len(normalized),
                             normalized_sha256_counts=encode(normalized).decode()))
    with (run / "audit.csv").open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    problems = [r for r in rows if r["n"] != 6 or r["failed"] or r["normalized"] != 1]
    for row in problems:
        print({k: v for k, v in row.items() if k != "normalized_sha256_counts"})
    print(len(rows), "workloads,", len(problems), "incomplete, variable or failing")
    if problems:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
