#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize inclusive KiCad sites, ear tests and provider diagnostics separately from timed runs."""
import argparse
from collections import Counter
import csv
import json
from pathlib import Path
import re


def emit(path, rows):
    with path.open("w", newline="") as out:
        writer = csv.DictWriter(out, fieldnames=rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def ear_origin(trace):
    # A stack may include several of these frames. Assign it once, giving
    # precedence to the consumer over its nested triangulation calls.
    for token, title in (("ZONE_FILLER::", "fill"), ("zone_filler.cpp", "fill"),
                         ("KIFONT::OUTLINE_GLYPH", "font"), ("ConvertPolygonToTriangles", "3D"),
                         ("BOARD::CacheTriangulation", "board connectivity"),
                         ("ZONE::CacheTriangulation", "other zone")):
        if token in trace:
            return title
    return "other"


def tracked_frames(stage):
    # Keep the same functions before and after even when they cease to be
    # among the most frequent source locations. Match the nullary UUID ctor.
    if stage in ("fp_search", "sym_search"):
        return ("KIID::KIID()", "mprotect", "DSNLEXER::NextTok()")
    if stage in ("pcb_load", "sch_load"):
        return ("DSNLEXER::NextTok()", "FILE_LINE_READER::ReadLine()", "inflate",
                "PCB_IO_KICAD_SEXPR_PARSER::parseBOARD()", "SCH_IO_KICAD_SEXPR_PARSER::ParseSchematic")
    if stage in ("drc_engine", "drc_cli", "erc"):
        return ("DRC_ENGINE::IsErrorLimitExceeded", "NETLIST_EXPORTER_BASE::footprintPads",
                "DRC_TEST_PROVIDER::forEachGeometryItem", "DRC_ENGINE::EvalRules")
    if stage == "step":
        return ("STEP_PCB_MODEL::readSTEP",)
    if stage in ("pdf", "svg", "gerbers"):
        return ("deflate", "BRDITEMS_PLOTTER::PlotFootprintGraphicItems")
    if stage == "fill":
        return ("Clipper2Lib::ClipperBase::ExecuteInternal", "SHAPE_POLY_SET::inflate2")
    return ()


def samples(root, names):
    sites, ears, functions = [], [], []
    for run in names:
        for path in sorted((root/run).glob("*/*/profile*/inclusive.json")):
            project, stage, profile = path.parts[-4:-1]
            group = json.loads(path.read_bytes()).get("all", {})
            total = group.get("samples", 0)
            key = dict(run=run, project=project, stage=stage, profile=profile, samples=total)
            for name in tracked_frames(stage):
                for fn, count, _ in group.get("inclusive", []):
                    if fn == name or fn.startswith(name + "("):
                        functions.append(dict(**key, function=fn, count=count,
                                              inclusive_pct=round(100*count/total, 3)))
            # Do not publish private process paths or template expansions.
            selected = [(fn, loc, n) for fn, loc, n, _ in group.get("sites", [])
                        if loc.startswith(("common/", "eeschema/", "pcbnew/", "cvpcb/",
                                           "include/", "libs/kimath/", "3d-viewer/"))
                        and not loc.endswith(":0")]
            for fn, loc, n in selected[:15]:
                label = fn.split("(")[0].split("<")[0]
                sites.append(dict(**key, location=loc, caller=label[:96], count=n,
                                  inclusive_pct=round(100*n/total, 3)))
            counts = Counter()
            with path.with_name("stacks.folded").open() as stacks:
                for line in stacks:
                    if "VERTEX::isEar" in line:
                        trace, count = line.rstrip().rsplit(" ", 1)
                        counts[ear_origin(trace)] += int(count)
            n = counts.total()
            ears.append(dict(**key, ear_samples=n, ear_pct=round(100*n/total, 3) if total else "",
                             connectivity=counts["board connectivity"], fill=counts["fill"],
                             viewer=counts["3D"], font=counts["font"],
                             other_zone=counts["other zone"], other=counts["other"]))
    return sites, ears, functions


def providers(root, runs):
    results = []
    for run in runs:
        for path in sorted((root/run).glob("*/drc_*/timer/stderr")):
            project, stage = path.parts[-4:-2]
            matches = re.findall(r"^DRCPROF\t([^\t\n]+)\twall_ms=([0-9.]+)\tcpu_ms=([0-9.]+)",
                                 path.read_text(errors="replace"), re.M)
            if not any(label == "drc.total" for label, _, _ in matches):
                raise ValueError(path)
            for scope, wall, cpu in matches:
                results.append(dict(run=run, project=project, stage=stage, scope=scope,
                                    wall_ms=wall, cpu_ms=cpu))
    return results


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--profiles", nargs="+", required=True)
    parser.add_argument("--timers", nargs="+", required=True)
    args = parser.parse_args()
    sites, ears, functions = samples(args.root, args.profiles)
    emit(args.output/"inclusive.csv", sites)
    emit(args.output/"ear-tests.csv", ears)
    if functions:
        emit(args.output/"functions.csv", functions)
    emit(args.output/"providers.csv", providers(args.root, args.timers))


if __name__ == "__main__":
    main()
