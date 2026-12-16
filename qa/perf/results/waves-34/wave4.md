# Wave 4 results

**50 of 55 warm medians and 46 of 55 cold medians improved over Phase 1. None reached 10×.** Thirteen warm workloads reached 2×, including three over 5×. Counting each workload once, the sum of warm medians fell from 149.481 to 64.579 seconds (2.315×, 56.80%). The corresponding cold sum fell from 152.941 to 66.777 seconds (2.290×, 56.34%). These sums give one possible workload mix. They do not predict an editor session.

The [full scorecard](comparison.md) covers 55 workloads in both cache modes. The [exact timings](wave4.csv) include CPU, p95 and move latency. The [330 measurements](wave4-measurements.csv) include residency, load and I/O pressure. [Ranked profiles](profile.md) show exclusive CPU sites on the measured build. The [diagnostics](diagnostics.md) link inclusive stacks, provider timings, CLI phase breakdowns and implementation details. [Wave 3](wave3.md) reports the separate library run.

## Warm medians

All times are milliseconds from three fresh processes. The speedup column compares Wave 4 with Phase 1. The [previous scorecard](../waves-b/comparison.md) supplies the intermediate values.

| Operation | Phase 1 | Wave 2B | Wave 4 | Speedup | Reduction |
|---|---:|---:|---:|---:|---:|
| Jetson shove | 20971.586 | 8553.730 | 8639.095 | 2.428× | 58.81% |
| Jetson render | 9731.738 | 4237.871 | 4001.044 | 2.432× | 58.89% |
| Jetson walkaround | 8217.930 | 2107.649 | 2238.637 | 3.671× | 72.76% |
| Jetson drc_cli | 5550.110 | 5578.045 | 4806.915 | 1.155× | 13.39% |
| Jetson pdf | 3770.500 | 3945.345 | 2529.884 | 1.490× | 32.90% |
| Libraries fp_search | 3612.629 | 3589.529 | 629.122 | 5.742× | 82.59% |
| Jetson drc_engine | 3370.199 | 2097.753 | 1767.697 | 1.907× | 47.55% |
| Hubble drc_cli | 2950.347 | 2755.894 | 711.443 | 4.147× | 75.89% |
| Miner drc_cli | 2548.133 | 2413.596 | 931.793 | 2.735× | 63.43% |
| Hubble step | 2478.610 | 2333.748 | 2427.493 | 1.021× | 2.06% |
| Jetson svg | 2196.602 | 2112.722 | 1868.793 | 1.175× | 14.92% |
| Jetson gerbers | 2166.760 | 2273.599 | 2012.693 | 1.077× | 7.11% |
| Jetson step | 1975.130 | 1725.484 | 1679.947 | 1.176× | 14.94% |
| Miner step | 1868.397 | 1905.602 | 2082.426 | 0.897× | -11.46% |
| Jetson erc | 1803.332 | 1717.776 | 1090.210 | 1.654× | 39.54% |
| Jetson opengl | 1586.915 | 1533.864 | 1565.899 | 1.013× | 1.32% |
| Hubble erc | 1550.514 | 1565.611 | 1334.463 | 1.162× | 13.93% |
| Miner erc | 1466.200 | 1474.092 | 788.027 | 1.861× | 46.25% |
| Jetson drill | 1441.939 | 1452.785 | 1267.528 | 1.138× | 12.10% |
| Jetson pcb_load | 962.459 | 955.204 | 836.522 | 1.151× | 13.08% |
| Libraries sym_search | 887.533 | 875.466 | 352.744 | 2.516× | 60.26% |
| Miner pdf | 707.297 | 603.021 | 362.644 | 1.950× | 48.73% |
| Jetson sch_load | 574.567 | 803.754 | 509.355 | 1.128× | 11.35% |
| Jetson fill | 371.883 | 395.022 | 364.362 | 1.021× | 2.02% |
| Hubble pdf | 329.601 | 300.979 | 245.625 | 1.342× | 25.48% |
| Jetson connectivity | 157.905 | 150.882 | 119.055 | 1.326× | 24.60% |
| Jetson ratsnest | 16.641 | 18.085 | 14.636 | 1.137× | 12.05% |

Jetson render dropped 236.826 ms (5.59%) from Wave 2B. Its [instrumented captures](render-phases.csv) showed board loading falling from 1144.572 to 1023.979 ms. The same captures showed scene construction increasing from 1116.744 to 1143.217 ms and tracing from 1285.717 to 1368.819 ms. Single captures include different host conditions. They cannot attribute the full process difference to a particular change.

The corrected library searches still parse every library. Both were slower in this matrix than in the focused Wave 3 run (499.525 and 316.401 ms for footprints and symbols respectively). Use the complete matrix to assess the final build. Only native parsers opt in to the bulk loading policy. The code retains seeded UUID reproducibility.

## Verification

The build ran locally with the Wave 4 changes on top of `2aa6d166654` before commit. The Phase 1 source was `8f5e96421bb`. The original harness checked the input snapshots, stock library files, model inventories, host kernel and CPU affinity. All 330 timed runs passed with zero assertions, zero resident input pages for cold trials and full residency for warm trials. Each cell has only three observations. Its nearest-rank p95 is the maximum. The shared host's 10-second I/O pressure average at launch had median 1.27% and maximum 29.87%.

The strict within-build audit passed 55/55. Across builds the [fingerprints](equivalence.csv) show 25 byte-exact matches, 12 normalized matches, nine plot matches under the version-string control, three seeded scalar matches and six routing outcome checks. All 12 plots passed the independent version-string control. The latter uses the baseline build string to isolate title-block glyphs and headers. Production builds retain their own version identifiers.

- All 108 core trials matched the original artifact inventories and SHA-256 values, including editor-engine DRC, zone fill and connectivity. The separate [ear replay](ear-checks.csv) examined 833,573,777 rejected index entries, tested the live candidates and found no missed blockers across nine byte-identical outputs.
- The CLI DRC and ERC comparisons retain duplicate findings. Only date and ordering are normalized. Jetson, Hubble and Miner respectively retained 228, 266 and 211 DRC violations, 0, 499 and 0 unconnected items, 113, 0 and 0 parity entries, and 3037, 128 and 4 ERC violations.
- The STEP geometry, presentation graph and model reports passed the original comparator. Hubble includes 155 models and Miner includes 223. Jetson still has 1011 unresolved references to 67 unavailable model files and no included component models. Its render and STEP results cover the same partial scene as Phase 1.
- All 18 measured PNGs match Wave 2B. The linear RGBA and PNG hashes also match both the seeded scalar and optimized captures. Against the stochastic Phase 1 reference, the [image checks](images.csv) show minimum PNG PSNR 73.319 dB and SSIM 0.999998339. Linear minima are 75.169 dB and 0.999999063. The original random images differ at individual pixels.
- The [route records](routes.csv) show 15,168 successful moves and zero variable moves in 36 timed processes. The traces were byte-identical to Wave 2B. The [preview comparison](preview-changes.csv) retains the 61 positions outside the original Phase 1 trace sets. The [separate replay](router.csv) logged 13 expired deadlines and zero solid or cursor collisions. Two Jetson shove previews away from the cursor still reported movable-item contact at moves 123 and 124, as at baseline. The separate validation run also reproduced the empty Miner shove preview at move 160 from Wave 2B. These are interactive previews. The checks do not establish DRC cleanliness of a committed route. [Slow move times](slow-moves.csv), [stacks](slow-stacks.csv) and [source sites](router-sites.csv) provide the supporting profiles.
- All [13 stock QA groups](stock-qa.csv) passed in 253.90 seconds with zero skips on the corrected build. The first attempt exposed a library cancellation regression. Wave 4 fixes that issue without modifying the test. An additional 722 geometry cases, 16 PDF cases, the mutable PNS obstacle regression and five analysis cases passed. The QA log contains the same two fill-triangulation diagnostics as Phase 1 and Wave 2B, with identical layers, zone and edge coordinates.

## Independent repeats

The [separate repeat data](confirmation.csv) cover both cache modes whenever either primary median was slower than baseline, plus both library searches and all renders. Each repeat uses three new processes per cache mode and the original output and page-residency checks. The primary scorecard keeps every original measurement. The table lists all slower primary cells in milliseconds.

| Board and operation | Cache | Phase 1 | Primary | Repeat | Repeat change vs Phase 1 |
|---|---|---:|---:|---:|---:|
| Hubble fill | warm | 30.923 | 32.846 | 30.939 | +0.05% |
| Hubble fill | cold | 31.186 | 33.059 | 31.789 | +1.93% |
| Hubble opengl | cold | 172.034 | 402.197 | 374.093 | +117.45% |
| Hubble pcb_load | cold | 15.781 | 38.520 | 37.268 | +136.16% |
| Hubble sch_load | cold | 66.580 | 147.310 | 157.249 | +136.18% |
| Jetson opengl | cold | 1538.715 | 1568.250 | 1576.343 | +2.45% |
| Jetson ratsnest | cold | 15.513 | 19.209 | 15.856 | +2.21% |
| Libraries fp_table | warm | 0.568 | 0.603 | 0.536 | -5.66% |
| Libraries sym_table | warm | 0.691 | 0.754 | 0.682 | -1.36% |
| Miner pcb_load | cold | 93.359 | 96.794 | 38.175 | -59.11% |
| Miner ratsnest | warm | 1.412 | 1.419 | 1.350 | -4.43% |
| Miner ratsnest | cold | 1.307 | 1.350 | 1.364 | +4.39% |
| Miner step | warm | 1868.397 | 2082.426 | 2039.244 | +9.14% |
| Miner step | cold | 1895.165 | 2174.855 | 2024.956 | +6.85% |

The 96 additional timed trials passed the output and residency checks. Three of the six primary slowdowns above 10% stayed above 10% on repeat. All three involved cold Hubble inputs. Median process CPU in the primary cold PCB load was 12.145 ms versus 11.951 ms originally. Schematic load used 56.518 versus 58.153 ms. Software OpenGL used 209.832 versus 229.608 ms. The wall-time increases exceed changes in CPU work. They remain unexplained. Host I/O pressure alone cannot explain the pattern, particularly the OpenGL trials at 0.01–0.37% pressure. Miner STEP remained slower on repeat in both cache modes. Its main warm increase was 214.030 ms.

The independent warm searches took 662.536 ms for footprints and 352.501 ms for symbols. Jetson render measured 4337.117 ms on repeat, above the 4237.871 ms Wave 2B median. The main run's incremental render gain therefore did not reproduce in this pass. A simultaneous paired comparison is unavailable. The saved original executables link the current shared library, whose adapter class layout changed, so they cannot safely stand in for an independent original build.

## Reproduction

Start with the [frozen inputs and build instructions](../../README.md). Retain the original Phase 1 run, the Wave 2B run and their diagnostic captures. Use the [profiling commands](diagnostics.md) for the phase and triangulation probes. The [Wave 1B instructions](../waves-b/wave1b.md) describe the two traversal captures. Keep the same version and build options for the timed binaries, profiler and private controls. The comparison checks model inventories and binds plot controls to the measured PCB module. The new `--wave` option sets report filenames and links only.

```sh
dest=qa/perf/results/waves-34
analysis=qa/perf/analysis
python3 -B "$analysis/instrument.py" "$BUILD" router
xvfb-run -a python3 -B "$analysis/profile.py" "$ROOT" "$BUILD" validity-w4 --validate-pns --stages shove walkaround
xvfb-run -a python3 -B "$analysis/profile.py" "$ROOT" "$BUILD" inclusive-w4 --stages shove walkaround
python3 -B "$analysis/stacks.py" "$ROOT/inclusive-w4"
xvfb-run -a python3 -B "$analysis/profile.py" "$ROOT" "$BUILD/timers" timings-w4 --timers --stages shove walkaround
xvfb-run -a python3 -B "$analysis/plot_control.py" "$ROOT" "$BUILD" plot-control-4
rc=0
bash "$analysis/run.sh" "$ROOT" "$BUILD" w4 || rc=$?
OPENBLAS_NUM_THREADS=1 python3 -B "$analysis/images.py" "$ROOT" w4 --captures binary4 quad4
python3 -B "$analysis/router_evidence.py" "$ROOT" "$dest" --run w4 --validity validity-w4
python3 -B "$analysis/compare.py" "$ROOT" w4 "$dest" --plot-control plot-control-4 --wave 4
python3 -B "$analysis/preview_changes.py" "$ROOT" "$dest" w2bf w4
python3 -B "$analysis/geometry_evidence.py" "$ROOT" "$dest" --ears ears4final --captures quad binary4 quad4 --run w4
export KPERF_VIRTUAL_DISPLAY=1 LC_ALL=C.UTF-8 PYTHONDONTWRITEBYTECODE=1
xvfb-run -a -s '-screen 0 1920x1080x24 -nolisten tcp +extension GLX' \
    python3 -B "$analysis/confirm.py" "$ROOT" "$BUILD" w4 "$dest" --all-slow --also sym_search fp_search render
sed '1s/# Phase 1 baseline/# Wave 4 profiles and ranked timings/' "$ROOT/w4/phase1.md" > "$dest/profile.md"
exit "$rc"
```
