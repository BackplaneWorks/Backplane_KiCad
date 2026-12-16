#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Re-link the two QA runners with one extra Boost test, leaving stock targets untouched."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess

here = Path(__file__).resolve().parent
ap = argparse.ArgumentParser()
ap.add_argument("build", type=Path)
ap.add_argument("--compile-only", action="store_true")
args = ap.parse_args()
build = args.build.resolve()
out = build / "perf"
out.mkdir(exist_ok=True)
db = json.loads((build / "compile_commands.json").read_text())

def run(cmd):
    subprocess.run(cmd, cwd=build, check=True)

run(["cc", "-O2", "-shared", "-fPIC", "-o", str(out / "sample.so"),
     str(here / "sample.c"), "-pthread", "-ldl", "-lrt"])
for module, probe in [("pcbnew", "probe"), ("eeschema", "probe"), ("pcbnew", "gl")]:
    name = "qa_" + (module if probe != "gl" else probe)
    target = "qa_" + module
    entry, = [e for e in db if e["file"].endswith(f"/qa/tests/{module}/test_module.cpp")]
    cc = shlex.split(entry["command"])
    obj = str(out / (name + ".o"))
    cc[cc.index("-o") + 1] = obj
    cc[cc.index(entry["file"])] = str(here / (probe + ".cpp"))
    if probe == "gl":
        cc.append("-I" + str(here.parents[1] / "3d-viewer/3d_rendering"))
    run(["ccache"] + cc)
    if args.compile_only:
        continue
    cmds = subprocess.check_output(["ninja", "-t", "commands", target], cwd=build, text=True)
    line, = [c for c in cmds.splitlines() if f" -o qa/tests/{module}/{target} " in c]
    link = shlex.split(line.split(" && ")[1])
    link[link.index("-o") + 1] = str(out / name)
    # Keep the original QA bootstrap and mocks, registering just the perf test.
    # The GL process supplies a wxApp main so it can create an isolated context.
    boot = ("common_mocks.cpp.o",) if probe == "gl" else ("common_mocks.cpp.o", "test_module.cpp.o")
    link = [v for v in link if f"CMakeFiles/{target}.dir/" not in v or v.endswith(boot)
            or v.startswith("--dependency-file=")]
    link = [("--dependency-file=" + str(out / (name + ".d")))
            if v.startswith("--dependency-file=") else v for v in link]
    link.insert(link.index("-o"), obj)
    run(link)
