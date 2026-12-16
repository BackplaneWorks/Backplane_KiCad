#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Collect fresh-process KiCad timings, output artifacts and separate CPU profiles."""
import argparse
import ctypes
from datetime import datetime, timezone
import hashlib
import fcntl
import json
import mmap
import os
from pathlib import Path
import re
import shutil
import subprocess
import threading
import time

import hotspots

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[1]
ENGINE = ["pcb_load", "sch_load", "connectivity", "ratsnest", "fill", "drc_engine",
          "walkaround", "shove", "opengl"]
LIB = ["sym_table", "fp_table", "sym_search", "fp_search"]
CLI = ["drill", "gerbers", "svg", "pdf", "erc", "drc_cli", "render", "step"]
LIBC = ctypes.CDLL(None, use_errno=True)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fixture_cache(files, cold):
    # Evict only private files. mincore checks residency without faulting in data.
    cached = total = 0
    for path in files:
        size = path.stat().st_size
        if not size:
            continue
        with path.open("rb") as stream:
            if cold:
                os.posix_fadvise(stream.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
            else:
                while stream.read(1024 * 1024):
                    pass
            length = (size + mmap.PAGESIZE - 1) // mmap.PAGESIZE
            pages = (ctypes.c_ubyte * length)()
            with mmap.mmap(stream.fileno(), size, access=mmap.ACCESS_COPY) as mm:
                address = ctypes.addressof(ctypes.c_char.from_buffer(mm))
                if LIBC.mincore(ctypes.c_void_p(address), ctypes.c_size_t(size), pages):
                    raise OSError(ctypes.get_errno(), "mincore")
                cached += sum(bytes(pages))
                total += length
    return dict(resident=cached, total=total)


def run_child(cmd, env, directory, profile):
    stop = threading.Event()
    with (directory / "stdout").open("wb") as stdout, (directory / "stderr").open("wb") as stderr:
        start = time.monotonic_ns()
        p = subprocess.Popen(cmd, cwd=directory, env=env, stdout=stdout, stderr=stderr)
        if profile:
            monitor = threading.Thread(target=hotspots.mappings, args=(p.pid, directory / "maps", stop))
            monitor.start()
        _, status, usage = os.wait4(p.pid, 0)
        elapsed = time.monotonic_ns() - start
        p.returncode = os.waitstatus_to_exitcode(status)
        if profile:
            stop.set()
            monitor.join()
    return dict(returncode=p.returncode, wall_ns=elapsed, user_ns=round(usage.ru_utime * 1e9),
                sys_ns=round(usage.ru_stime * 1e9), rss_kib=usage.ru_maxrss,
                major_faults=usage.ru_majflt, involuntary_switches=usage.ru_nivcsw)


def cli_args(stage, pcb, layers, out):
    sch = pcb.with_suffix(".kicad_sch")
    if stage == "drc_cli":
        return ["pcb", "drc", "--format", "json", "--severity-all", "--all-track-errors",
                "--schematic-parity", "--refill-zones", "-o", out / "drc.json", pcb]
    if stage == "erc":
        return ["sch", "erc", "--format", "json", "--severity-all", "-o", out / "erc.json", sch]
    if stage == "render":
        return ["pcb", "render", "--width", "1600", "--height", "900", "--quality", "high",
                "-o", out / "render.png", pcb]
    cmd = ["pcb", "export", stage]
    if stage == "step":
        cmd += ["--model-report", out / "models.json"]
    if stage in ("pdf", "gerbers", "svg"):
        cmd += ["--layers", ",".join(layers)]
    if stage == "pdf":
        cmd += ["--mode-multipage"]
    if stage == "svg":
        cmd += ["--mode-multi"]
    output = out / ("board." + stage) if stage in ("step", "pdf") else str(out) + "/"
    return cmd + ["-o", output, pcb]


def validate(stage, out, layers):
    files = sorted(p for p in out.rglob("*") if p.is_file())
    if not files or any(p.stat().st_size == 0 for p in files):
        raise ValueError("missing or empty output")
    details = {}
    if stage in ("walkaround", "shove"):
        events = [v.split() for v in files[0].read_text().splitlines() if v[:1].isdigit()]
        details = dict(moves=len(events), successful=sum(int(row[1]) for row in events),
                       at_cursor=sum(int(row[4]) for row in events if len(row) > 4),
                       targets=sum(int(row[4]) for row in events if row[0] == "16" and len(row) > 4))
    if stage == "fill":
        total, copper, vertices = files[0].read_text().splitlines()[-1].split()[1:]
        details = dict(zones=int(total), copper=int(copper), vertices=int(vertices))
    if stage in ("drc_cli", "erc"):
        doc = json.loads(files[0].read_bytes())
        if stage == "drc_cli":
            details = {k: len(doc[k]) for k in ["violations", "unconnected_items", "schematic_parity"]}
        else:
            details = {"sheets": len(doc["sheets"]),
                       "violations": sum(len(s["violations"]) for s in doc["sheets"])}
    if stage == "gerbers" and len([p for p in files if p.suffix != ".gbrjob"]) < len(layers):
        raise ValueError("incomplete Gerber set")
    if stage == "svg" and len(list(out.glob("*.svg"))) != len(layers):
        raise ValueError("incomplete SVG set")
    if stage == "drill" and not list(out.glob("*.drl")):
        raise ValueError("missing Excellon data")
    if stage == "pdf":
        info = subprocess.check_output(["pdfinfo", files[0]], text=True)
        if int(re.search(r"^Pages:\s+(\d+)", info, re.M)[1]) != len(layers):
            raise ValueError("incomplete PDF")
    if stage == "step":
        details = json.loads((out / "models.json").read_bytes())["summary"]
        with (out / "board.step").open("rb") as stream:
            if not stream.read(128).startswith(b"ISO-10303-21;"):
                raise ValueError("STEP header")
            stream.seek(-256, 2)
            if b"END-ISO-10303-21;" not in stream.read():
                raise ValueError("STEP trailer")
    if stage == "opengl":
        from PIL import Image
        img = Image.frombytes("RGBA", (1600, 900), files[0].read_bytes())
        if img.getpixel((0, 450)) == img.getpixel((800, 450)) and img.getpixel((0, 450)) == img.getpixel((600, 450)):
            raise ValueError("no board in GL frame")
    if stage == "render":
        from PIL import Image
        with Image.open(files[0]) as img:
            details = dict(width=img.width, height=img.height)
            if img.size != (1568, 872) or not img.getbbox():
                raise ValueError("invalid render")
            img.load()
    return {str(p.relative_to(out)): {"sha256": digest(p), "bytes": p.stat().st_size} for p in files}, details


def make_env(root, build, home):
    env = {k: v for k, v in os.environ.items()
           if k in {"PATH", "LD_LIBRARY_PATH", "DISPLAY", "XAUTHORITY", "ANT3DMDL"}}
    env.update(HOME=str(home), TMPDIR=str(home / "tmp"), XDG_CONFIG_HOME=str(home / "config"),
               XDG_CACHE_HOME=str(home / "cache"), XDG_DATA_HOME=str(home / "data"),
               KICAD_CONFIG_HOME=str(home / "config/kicad"), KICAD_RUN_FROM_BUILD_DIR="1",
               KICAD_KIFACE_HOME=str(build / "kicad"), KICAD_INHIBIT_SETTINGS_WRITES="1",
               KICAD_STOCK_DATA_HOME="/usr/share/kicad", LC_ALL="C.UTF-8", TZ="UTC",
               GDK_BACKEND="x11", KICAD10_SYMBOL_DIR=str(root / "stock/symbols"),
               KICAD10_FOOTPRINT_DIR=str(root / "stock/footprints"),
               KICAD10_3DMODEL_DIR="/usr/share/kicad/3dmodels",
               KICAD10_TEMPLATE_DIR=str(root / "stock/template"))
    return env


def facts(root, project, env):
    if project == "libraries":
        return None, [], {}
    pcb, = (root / "inputs" / project).glob("*.kicad_pcb")
    data = pcb.read_bytes()
    copper = re.findall(rb'^\s*\(\d+ "((?:F|In\d+|B)\.Cu)" ', data[:16384], re.M)
    layers = [layer.decode() for layer in copper]
    if len(layers) < 2:
        raise ValueError("missing copper stack")
    layers += ["F.Mask", "B.Mask", "F.Paste", "B.Paste", "F.Silkscreen", "B.Silkscreen", "Edge.Cuts"]
    models = {}
    definitions = dict(env, KIPRJMOD=str(pcb.parent))
    for model in re.findall(rb'^\s*\(model "([^"]+)"', data, re.M):
        name = model.decode()
        if name in models:
            models[name]["instances"] += 1
            continue
        expanded = re.sub(r"\$\{([^}]+)\}", lambda m: definitions.get(m[1], m[0]), name)
        path = pcb.parent / expanded
        models[name] = dict(instances=1, sha256=digest(path) if path.is_file() else None)
    return pcb, layers, models


def trial(root, build, dest, env, project, stage, pcb, layers, trial_id, files):
    directory = dest / project / stage / trial_id
    record = directory / "result.json"
    if record.exists():
        if not json.loads(record.read_text())["timing_complete"]:
            raise RuntimeError(f"previous failure: {directory}")
        return
    directory.mkdir(parents=True)
    out = directory / "output"
    out.mkdir()
    qa = stage not in CLI
    profile = trial_id.startswith("profile")
    env = env.copy()
    if qa:
        sch = stage.startswith(("sym_", "sch_"))
        program = build / "perf" / ("qa_eeschema" if sch else "qa_pcbnew")
        cmd = [program, "--run_test=PerfStage", "--color_output=no"]
        if stage == "opengl":
            if not os.environ.get("KPERF_VIRTUAL_DISPLAY"):
                raise RuntimeError("OpenGL requires Xvfb")
            env["KPERF_VIRTUAL_DISPLAY"] = "1"
            cmd = [build / "perf/qa_gl"]
        if stage == "drc_engine":
            env["KPERF_NETLIST"] = str(dest / (project + ".net"))
        env.update(KPERF_STAGE=stage, KPERF_OUTPUT=str(out / ("frame.rgba" if stage == "opengl" else "data.txt")),
                   KPERF_INPUT=str(pcb.with_suffix(".kicad_sch") if sch and pcb else pcb))
    else:
        cmd = [build / "kicad/kicad-cli"] + cli_args(stage, pcb, layers, out)
    if profile:
        env.update(LD_PRELOAD=str(build / "perf/sample.so"), KPERF_PCS=str(directory / "pcs"))
    cmd = list(map(str, cmd))
    cached = fixture_cache(files, trial_id.startswith("cold"))
    desc = dict(project=project, stage=stage, trial=trial_id, cache=cached, cmd=cmd,
                load=os.getloadavg(), started=datetime.now(timezone.utc).isoformat(),
                pressure=Path("/proc/pressure/io").read_text(), timing_complete=False,
                checks_passed=False)
    print(project, stage, trial_id, "start", desc["started"], flush=True)
    try:
        proc = run_child(cmd, env, directory, profile)
        desc["process"] = proc
        stdout = (directory / "stdout").read_bytes()
        if stage in ("walkaround", "shove"):
            end = re.search(rb"^KPERF_ROUTE_END (\d+) (\d+)$", stdout, re.M)
            if not end:
                raise RuntimeError("incomplete router trace")
            desc["moves"], desc["assertions"] = map(int, end.groups())
        if proc["returncode"] and not (proc["returncode"] == 201 and desc.get("assertions")):
            raise RuntimeError(f"exit {proc['returncode']}")
        if qa:
            events = re.findall(rb"^KPERF (\d+) (\d+)$", (directory / "stdout").read_bytes(), re.M)
            expected = 128 if stage.endswith("_table") and profile else 1
            if not events or (stage not in ("walkaround", "shove") and len(events) != expected):
                raise RuntimeError("missing or inconsistent stage samples")
            if "moves" in desc and desc["moves"] != len(events):
                raise RuntimeError("lost router events")
            desc["events_ns"] = [[int(w), int(c)] for w, c in events]
            desc["wall_ns"], desc["cpu_ns"] = map(sum, zip(*desc["events_ns"]))
        else:
            desc.update(wall_ns=proc["wall_ns"], cpu_ns=proc["user_ns"] + proc["sys_ns"])
        desc["artifacts"], desc["counts"] = validate(stage, out, layers)
        if profile:
            desc["samples"] = (directory / "pcs").stat().st_size // 8
        desc["timing_complete"] = True
        desc["checks_passed"] = proc["returncode"] == 0
    except Exception as exc:
        desc["error"] = str(exc)
        raise
    finally:
        record.write_text(json.dumps(desc, indent=2))
        label = "ok" if desc["checks_passed"] else "FAILED CHECKS"
        print(project, stage, trial_id, desc.get("error", label), desc.get("wall_ns", 0)/1e6,
              "ms", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("build", type=Path)
    parser.add_argument("name")
    parser.add_argument("--projects", nargs="+", default=["hubble", "miner", "jetson", "libraries"])
    parser.add_argument("--stages", nargs="+", choices=ENGINE + LIB + CLI)
    parser.add_argument("--smoke", action="store_true")
    parser.add_argument("--keep-going", action="store_true")
    parser.add_argument("--profile-only", action="store_true")
    args = parser.parse_args()
    root, build = args.root.resolve(), args.build.resolve()
    lock = (root / "runner.lock").open("a")
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    for group in ["inputs", "stock"]:
        subprocess.run(["sha256sum", "--quiet", "-c", root / (group + ".sha256")], cwd=root / group, check=True)
    dest = root / args.name
    dest.mkdir(exist_ok=True)
    home = dest / "home"
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    config = home / "config/kicad/10.99"
    config.mkdir(parents=True, exist_ok=True)
    for table in ["sym-lib-table", "fp-lib-table"]:
        if not (config / table).exists():
            shutil.copyfile(root / "stock/template" / table, config / table)
    env = make_env(root, build, home)
    manifest = dest / "manifest.json"
    binaries = [build / p for p in ["kicad/kicad-cli", "pcbnew/_pcbnew.kiface",
                "eeschema/_eeschema.kiface", "perf/qa_pcbnew", "perf/qa_eeschema", "perf/qa_gl", "perf/sample.so"]]
    metadata = dict(git=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=SOURCE, text=True).strip(),
                    binaries={p.name: digest(p) for p in binaries},
                    harness={p.name: digest(p) for p in HERE.iterdir() if p.is_file()},
                    inputs=digest(root / "inputs.sha256"), stock=digest(root / "stock.sha256"),
                    cpu=sorted(os.sched_getaffinity(0)), kernel=os.uname().release)
    if manifest.exists() and json.loads(manifest.read_text()) != metadata:
        raise RuntimeError("manifest changed; use a new run directory")
    manifest.write_text(json.dumps(metadata, indent=2))
    failed = []
    for project in args.projects:
        pcb, layers, models = facts(root, project, env)
        (dest / (project + ".models.json")).write_text(json.dumps(models, indent=2))
        stages = LIB if project == "libraries" else ENGINE + CLI
        if pcb and (not args.stages or "drc_engine" in args.stages):
            net = dest / (project + ".net")
            if not net.exists():
                cmd = [build / "kicad/kicad-cli", "sch", "export", "netlist", "-o", net, pcb.with_suffix(".kicad_sch")]
                subprocess.run(cmd, cwd=dest, env=env, check=True)
        for stage in stages:
            if args.stages and stage not in args.stages:
                continue
            if pcb:
                files = sorted(p for p in pcb.parent.rglob("*") if p.is_file() and p.suffix != ".lck")
                if project == "miner":
                    files += sorted((root / "inputs/mech").glob("*.step"))
            else:
                files = [config / ("sym-lib-table" if stage.startswith("sym") else "fp-lib-table")]
                if stage.endswith("_search"):
                    libs = root / "stock" / ("symbols" if stage.startswith("sym") else "footprints")
                    files += sorted(p for p in libs.rglob("*") if p.is_file())
            runs = ["smoke"] if args.smoke else [
                "cold1", "warm1", "warm2", "cold2", "cold3", "warm3", "profile1"]
            if args.profile_only:
                runs = ["profile1"]
            for trial_id in runs:
                try:
                    trial(root, build, dest, env, project, stage, pcb, layers, trial_id, files)
                except Exception as exc:
                    print(f"FAILED {project} {stage} {trial_id}: {exc}", flush=True)
                    if not args.keep_going:
                        raise
                    failed.append([project, stage, trial_id])
                    break
    subprocess.run(["sha256sum", "--quiet", "-c", root / "inputs.sha256"], cwd=root / "inputs", check=True)
    for record in dest.glob("*/*/*/result.json"):
        if not json.loads(record.read_text())["checks_passed"]:
            failed.append(str(record.relative_to(dest)))
    if failed:
        raise SystemExit(str(failed))


if __name__ == "__main__":
    main()
