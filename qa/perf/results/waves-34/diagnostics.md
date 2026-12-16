# Interpreting the Wave 3 and 4 probes

The [protocol](../../README.md) defines the measurement boundaries. The main comparison uses three fresh processes per cache mode. None of the instrumented runs below enters the medians. Linux pressure and whole-process CPU include effects of the shared host. A sampled CPU percentage does not estimate the time a main thread spends waiting.

## Attribution

[Inclusive source locations](inclusive.csv) show the 15 most frequent KiCad source sites per profile. A stack contributes at most once to a given site. Parent and child percentages overlap. Samples without source lines count in the denominator. [Ear test callers](ear-tests.csv) assign each stack containing `VERTEX::isEar` to one consumer.

[Selected functions](functions.csv) retain the observed counts for the same frames before and after. They include library functions and frames that dropped out of the leading sites. Each row covers one signature. An absent frame has no recorded samples in that profile.

| Profile | Code and scope |
|---|---|
| i3base | Previous wave, native library search and CLI checks |
| i3uuid | UUID substitution alone |
| i4pre | Wave 3, before changes to loading, plotting and rule checks |
| i4a | Interim Wave 4 after lexer, rule checks and library parity changes |
| i4post | Wave 4 before restricting the concurrency policy to the two native adapters, sampled alongside QA |
| i4fine1–3 | Three additional profiles of short Hubble and Miner connectivity and ratsnest calls |

The normal stack interval is 4 ms of thread CPU. A zero sample count gives no attribution. The extra short-call probes requested 250 µs in a private build of the same sampler. Kernel timer granularity and small sample counts limit their precision. All profiles use the original workload definitions. The timed harness uses separate processes with no sampler. The full run also collects the original 1 ms exclusive PC profiles.

## Libraries and CLI checks

The [library study](wave3.md) measured the effect of UUID generation, ownership transfer and heap contention before changing any rule checks. The first stock QA pass then caught a scheduling error in that wave. The manager had applied the concurrency limit based on row type, which also affected a non-parsing adapter. The existing cancellation test loaded 6,000 of 6,000 entries before abort. The corrected policy requires explicit opt-in by the symbol or footprint file parser as well as a bulk queue of native rows on glibc. The unchanged test stopped after 30 entries in each of three focused runs.

A native CLI pad query now enumerates the validated library names and reads the named file when available. A failed read, an unknown name or a different plugin takes the original load path. The parity exporter still resolves the pins and compares the netlist. In the Hubble profile, `NETLIST_EXPORTER_BASE::footprintPads` fell from 61.9% to 3.5% of CPU samples. On Miner it fell from 38.4% to 1.4%. On Jetson it took about 0.1% in both profiles.

The CLI ERC job collects library IDs from all screens and symbol overrides, including inactive variants. Unqualified IDs retain full loading. The footprint link test requests the referenced libraries together before visiting the symbols. The DRC engine keeps the same per-code limits, admission lock and sorted deferred selection. Read-only worker queries use atomic loads. The silk checker reuses the exact item ordering collected for its progress count. The [per-provider timers](providers.csv) show which providers still dominate. The original CLI and editor engine probes differ in setup and refill policy.

These separate CLI timer passes show where elapsed time went. All entries are milliseconds. Other includes setup, rules, preparation and finish. Outside covers process time outside the instrumented handler. The [raw intervals](job-phases.csv) retain full resolution.

| CLI DRC | Board | Libraries | Parity | Fill | Engine | Other | Outside | Total |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Hubble before | 27.8 | 192.0 | 1862.9 | 6.7 | 74.7 | 17.4 | 271.6 | 2453.0 |
| Hubble after | 29.9 | 203.7 | 219.1 | 6.7 | 79.3 | 17.4 | 164.4 | 720.5 |
| Miner before | 92.5 | 183.0 | 1362.8 | 113.8 | 191.9 | 5.6 | 435.4 | 2385.0 |
| Miner after | 86.4 | 186.6 | 220.2 | 129.7 | 198.7 | 6.2 | 174.0 | 1001.8 |
| Jetson before | 1127.6 | 0.2 | 1230.9 | 589.2 | 1940.5 | 81.2 | 815.1 | 5784.8 |
| Jetson after | 1129.8 | 0.2 | 1429.5 | 538.1 | 1799.1 | 14.8 | 367.9 | 5279.3 |

The single Jetson diagnostic showed slower parity. It does little of the repeated library work that dominated the other two boards. Its engine-only profile showed a drop from 46.8% to 0.4% of inclusive CPU samples in `IsErrorLimitExceeded`. The engine-only disallow provider fell from 193.7 to 26.3 ms and copper clearance from 151.7 to 54.2 ms. Silk clearance still took 432.1 ms. The total engine CPU time fell from 14,571.8 to 5,476.6 ms in these probes. Unchanged serial work and synchronization still limit wall-time gains.

## Geometry and loading

The load path copies contiguous token spans, keeps escapes on the original parser path and checks the reader capacity at buffer boundaries. It grows the two UUID indexes together for large footprint child sets. Empty legacy metadata avoids key conversion. The substring and numeric conversion path in the UUID constructor only handled legacy short timestamps. Full UUIDs already used the Boost parser.

Board connectivity already submits filled layers to the thread pool. In Jetson drill, Gerber, SVG, PDF and STEP the main ear-test caller was that connectivity build. OpenGL also triangulates the actual 3D surfaces. The fill path spends substantial CPU in Clipper offsets and booleans. The optimized ear test preserves Morton order and groups 32 consecutive reflex entries. It can reject a spatially disjoint group when the product of the combined coordinate spans is below 2⁵². Coordinates are integers, so each orientation product is an exactly representable integer below 2⁵² in magnitude and its difference is within 2⁵³. Larger spans retain the original tests.

The [replay](ear-checks.csv) uses a separate QA executable that applies the original blocker predicate to every rejected candidate in the Morton range, aborts on a missed blocker and compares artifact hashes against Phase 1. Counts include setup and repeat work in different processes. Hubble has no indexed rejections in these probes.

## Exports and rendering

The PDF writer compresses completed pages concurrently with the same zlib settings. It allocates object identifiers in plot order and emits the compressed bytes, lengths, annotations and page objects in that order. The queue drains before starting a new page when six pages or 64 MiB of input are already pending. A single large page can exceed the byte threshold. The ten-page regression test checks every cross-reference against the object header. Layer selection retains front and back mask openings on copper shapes.

Per-layer geometry production remains serial. Plotters share board state, font resources and drawing-sheet state. STEP already reuses labels keyed by model path and scale. The profile put 70.2% of Hubble and 61.2% of Miner STEP CPU in `STEP_PCB_MODEL::readSTEP`. The importer sets process-global OCCT precision options and writes to an assembly document. This wave leaves that translation serial and preserves the model report and assembly order.

[Job timers](job-phases.csv) cover handlers and report the difference between process time and the sum of handler intervals separately. The final handler interval includes the operation after its last checkpoint. The pre-change Jetson PDF diagnostic stalled for over a minute with high host I/O pressure, so it cannot establish the compression speedup. [Render timers and hashes](render-phases.csv) include the preceding optimized capture, the new scalar traversal and the new optimized traversal. Scene includes layers and BVH. Trace sums the passes. The diagnostic captures also write the linear image outside the production path.

## Reproduction

Use the stack build instructions in [Wave 1](../wave1.md) and the native build, input snapshots and Xvfb configuration in the protocol. The following commands operate on a private build and run directories. For a before-and-after comparison, resolve stacks against the binaries that produced them before rebuilding. The provider timer pass enables `KICAD_DRC_PROFILE=1` in the child environment for provider checkpoints. The benchmark environment filters this variable by default.

```sh
python3 -B qa/perf/analysis/job_phases.py "$BUILD"
xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD/phases" t4final \
    --timers --drc-profile --stages drc_cli drc_engine erc pdf gerbers svg drill step
python3 -B qa/perf/analysis/phase_table.py "$ROOT" t4pre t4final > "$DEST/job-phases.csv"
python3 -B qa/perf/analysis/core_evidence.py "$ROOT" "$DEST" \
    --profiles i3base i3uuid i4pre i4a i4post i4fine1 i4fine2 i4fine3 --timers t4pre t4final
python3 -B qa/perf/analysis/verify_ears.py "$BUILD"
xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD/verify-ears" ears4final \
    --timers --stages connectivity fill drc_engine
python3 -B qa/perf/analysis/geometry_evidence.py "$ROOT" "$DEST" \
    --ears ears4final --captures quad binary4 quad4 --run w4
```
