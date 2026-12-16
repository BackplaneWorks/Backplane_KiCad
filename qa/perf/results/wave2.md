# Raytrace and PNS review

The control uses the approved Phase 1 numbers at `8f5e96421bb`. The combined run uses the raytrace changes at `a299f3dba03` plus the Wave 2 source changes in this commit. The manifest records the pre-commit HEAD and binary digests. All runs used the same input snapshot, KiCad stock libraries, host kernel and CPU affinity. Boards, profiles and raw output remain in the private run directory.

## Audit decision

All nine targeted warm medians improved, by 43.08% to 80.98%. None achieved the requested 90% reduction. The Jetson timer pass in Wave 1 took 1,118.67 ms just to load the board, above the entire 973 ms render budget. Scene construction took another 1,421.81 ms. The PNS deadline tail remains material, especially on Jetson shove.

| Board | Operation | Before ms | After ms | Speedup | Reduction | Move p95 ms before → after |
|---|---|---:|---:|---:|---:|---:|
| Jetson | Render | 9731.738 | 4947.624 | 1.967× | 49.16% | — |
| Hubble | Render | 6002.578 | 1141.637 | 5.258× | 80.98% | — |
| Miner | Render | 3494.510 | 1380.319 | 2.532× | 60.50% | — |
| Jetson | Shove | 20971.586 | 11062.910 | 1.896× | 47.25% | 349.922 → 166.521 |
| Hubble | Shove | 13484.679 | 4106.964 | 3.283× | 69.54% | 274.807 → 36.534 |
| Miner | Shove | 13420.888 | 6022.303 | 2.229× | 55.13% | 149.452 → 61.557 |
| Jetson | Walkaround | 8217.930 | 4678.052 | 1.757× | 43.08% | 73.355 → 49.573 |
| Hubble | Walkaround | 13802.335 | 4880.556 | 2.828× | 64.64% | 192.924 → 53.946 |
| Miner | Walkaround | 12388.573 | 5188.653 | 2.388× | 58.12% | 133.621 → 57.042 |

All 330 timed processes succeeded with verified page residency. The report had 110 cells and zero missing profiles. Strict `audit.py` returned **1**. The four variable workloads were Jetson shove (two variants), Jetson walkaround (two), Miner shove (two) and Hubble walkaround (three). The other 51 were stable after Phase 1 normalization. `stability.py` found eight variable moves across all policies, down from 36, and zero changed pixels across all 45 pairs of optimized renders. The comparison of baseline and optimized runs found 25 byte-exact workloads, 12 normalized matches, nine version-controlled plot matches, three matches to the seeded scalar renderer and six PNS outcome checks. The outcome checks do not override the strict audit failure.

All six PNS cases preserved or improved successful moves, cursor hits and completed targets in every trial compared to the best baseline counts. The optimized trials had zero start failures, zero assertions and no loss of a previously consistent cursor hit. There were 62 move positions with at least one trace outside the baseline set. Of those, 17 reached the cursor in at least one new trace, all on Miner. The only newly observed completed-target geometry was Miner move 80 in both modes. Widths were unchanged. The combination of different trace geometry and native timeouts prevents a claim of exact behavioral equivalence.

| Board | Policy | Successful per replay | At cursor before → after | Targets before → after | Variable moves before → after | Moves with new traces |
|---|---|---:|---:|---:|---:|---:|
| Jetson | Shove | 400 | 268 → 268 | 17 → 17 | 4 → 1 | 8 |
| Jetson | Walkaround | 400 | 246 → 246 | 15 → 15 | 7 → 3 | 4 |
| Hubble | Shove | 432 | 175 → 175 | 12 → 12 | 2 → 0 | 9 |
| Hubble | Walkaround | 432 | 175 → 175 | 12 → 12 | 10 → 3 | 9 |
| Miner | Shove | 432 | 250–257 → 259 | 17–18 → 18 | 10 → 1 | 18 |
| Miner | Walkaround | 432 | 246 → 247 | 19 → 19 | 3 → 0 | 14 |

## Render comparison

Median values below compare the deterministic PNG with each of the six original stochastic PNGs. All 18 new images matched the corresponding Wave 1 fixed-stream scalar PNG exactly. Linear RGBA before post-processing matched the seeded scalar traversal in the Wave 1 diagnostic build. Alpha and color samples differ from the original stochastic renderer. The same CLI arguments requested 1600 × 900 high-quality output, yielding 1568 × 872 files on both versions.

| Board | Mean absolute error | RMS error | PSNR dB | Luminance SSIM |
|---|---:|---:|---:|---:|
| Jetson | 0.002370494 | 0.052183996 | 73.7802 | 0.999998636 |
| Hubble | 0.002039183 | 0.054208892 | 73.4496 | 0.999998498 |
| Miner | 0.000698946 | 0.029331196 | 78.7849 | 0.999999081 |

## Slower timing cells

Of the 110 warm and cold medians, 24 increased and eight increased more than 10%. [Separate confirmations](confirmation.csv) repeat every workload with a median increase above 10%, plus Miner render due to its timing spread. These 42 trials leave the main table intact. Each passed the residency and output checks.

Jetson CLI DRC's warm wall median rose from 5,550.110 to 8,478.957 ms, while its process CPU median fell. Host I/O pressure (Linux PSI some avg10) ranged from 52.39 to 69.59 in the three warm trials, versus 0.49 to 2.40 at baseline. Its confirmation median was 5,312.345 ms warm and 5,806.363 ms cold. This correlation cannot establish causality. Jetson ratsnest confirmed at 15.315 ms warm and 15.194 ms cold. Miner STEP confirmed at 1,932.661 ms warm and 1,949.812 ms cold. Jetson cold ERC confirmed at 1,949.867 ms.

Hubble cold loads remained slower in the confirmation. A further [alternating cold-load experiment](load-pairs.csv) used six pairs per operation, reversing order for each pair. The saved Phase 1 executables matched their original SHA-256 hashes. Both executables used the current shared libraries. All 24 trials had zero resident input pages at start and reproduced the original artifacts. The original executable also slowed down. The remaining differences are unresolved, and six pairs cannot exclude a performance regression.

| Hubble cold load | Phase 1 ms | Combined ms | Confirmation ms | Alternating original ms | Alternating combined ms |
|---|---:|---:|---:|---:|---:|
| Board | 15.781 | 37.278 | 36.948 | 38.307 | 39.040 |
| Schematic | 66.580 | 170.562 | 162.535 | 154.308 | 166.187 |

## Reading the results

- [Warm and cold comparisons](comparison.md) and [full timings](wave2.csv) use three fresh processes per cell. All times are milliseconds. For three trials nearest-rank p95 is the maximum. Move p95 pools the individual events for that board, policy and cache mode. The [individual trials](wave2-measurements.csv) include page residency, exit status and assertion counts.
- [Output evidence](equivalence.csv) preserves both sets of hashes and the strict audit verdicts. [Route outcomes](routes.csv) list the six trial counts in cold1, cold2, cold3, warm1, warm2, warm3 order. Each new trace differs from every observed baseline trace for the same event, excluding the separately reported assertion counter. Cursor gains require a hit in every new run and a miss in every baseline run. A loss means a miss after a hit in every baseline run.
- [Image metrics](images.csv) compare each new deterministic image to all six original frames. PNG errors use the 0–255 scale and linear errors use 0–1. [Wave 1](wave1.md) covers the phase breakdown, sampler, seed choice, scalar controls and missing models.
- [Router diagnostics](router.csv) combine independent profile, timer and validation passes. The [slow-move timers](slow-moves.csv) and [slow-move stack samples](slow-stacks.csv) are separate replays with different overhead. A move can exceed 50 ms in only one of them. Times and samples for nested callers overlap. The stack CSV lists leading KiCad frames and their sample counts. Private folded stacks retain source lines.

## Diagnosis

Jetson shove spent 93.3% of the original timer pass in 91 moves over 50 ms. Only 26 of these reached a native deadline. Queries for collisions, including clearance evaluation, accounted for 72.9% of the separate slow-move CPU sample. Optimizer merges accounted for 43.5%. After the changes there were 63 slow moves, six with an expired deadline check. Collision queries still accounted for 61.8% and merges for 16.1%. Shove and walkaround can nest. Their inclusive percentages cannot be added.

| Board | Policy | Moves over 50 ms before → after | Of those, expired before → after | Collision query CPU % before → after | Clearance CPU % before → after |
|---|---|---:|---:|---:|---:|
| Jetson | Shove | 91 → 63 | 26 → 6 | 72.9 → 61.8 | 57.5 → 28.7 |
| Jetson | Walkaround | 56 → 12 | 3 → 0 | 65.4 → 63.2 | 42.5 → 26.6 |
| Hubble | Shove | 55 → 11 | 20 → 1 | 41.0 → 51.9 | 16.2 → 43.9 |
| Hubble | Walkaround | 69 → 22 | 9 → 0 | 48.5 → 51.2 | 24.9 → 45.2 |
| Miner | Shove | 70 → 18 | 11 → 6 | 34.6 → 50.2 | 21.1 → 17.9 |
| Miner | Walkaround | 96 → 26 | 5 → 0 | 23.1 → 43.6 | 8.5 → 7.3 |

Hubble has a geometry-dependent clearance rule. Moving a temporary track there retains the position in the key. The position-independent case can reuse the answer for transient tracks with the same width, net, kind, layer range, free-pad state, epsilon mode and opposing participant. Both physical and electrical rules are checked for geometry reads. Clearing the temporary cache also clears the dependency decision. The temporary map uses Boost open addressing where available. Regular board items retain their lifetime and reverse-index invalidation.

The spatial index groups consecutive segments and visits candidate ranges in original order. It preserves the first intersection, two-unit box expansion and the exact segment predicates. Construction is linear and sparse queries benefit from pruning. Overlapping boxes can still cause quadratic work. The optimizer stores directed segment outcomes only during one merge. Walkaround reuses completed clusters, nearest hits and successful walks within one immutable route. Custom filters, clearance overrides and active debug decorators disable this reuse. Native time budgets and iteration limits remain in force.

## Verification limits

The route probe replays actual cursor moves without fixing copper to the board. An independent replay checks each preview against the placer's current node. All 2,528 optimized previews were nonempty, versus 2,524 before. Both runs had zero solid collisions and zero collisions at the cursor. Two short-of-cursor Jetson shove previews, 123 and 124, had the same non-solid collision and identical coordinates in both runs. This check does not certify DRC for a committed route. The original boards already have violations and the Jetson snapshot lacks 1,011 external model references.

The control for version-sensitive plots links a private copy of the common library with the original build identifiers. It uses the measured PCB module and the same export settings. The normal version appears as strokes in SVG title blocks and in manufacturing headers. The PDFs also matched directly after date normalization. The control retains every plot element and applies only the Phase 1 date normalization. All 12 controls matched their baseline digests. No control timing enters the comparison.

Both wave builds passed all [13 stock CTest groups](qa-groups.csv). The Wave 2 run took 151.02 seconds. The focused run passed 80 tests, including a pullback with an empty head, rule dependence, exhaustive first-intersection comparisons, and 100 diagonal searches against 300 pads with offset drills.

## Reproduction

Use the [Phase 1 setup](../README.md) and [Wave 1 diagnostic builds](wave1.md). Run the untimed router captures once with the baseline implementation and once with the optimized implementation. For the baseline capture use the same QA probe, analysis scripts and sampler as the candidate. Resolve profiles before replacing binaries. Set `pass` to `base` or `w2` and `validation` to `validity-base` or `validity-after` respectively.

```sh
xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD" "$validation" --validate-pns --stages shove walkaround
xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD" "inclusive-$pass" --stages shove walkaround
python3 -B qa/perf/analysis/stacks.py "$ROOT/inclusive-$pass"
python3 -B qa/perf/analysis/instrument.py "$BUILD" router
xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD/timers" "timings-$pass" --timers --stages shove walkaround
```

Preserve the original QA executables under `$BUILD/ref/perf` before relinking the optimized probes. After the optimized build, run the standard suite and the independent control. The strict audit returns a failure for any variable trace. Keep that status and inspect the offending rows even if the outcome checks pass.

```sh
xvfb-run -a python3 -B qa/perf/analysis/plot_control.py "$ROOT" "$BUILD" plot-control
bash qa/perf/analysis/run.sh "$ROOT" "$BUILD" w2
OPENBLAS_NUM_THREADS=1 python3 -B qa/perf/analysis/images.py "$ROOT" w2
python3 -B qa/perf/analysis/router_evidence.py "$ROOT" qa/perf/results
python3 -B qa/perf/analysis/compare.py "$ROOT" w2 qa/perf/results
xvfb-run -a python3 -B qa/perf/analysis/confirm.py "$ROOT" "$BUILD" w2 qa/perf/results
xvfb-run -a python3 -B qa/perf/analysis/load_pairs.py "$ROOT" "$BUILD" qa/perf/results
```
