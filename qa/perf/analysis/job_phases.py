#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build untimed library probe and job handler checkpoints in BUILD/phases."""
import argparse
import concurrent.futures
import json
from pathlib import Path
import shlex
import subprocess

ap = argparse.ArgumentParser()
ap.add_argument("build", type=Path)
args = ap.parse_args()
build = args.build.resolve()
dest = build / "phases"
here = Path(__file__).resolve().parent
for sub in ("kicad", "perf"):
    (dest / sub).mkdir(parents=True, exist_ok=True)
for file in ("kicad-cli", "_cvpcb.kiface", "_gerbview.kiface"):
    link = dest / "kicad" / file
    if not link.exists():
        link.symlink_to(build / "kicad" / file)
db = json.loads((build / "compile_commands.json").read_bytes())
header = r'''
#include <chrono>
#include <cstdio>
namespace {
struct JobClock
{
    using Clock = std::chrono::steady_clock;
    Clock::time_point last = Clock::now();
    void mark( const char* label )
    {
        auto now = Clock::now();
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>( now - last ).count();
        std::fprintf( stderr, "KPERF_JOB %s %lld\n", label, (long long) ns );
        last = now;
    }
    ~JobClock() { mark( "finish" ); }
};
}
'''


def checkpoints(text, signature, steps):
    i = text.index("\n{", text.index(signature)) + 2
    text = text[:i] + "\n    JobClock clockProbe;" + text[i:]
    for marker, tag in steps:
        i = text.index(marker, i)
        add = f'clockProbe.mark( "{tag}" );\n    '
        text = text[:i] + add + text[i:]
        i += len(add) + len(marker)
    return text


def build_one(spec):
    module, probe = spec
    target = "qa_" + module if probe else module + "_kiface"
    fragment = f"/qa/tests/{module}/test_module.cpp" if probe else f"/{module}_jobs_handler.cpp"
    entry, = [e for e in db if e["file"].endswith(fragment)]
    src = here.parent / "probe.cpp" if probe else Path(entry["file"])
    text = src.read_text()
    if probe:
        text = checkpoints(text, "void libraries(", [
            ("adapter.AsyncLoad();", "table"), ("adapter.BlockUntilLoaded();", "submit"),
            ("for( const wxString& lib : libs )", "wait"), ("BOOST_REQUIRE( !libs.empty()", "names")])
    elif module == "eeschema":
        text = checkpoints(text, "::JobSchErc( JOB*", [
            ("if( !sch )", "schematic"), ("SYMBOL_LIBRARY_ADAPTER* adapter", "setup"),
            ("ERC_TESTER ercTester", "libraries"), ("markersProvider->SetSeverities", "tests")])
    else:
        text = checkpoints(text, "::JobExportDrc( JOB*", [
            ("if( !brd )", "board"), ("adapter->AsyncLoad", "setup"),
            ("if( drcJob->GetConfiguredOutputPath", "libraries"),
            ("if( checkParity )", "rules"), ("if( drcJob->m_refill", "parity"),
            ("drcEngine->SetProgressReporter", "fill"), ("drcEngine->RunTests", "prepare"),
            ("commit.Push", "engine")])
        for job, marker in (("Pdf", "return plotJob("), ("Svg", "return plotJob("),
                            ("Gerbers", "for( PCB_LAYER_ID layer : layersToPlot.UIOrder()"),
                            ("Step", "if( !stepExporter.Export()"),
                            ("Drill", "if( !excellonWriter->CreateDrillandMapFilesSet")):
            text = checkpoints(text, "::JobExport" + job + "( JOB*", [
                ("if( !brd )", "board"), (marker, "setup")])
    temp = dest / (target + ".cpp")
    temp.write_text(header + text)
    cc = shlex.split(entry["command"])
    original = cc[cc.index("-o")+1]
    obj = str(temp.with_suffix(".o"))
    cc[cc.index("-o")+1] = obj
    cc[cc.index(entry["file"])] = str(temp)
    subprocess.run(["ccache", *cc, "-iquote", str(src.parent)], cwd=build, check=True)
    cmds = subprocess.check_output(["ninja", "-t", "commands", target], cwd=build, text=True)
    binary = dest / ("perf/" + target if probe else "kicad/_" + module + ".kiface")
    line = cmds.splitlines()[-1]
    link = shlex.split(line.split(" && ")[1])
    link[link.index("-o")+1] = str(binary)
    if probe:
        link = [v for v in link if f"CMakeFiles/{target}.dir/" not in v
                or v.endswith(("common_mocks.cpp.o", "test_module.cpp.o"))
                or v.startswith("--dependency-file=")]
    elif original in link:
        link.remove(original)
    link = [("--dependency-file=" + str(binary) + ".d") if v.startswith("--dependency-file=")
            else v for v in link]
    link.insert(link.index("-o"), obj)
    subprocess.run(link, cwd=build, check=True)


with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
    list(pool.map(build_one, [(mod, qa) for mod in ("pcbnew", "eeschema") for qa in (True, False)]))
