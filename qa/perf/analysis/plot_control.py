#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Untimed control for title block glyphs and build identifiers in plot headers."""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench
import audit


def build_control(build, baseline):
    # Only the strings in common/build_version.cpp change. Relink a private copy of
    # libkicommon. Neither the actual timed build nor its generated headers change.
    out = build / "plot-control"
    out.mkdir(exist_ok=True)
    old = json.loads((baseline / "manifest.json").read_bytes())["git"]
    version = None
    for gerber in (baseline / "jetson/gerbers/warm1/output").glob("*.gtl"):
        match = re.search(rb"(?m)^%TF.GenerationSoftware,KiCad,Pcbnew,([a-zA-Z0-9._-]+)\*%",
                          gerber.read_bytes())
        if match:
            version = match[1].decode()
    if not version or not re.fullmatch(r"[a-f0-9]{40}", old) or not version.endswith("-g" + old[:11] + "-bp.17.3"):
        raise ValueError("unrecognized baseline version")
    db = json.loads((build / "compile_commands.json").read_bytes())
    entry, = [row for row in db if row["file"].endswith("/common/build_version.cpp")]
    temp = out / "control.cpp"
    temp.write_text(f'''#define INCLUDE_KICAD_VERSION
#include <kicad_build_version.h>
#undef INCLUDE_KICAD_VERSION
#undef KICAD_VERSION_FULL
#undef KICAD_VERSION
#undef KICAD_COMMIT_HASH
#define KICAD_VERSION_FULL "{version}"
#define KICAD_VERSION "{version.removesuffix('-bp.17.3')}"
#define KICAD_COMMIT_HASH "{old}"
#include "{entry['file']}"
''')
    cc = shlex.split(entry["command"])
    obj = str(out / "control.o")
    original = cc[cc.index("-o")+1]
    cc[cc.index("-o")+1] = obj
    cc[cc.index(entry["file"])] = str(temp)
    subprocess.run(["ccache", *cc], cwd=build, check=True)
    cmds = subprocess.check_output(["ninja", "-t", "commands", "kicommon"], cwd=build, text=True)
    line, = [line for line in cmds.splitlines()
             if original in line and " -o common/libkicommon.so." in line]
    link = shlex.split(line.split(" && ")[1])
    lib = out / Path(link[link.index("-o")+1]).name
    link[link.index("-o")+1] = str(lib)
    link[link.index(original)] = obj
    link = ["--dependency-file=" + str(out / "control.d") if arg.startswith("--dependency-file=")
            else arg for arg in link]
    subprocess.run(link, cwd=build, check=True)
    return lib, version


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("build", type=Path)
    parser.add_argument("name")
    args = parser.parse_args()
    root, build = args.root.resolve(), args.build.resolve()
    baseline = root / "baseline"
    dest = root / args.name
    home = dest / "home"
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True, exist_ok=True)
    for name in ("sym-lib-table", "fp-lib-table"):
        shutil.copyfile(root / "stock/template" / name, config / name)
    lib, version = build_control(build, baseline)
    env = bench.make_env(root, build, home)
    env["LD_LIBRARY_PATH"] = str(lib.parent) + os.pathsep + env.get("LD_LIBRARY_PATH", "")
    resolved = subprocess.check_output(["ldd", build / "kicad/kicad-cli"], env=env, text=True)
    if str(lib) not in resolved:
        raise RuntimeError("wrong control library")
    checks = {}
    for board in ("jetson", "hubble", "miner"):
        pcb, layers, _ = bench.facts(root, board, env)
        for stage in ("drill", "gerbers", "svg", "pdf"):
            bench.trial(root, build, dest, env, board, stage, pcb, layers, "control", [pcb])
            rel = Path(board) / stage
            trial = dest / rel / "control/result.json"
            ref = baseline / rel / "warm1/result.json"
            actual = audit.fingerprint(trial, stage)
            expected = audit.fingerprint(ref, stage)
            checks[str(rel)] = dict(equal=actual[1] == expected[1] and actual[2],
                                    control=actual[1], baseline=expected[1])
    result = dict(version=version, control_library=bench.digest(lib),
                  pcbnew=bench.digest(build / "pcbnew/_pcbnew.kiface"), checks=checks)
    (dest / "plots.json").write_text(json.dumps(result, indent=2) + "\n")
    if not all(item["equal"] for item in checks.values()):
        raise SystemExit("plot differences remain")


if __name__ == "__main__":
    main()
