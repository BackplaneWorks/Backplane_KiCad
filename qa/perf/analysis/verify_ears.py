#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Recheck every pruned ear candidate in an untimed private QA runner."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("build", type=Path)
build = parser.parse_args().build.resolve()
dest = build / "verify-ears"
(dest / "perf").mkdir(parents=True, exist_ok=True)
if not (dest / "kicad").exists():
    (dest / "kicad").symlink_to(build / "kicad")
entry, = [e for e in json.loads((build / "compile_commands.json").read_bytes())
          if e["file"].endswith("/geometry/vertex_set.cpp")]
src = Path(entry["file"])
text = src.read_text()
i = text.index("                    it = end;", text.index("if( dx * dy < 0x1p52 )"))
text = text[:i] + r'''
                    unsigned long long count = 0;
                    for( auto q = it; q != end && q->z <= maxZ; ++q )
                    {
                        ++count;
                        if( q->v->next && blocksEar( q->v ) )
                        {
                            std::fprintf( stderr, "KPERF missed an ear blocker\n" );
                            std::abort();
                        }
                    }
                    earChecks.count.fetch_add( count, std::memory_order_relaxed );
''' + text[i:]
tmp = dest / src.name
tmp.write_text(r'''
#include <atomic>
#include <cstdio>
#include <cstdlib>
static struct EarChecks
{
    std::atomic<unsigned long long> count{ 0 };
    ~EarChecks() { std::fprintf( stderr, "KPERF_RECHECKED %llu\n", count.load() ); }
} earChecks;
''' + text)
cc = shlex.split(entry["command"])
obj = str(tmp.with_suffix(".o"))
cc[cc.index("-o")+1] = obj
cc[cc.index(entry["file"])] = str(tmp)
subprocess.run(["ccache", *cc, "-iquote", str(src.parent)], cwd=build, check=True)
commands = subprocess.check_output(["ninja", "-t", "commands", "qa_pcbnew"], cwd=build, text=True)
link = shlex.split(commands.splitlines()[-1].split(" && ")[1])
binary = dest / "perf/qa_pcbnew"
link[link.index("-o")+1] = str(binary)
link = [arg if not arg.startswith("--dependency-file=") else "--dependency-file=" + str(binary) + ".d"
        for arg in link if "CMakeFiles/qa_pcbnew.dir/" not in arg
        or arg.endswith(("common_mocks.cpp.o", "test_module.cpp.o")) or arg.startswith("--dependency-file=")]
link[link.index("-o"):link.index("-o")] = [obj, str(build / "perf/qa_pcbnew.o")]
subprocess.run(link, cwd=build, check=True)
