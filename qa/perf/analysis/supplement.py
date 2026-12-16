#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pool extra independent warm profiles of very short operations without retiming."""
import argparse
import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import bench


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run", type=Path)
    ap.add_argument("build", type=Path)
    ap.add_argument("--samples", type=int, default=100)
    args = ap.parse_args()
    dest = args.run.resolve()
    root, build = dest.parent, args.build.resolve()
    lock = (root / "runner.lock").open("a")
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    metadata = json.loads((dest / "manifest.json").read_bytes())
    if sorted(os.sched_getaffinity(0)) != metadata["cpu"] or os.uname().release != metadata["kernel"]:
        raise RuntimeError("host changed")
    if subprocess.check_output(["git", "rev-parse", "HEAD"], text=True, cwd=bench.SOURCE).strip() != metadata["git"]:
        raise RuntimeError("revision changed")
    for name, digest in metadata["harness"].items():
        if bench.digest(bench.HERE / name) != digest:
            raise RuntimeError(f"{name} changed")
    for name in ("qa_pcbnew", "qa_eeschema", "sample.so"):
        if bench.digest(build / "perf" / name) != metadata["binaries"][name]:
            raise RuntimeError(f"{name} changed")
    for group in ("inputs", "stock"):
        checksums = root / (group + ".sha256")
        if bench.digest(checksums) != metadata[group]:
            raise RuntimeError(f"{group} changed")
        subprocess.run(["sha256sum", "--quiet", "-c", checksums], cwd=root / group, check=True)

    home = dest / "home"
    env = bench.make_env(root, build, home)
    for first in sorted(dest.glob("*/*/profile1/result.json")):
        path = first.parents[1]
        project, stage = path.parent.name, path.name
        if stage not in ("pcb_load", "sch_load", "connectivity", "ratsnest", "fill", "sym_table", "fp_table"):
            continue
        pcb, layers, _ = bench.facts(root, project, env)
        if pcb:
            files = sorted(p for p in pcb.parent.rglob("*") if p.is_file() and p.suffix != ".lck")
            if project == "miner":
                files += sorted((root / "inputs/mech").glob("*.step"))
        else:
            files = [home / "config/kicad/10.99" / ("sym-lib-table" if stage == "sym_table" else "fp-lib-table")]
        total = 0
        expected = json.loads(first.read_bytes())["artifacts"]
        for i in range(1, 257):
            trial = f"profile{i}"
            bench.trial(root, build, dest, env, project, stage, pcb, layers, trial, files)
            record = json.loads((path / trial / "result.json").read_bytes())
            if not record["checks_passed"] or record["artifacts"] != expected:
                raise RuntimeError(f"{path / trial} diverged")
            total += record["samples"]
            if total >= args.samples:
                break
        print(project, stage, total, "CPU samples from", i, "profiles", flush=True)
        if total < args.samples:
            raise RuntimeError("insufficient CPU samples")
    subprocess.run(["sha256sum", "--quiet", "-c", root / "inputs.sha256"], cwd=root / "inputs", check=True)


if __name__ == "__main__":
    main()
