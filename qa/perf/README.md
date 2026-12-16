# KiCad performance QA

The [Phase 1 table](results/phase1.md) ranks 55 workloads on the unmodified
bp.17.3 implementation at `8f5e96421bb`. The binaries were built before the
QA-only commit. The suite never saves boards or schematics. Keep inputs,
logs, generated outputs and profiles private. They may contain project data.

## Reproduce on Linux x86-64

Use a dedicated worktree, an out-of-source build and a private directory
for the experiment. The test host ran Linux 7.0.0-48-generic on an AMD Ryzen
9 9950X3D with 32 logical CPUs available. It used Clang 21.1.8, Ninja 1.13.2,
ccache 4.12.3, CMake 4.2.3, mold, Python 3.14, Pillow, Xvfb, Mesa llvmpipe,
Poppler pdfinfo, readelf, llvm-symbolizer-21 and the KiCad QA dependencies.
Install the stock KiCad libraries under /usr/share/kicad. Install the
Python dependencies in qa/tests/requirements.txt for CLI tests.

Set BUILD, ROOT, HUBBLE_PCB and MINER_PCB to absolute paths. Run from the
worktree root. Use a fresh ROOT when capturing new inputs. Use a different
run name to compare builds against the same snapshot.

```sh
umask 077
mkdir -p "$ROOT" "$BUILD/tmp"
export TMPDIR="$BUILD/tmp"
bash qa/perf/local_build.sh "$BUILD"
bash qa/perf/snapshot.sh "$ROOT" \
    jetson=demos/jetson-agx-thor-baseboard/jetson-agx-thor-baseboard.kicad_pcb \
    hubble="$HUBBLE_PCB" miner="$MINER_PCB"
python3 -B qa/perf/analysis/test_analysis.py
bash qa/perf/analysis/run.sh "$ROOT" "$BUILD" baseline
```

The build uses Release -O3 -DNDEBUG with line tables. One CMake include
excludes pns_pad_entry.cpp from the router precompiled header because
CANDIDATE in eda_item_flags.h shadows a local struct in the base commit.
There is no implementation patch. build_probes.py reuses the QA compilation
database, mocks and linked objects and adds a Boost test in separate binaries.
The original unit test targets stay intact. Run the stock tests with a private
HOME, XDG directories and no host display. Use the same build and dependencies.

```sh
mkdir -p "$ROOT/qa-home"
env -u DISPLAY -u WAYLAND_DISPLAY -u KICAD_CONFIG_HOME -u KICAD_KIFACE_HOME \
    -u KICAD_STOCK_DATA_HOME HOME="$ROOT/qa-home" XDG_CONFIG_HOME="$ROOT/qa-home/config" \
    XDG_CACHE_HOME="$ROOT/qa-home/cache" XDG_DATA_HOME="$ROOT/qa-home/data" \
    PYTEST_ADDOPTS="-p no:cacheprovider" PYTHONDONTWRITEBYTECODE=1 xvfb-run -a \
    ctest --test-dir "$BUILD" -j2 --output-on-failure --no-tests=error \
    -R '^qa_(common|pcbnew(_.*)?|eeschema|cli)$' --output-junit "$ROOT/qa.xml"
```

run.sh exits nonzero for incomplete trials, assertion failures or variable
normalized outputs. The baseline demonstrates the latter two. Do not discard
failed rows. The commands below can be rerun offline after collection. Resolve
profiles while the exact binaries and libraries are still available.

```sh
python3 -B qa/perf/report.py "$ROOT/baseline"
python3 -B qa/perf/analysis/audit.py "$ROOT/baseline"
python3 -B qa/perf/analysis/stability.py "$ROOT/baseline"
python3 -B qa/perf/analysis/trials.py "$ROOT/baseline"
python3 -B qa/perf/analysis/summary.py "$ROOT/baseline"
```

## Measurement boundaries

- Every workload runs serially in six fresh processes, cold, warm, warm,
  cold, cold, warm. Cold requests eviction of private input pages using
  POSIX_FADV_DONTNEED. Warm reads those files. The summary requires mincore
  to show 0% or 100% residency respectively before launch. No global cache
  flush occurs. Shared binaries, system model libraries and filesystem
  metadata may remain warm. An engine operation that requires a loaded board
  sees that board in memory in both modes. No warm process is reused.
- Each CLI trial measures the whole process using monotonic wall time and
  wait4 user plus system CPU. QA stages use steady_clock and process CPU
  time around just the named operation. CPU includes all worker threads.
  Setup, output checks and sampling do not enter stage timings. The host is
  shared. Load averages and IO pressure are recorded per trial. The p95 is
  the maximum of three samples. Use more repetitions before inferring a
  small speed change. A 10x wall speedup requires a new median at most 0.1
  times the old one for the same operation, input and cache state.
- pcb_load times PCB_IO_MGR::Load. sch_load times hierarchical schematic
  loading. connectivity measures BuildConnectivity. ratsnest marks all
  footprint, track and zone nets dirty before timing RecalculateRatsnest.
  fill times ZONE_FILLER over every board zone. Hubble contains only rule
  areas and is a control for this workload.
- drc_engine calls the editor's DRC_ENGINE::RunTests with both checks enabled
  on the stored fills. It loads the project rules, footprint tables and
  schematic netlist before timing. The CLI includes startup, refilling,
  schematic parity, all track errors and all severities. ERC runs at all
  severities. Configured project exclusions and ignored checks remain in
  place. The engine timing excludes any interactive UI.
- Gerber, SVG and multipage PDF use every copper layer plus front and back
  mask, paste and silkscreen, and Edge.Cuts. Drill runs separately. STEP
  keeps a model resolution report. CLI raytracing requests 1600 by 900 at
  high quality. This revision emits a 1568 by 872 PNG after block alignment.
  The separate native OpenGL probe measures reload, redraw, worker join,
  top view redraw and glFinish on a 1600 by 900 virtual display. Software
  GL does not predict discrete GPU latency.
- The library table probes load global tables and enumerate rows. The
  searches additionally load every library through its native async adapter,
  wait for it, enumerate the names and match the lowercase substring usb.
  Load errors fail the probe. These are cold-process searches with full
  indexing, independent of the time for a subsequent UI keystroke.
- PNS exercises the actual Move call with walkaround or shove. Its pad
  selection follows interact_bench, with 16 cursor positions per selected
  pair. The workload is the sum of per-move measurements. Start, stop and
  trace serialization are outside the timers. Native time limits are
  retained. Each trace contains job and pad identities, success, endpoints,
  widths, vertices and cumulative assertion counts. A specific wxCHECK in
  Slice is reported with its normal return, then fails the Boost test after
  the trace. Other assertions retain the stock QA handler.

## Sampling and evidence

Linux perf_event_paranoid was 4 and perf events were denied. No kernel
settings were changed. sample.c records exclusive instruction pointers with
per-thread 1 ms CPU timers on the main and pthread-created threads in
separate warm runs. The sampler is never loaded for a timed repetition.
CLI sampling spans the process after preload initialization. QA sampling
is gated to the measured region. Table profiles repeat 128 times. Short
operations get additional independent profiles until at least 100 total
samples. All PCs count in the denominator, even when a file or source line
cannot be resolved. Sampling can miss short-lived workers and provides
no direct wall-time attribution for waiting or disk IO.

The private run contains manifest.json, commands and individual timings in
result.json, raw outputs, process logs, memory maps, raw PCs, hotspots.json,
timings.csv, audit.csv and stability.json. Input trees and stock symbol and
footprint libraries have checksums. External libraries and models may be
referenced by absolute paths. Preserve and compare the model inventories
and external dependencies when reproducing.

The audit verifies the trial's artifact inventory and SHA-256 values before
normalization. DRC and ERC comparisons preserve every violation including
duplicates and sort the violation lists after dropping the report timestamp.
Plot checks remove creation dates only. STEP drops the FILE_NAME timestamp
and model-report destination. It retains the geometry prefix byte for byte
and compares the presentation suffix by relabeling its directed acyclic
graph, preserving parameter order, geometry references and shared nodes.
This is specific to these OCCT exports. The audit rejects unsupported
layouts. All other artifacts use exact hashes. The stability report compares
decoded raytrace pixels across every pair and counts changing PNS moves
separately from cumulative assertions. No tolerance grants a pass.

Load probes record counts and hierarchical sheet summaries. Connectivity
records counts, unconnected endpoint identities and positions, and pad and
track net assignments. Filled zone snapshots include layers, areas, outline
and hole vertices. These snapshots check the recorded invariants. They do
not constitute a mathematical proof of equivalence of all internal state.

## Baseline observations

The [individual measurements](results/measurements.csv) contain wall and CPU
nanoseconds, residency, load, IO pressure and test return codes. There are
330 measured runs. The 13 stock CTest groups passed in 251.06 seconds,
including qa_common, qa_eeschema, qa_cli and ten qa_pcbnew partitions.
The added routing checks failed on six Hubble walkaround runs and three
Miner shove runs. The release called SHAPE_LINE_CHAIN::Slice with a negative
end index at shape_line_chain.cpp:1474. A Hubble backtrace reaches
pns_line_placer.cpp:1104 in optimizeTailHeadTransition. Failed runs remain
in the distribution.

| Fixture | Footprints | Tracks | Filled vertices | DRC violations | Unconnected reports | Parity | ERC violations | STEP models included | Unresolved model paths |
|---|---|---|---|---|---|---|---|---|---|
| Jetson | 1125 | 25386 | 468250 | 228 | 0 | 113 | 3037 | 0 | 1011 |
| Miner | 249 | 1916 | 139718 | 211 | 0 | 0 | 4 | 223 | 0 |
| Hubble | 176 | 318 | 0 | 266 | 499 | 0 | 128 | 155 | 0 |

The Jetson demo references 67 unavailable ANT3DMDL model files. Its STEP and
3D measurements cover a partial scene. No substitutes were used. Library
search indexed 223 symbol libraries with 22911 names and 76 matches, and
155 footprint libraries with 15468 names and 79 matches.

Of 55 workloads, 25 produced byte-identical recorded artifacts and another
21 matched with the described normalization. All six PNS inputs replayed
the same jobs but had variable outcomes. The number of moves with different
geometry or outcome across six trials was 4 and 7 on Jetson, 10 and 3 on
Miner, and 2 and 10 on Hubble, in shove and walkaround order. All three
raytraces varied at the pixel level. Across the 15 pairs per board, between
26466 and 27151 pixels differed on Jetson, 15676 to 16345 on Miner and
22218 to 23076 on Hubble, out of 1367296 pixels each. None of the nine
variable workloads is treated as an equivalence pass.

## Where to investigate

- Jetson shove has a 0.614 ms warm median move but a 349.922 ms p95.
  The slowest tenth of moves account for 61.6% of aggregate warm time.
  The release shares a move deadline across retries in pns_line_placer.cpp.
  Work on the long tail must preserve the settings and route outcomes.
  Code involving TEMP_CLEARANCE_CACHE_KEY accounts for 19.56% of the
  Jetson shove CPU samples. SHAPE_LINE_CHAIN::SelfIntersecting accounts
  for 28.78% on Miner walkaround. Its nested segment loops require the
  same first intersection, adjacency handling and integer tolerances.
- The two sampled PCs immediately following RDSEED in the host's libstdc++
  accounted for 15384 of 21692 symbol-search samples and 15479 of 31657
  footprint-search samples. Independent debugger stacks on both loaders
  show std::random_device called while seeding the thread-local UUID
  generator in common/kiid.cpp. This is an opportunity to measure startup
  contention while retaining UUID semantics and entropy.
- For Jetson raytracing inspect the BVH and random sampling paths. For
  connectivity inspect VERTEX::isEar in vertex_set.cpp. Sample shares are
  exclusive CPU shares. They cannot establish a 10x wall-time improvement.
