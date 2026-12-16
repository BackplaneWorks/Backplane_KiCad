#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build alternate timers in BUILD/timers. Production sources and binaries stay intact."""
import argparse
import concurrent.futures
import json
from pathlib import Path
import shlex
import subprocess

here = Path(__file__).resolve().parent
ap = argparse.ArgumentParser()
ap.add_argument("build", type=Path)
ap.add_argument("tracks", nargs="+", choices=("render", "router"))
ap.add_argument("--radiance", choices=("reference", "scalar", "current", "binary", "quad"))
ap.add_argument("--verify-pns", action="store_true")
ap.add_argument("--full-lines", action="store_true",
                help="use fresh rules for classified lines and shadow the old endpoint-only key")
args = ap.parse_args()
if args.full_lines and (args.verify_pns or args.radiance or args.tracks != ["router"]):
    ap.error("--full-lines requires the router track only")
if args.verify_pns and (args.tracks != ["router"] or args.radiance):
    ap.error("--verify-pns requires the router track only")
build = args.build.resolve()
out = build / ("full-lines" if args.full_lines else "verify-pns" if args.verify_pns else args.radiance or "timers")
for subdir in ("kicad", "perf"):
    (out / subdir).mkdir(parents=True, exist_ok=True)
for name in ("kicad-cli", "_eeschema.kiface", "_cvpcb.kiface", "_gerbview.kiface"):
    dest = out / "kicad" / name
    if not dest.exists():
        dest.symlink_to(build / "kicad" / name)

render = {
    "pcbnew_jobs_handler.cpp": [],
    "create_scene.cpp": [("RENDER_3D_RAYTRACE_BASE::Reload(", "SCENE")],
    "render_3d_raytrace_base.cpp": [
        ("RENDER_3D_RAYTRACE_BASE::" + fn + "(", name) for fn, name in
        [("renderPreview", "PREVIEW"), ("renderTracing", "TRACE"),
         ("postProcessShading", "SHADING"), ("postProcessBlurFinish", "BLUR")]],
}
router = {
    "pns_router.cpp": [("bool ROUTER::Move(", "MOVE")],
    "pns_line_placer.cpp": [("bool LINE_PLACER::routeHead(", "HEAD")],
    "pns_walkaround.cpp": [("const WALKAROUND::RESULT WALKAROUND::Route(", "WALK")],
    "pns_shove.cpp": [("SHOVE::SHOVE_STATUS SHOVE::Run(", "SHOVE")],
    "pns_optimizer.cpp": [("bool OPTIMIZER::Optimize( const LINE", "OPTIMIZE")],
    "time_limit.cpp": [],
}
if args.verify_pns or args.full_lines:
    import check_router
    router.update({"pns_node.cpp": [], "pns_kicad_iface.cpp": []})
if args.radiance == "binary":
    render["bvh_pbrt.cpp"] = []
if args.radiance in ("reference", "scalar"):
    render.update({"bvh_pbrt.cpp": [], "render_3d_raytrace_ram.cpp": [], "3d_fastmath.cpp": []})
    actual = "3d-viewer/3d_rendering/raytracing/accelerators/bvh_pbrt.h"
    (out / "bvh_pbrt.h").write_bytes(subprocess.check_output(["git", "show", f"8f5e96421bb:{actual}"]))
db = json.loads((build / "compile_commands.json").read_text())


def compile_one(spec):
    name, scopes = spec
    entry, = [e for e in db if e["file"].endswith("/" + name) and "pnsrouter_qa.dir" not in e["command"]
              and "/opengl/" not in e["file"]]
    src = Path(entry["file"])
    text = src.read_text()
    if args.radiance == "binary" and name == "bvh_pbrt.cpp":
        text = "#define KPERF_SCALAR_BVH\n" + text
    if args.radiance == "reference" or (args.radiance == "scalar" and name == "bvh_pbrt.cpp"):
        relative = src.relative_to(here.parents[2])
        text = subprocess.check_output(["git", "show", f"8f5e96421bb:{relative}"], text=True)
    if args.radiance and name == "render_3d_raytrace_base.cpp":
        # Read completed linear RGBA data before the postprocessing and encoding stages.
        pos = text.index("    if(", text.index("void RENDER_3D_RAYTRACE_BASE::postProcessShading("))
        text = text[:pos] + """
    FILE* file = fopen( "linear.f32", "wb" );
    if( !file )
        abort();
    for( unsigned y = 0; y < m_realBufferSize.y; ++y )
    {
        for( unsigned x = 0; x < m_realBufferSize.x; ++x )
        {
            auto color = m_postShaderSsao.GetColorAtNotProtected( SFVEC2I( x, y ) );
            if( fwrite( &color.x, sizeof( float ), 4, file ) != 4 )
                abort();
        }
    }
    if( fclose( file ) )
        abort();
""" + text[pos:]
    for fn, tag in scopes:
        i = text.index("\n{", text.index(fn)) + 2
        text = text[:i] + "\n    kperf::Timer timerScope( kperf::" + tag + " );" + text[i:]
    if name == "pcbnew_jobs_handler.cpp":
        begin = text.index("BOARD* brd = getBoard( aRenderJob->")
        end = text.index(";", begin) + 1
        text = text[:begin] + "kperf::Timer loadTimer( kperf::LOAD );\n    " + text[begin:end] + "\n    loadTimer.stop();" + text[end:]
        begin = text.index("image.SaveFile( outPath", begin)
        end = text.index(";", begin) + 1
        text = text[:begin] + "kperf::Timer png( kperf::PNG );\n        " + text[begin:end] + "\n        png.stop();" + text[end:]
    if name == "create_scene.cpp":
        for pattern, label in [("std::unique_ptr<ACCELERATOR_3D> accelerator =", "BVH"),
                               ("m_boardAdapter.CreateLayers(", "LAYERS")]:
            begin = text.index(pattern)
            end = text.index(";", begin) + 1
            text = (text[:begin] + f"kperf::Timer phase{label}( kperf::{label} );\n    " +
                    text[begin:end] + f"\n    phase{label}.stop();" + text[end:])
    if name == "time_limit.cpp":
        begin = text.index("return ( wxGetLocalTimeMillis")
        end = text.index(";", begin) + 1
        text = (text[:begin] + "bool hit = " + text[begin+7:end] +
                "\n    ++kperf::counters.calls[kperf::LIMIT]; kperf::counters.expired += hit; return hit;" + text[end:])
    if args.verify_pns:
        text = check_router.instrument(name, text)
    if args.full_lines:
        text = check_router.full_lines(name, text)
    temp = out / name
    temp.write_text(f'#include "{here}/phases.h"\n' + text)
    cmd = shlex.split(entry["command"])
    original = cmd[cmd.index("-o")+1]
    obj = str(out / (name + ".o"))
    cmd[cmd.index("-o")+1] = obj
    cmd[cmd.index(entry["file"])] = str(temp)
    subprocess.run(["ccache", *cmd, "-iquote", str(src.parent)], cwd=build, check=True)
    return original, obj


for track in args.tracks:
    cli = track == "render"
    target = "pcbnew_kiface" if cli else "qa_pcbnew"
    specs = render if cli else router
    with concurrent.futures.ThreadPoolExecutor(max_workers=5) as pool:
        objects = dict(pool.map(compile_one, specs.items()))
    commands = subprocess.check_output(["ninja", "-t", "commands", target], cwd=build, text=True)
    cmd = shlex.split(commands.splitlines()[-1].split(" && ")[1])
    binary = out / ("kicad/_pcbnew.kiface" if cli else "perf/qa_pcbnew")
    cmd[cmd.index("-o")+1] = str(binary)
    cmd = [x if not x.startswith("--dependency-file=") else "--dependency-file=" + str(binary) + ".d"
           for x in cmd if x not in objects and ("CMakeFiles/qa_pcbnew.dir/" not in x or
           x.endswith(("common_mocks.cpp.o", "test_module.cpp.o")) or x.startswith("--dependency-file="))]
    extra = [] if cli else [str(build / "perf/qa_pcbnew.o")]
    cmd[cmd.index("-o"):cmd.index("-o")] = [*objects.values(), *extra]
    subprocess.run(cmd, cwd=build, check=True)
