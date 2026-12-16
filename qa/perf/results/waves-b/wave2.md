# Wave 1B and Wave 2B review

**The nine warm medians improved by 56.45% to 82.44%. None reached 90%.** All six preview workloads were repeatable across the timed trials. Thirteen moves expired in the separate timer replay, and one move produced a preview outside the preceding Wave 2 set. Full behavioral equivalence remains unproven.

The [full comparison](comparison.md) includes both cache modes for all 55 workloads. [Per-trial data](wave2-measurements.csv) contains wall and CPU nanoseconds, page counts, assertion counts and host pressure. [Summary data](wave2.csv) includes p95 and per-move statistics. The figures below compare the combined build to Phase 1 using three fresh warm processes per median. Move p95 pools the three trials. The source baseline was `8f5e96421bb`. The final manifest records the Wave 1B HEAD `4f1f944cbc3` and the binary hashes after building the Wave 2B changes before committing. Inputs, model inventory, libraries, kernel and CPU affinity matched the original run.

| Operation | Phase 1 ms | Wave 2 ms | Wave 2B ms | Speedup | Reduction | Move p95 ms, baseline → current |
|---|---:|---:|---:|---:|---:|---:|
| Jetson render | 9731.738 | 4947.624 | 4237.871 | 2.296× | 56.45% | — |
| Hubble render | 6002.578 | 1141.637 | 1054.252 | 5.694× | 82.44% | — |
| Miner render | 3494.510 | 1380.319 | 1131.728 | 3.088× | 67.61% | — |
| Jetson shove | 20971.586 | 11062.910 | 8553.730 | 2.452× | 59.21% | 349.922 → 121.986 |
| Hubble shove | 13484.679 | 4106.964 | 2789.896 | 4.833× | 79.31% | 274.807 → 26.122 |
| Miner shove | 13420.888 | 6022.303 | 4578.881 | 2.931× | 65.88% | 149.452 → 27.132 |
| Jetson walkaround | 8217.930 | 4678.052 | 2107.649 | 3.899× | 74.35% | 73.355 → 18.341 |
| Hubble walkaround | 13802.335 | 4880.556 | 2968.063 | 4.650× | 78.50% | 192.924 → 31.261 |
| Miner walkaround | 12388.573 | 5188.653 | 3560.719 | 3.479× | 71.26% | 133.621 → 36.631 |

## Verification

The full 13-group QA run passed in 147.81 seconds. All 330 timed processes succeeded, with exact input page residency, no assertions and no missing profiles. The unchanged strict audit passed all 55 workloads. It checks repeatability within a build. The [cross-build checks](equivalence.csv) found 25 byte-exact matches, 12 normalized matches, nine plot matches under the independent version-string control, three seeded renderer matches and six successful preview outcome checks. All 12 plot controls matched the baseline after normalization. All 108 timed trials of the six core engine operations had identical artifact inventories and bytes to the original warm reference for the same board and stage.

The [route outcomes](routes.csv) compare the original and final builds. All 15,168 moves succeeded across the 36 timed router processes. Cursor hits and target counts met or exceeded the best original trial. The separate [preview comparison](preview-changes.csv) records changed or variable move positions and diagnostic deadline counts across the baseline, preceding Wave 2 and final runs. The counts below use distinct move positions per workload.

| Replay | Successful | At cursor | Targets | Variable moves | New trace positions |
|---|---:|---:|---:|---:|---:|
| Jetson shove | 400 | 268 → 268 | 17 → 17 | 4 → 0 | 7 |
| Jetson walkaround | 400 | 246 → 246 | 15 → 15 | 7 → 0 | 3 |
| Hubble shove | 432 | 175 → 175 | 12 → 12 | 2 → 0 | 9 |
| Hubble walkaround | 432 | 175 → 175 | 12 → 12 | 10 → 0 | 9 |
| Miner shove | 432 | 250–257 → 259 | 17–18 → 18 | 10 → 0 | 19 |
| Miner walkaround | 432 | 246 → 247 | 19 → 19 | 3 → 0 | 14 |

There were 61 move positions with traces outside the original set, 17 of which reached the cursor. The only new completed-target geometry was move 80 on Miner in both policies. No width changed. The only trace outside the preceding Wave 2 set was Miner shove move 160. It missed the cursor on all three builds. All six final runs showed one point, compared with three at baseline and in Wave 2. The six new times ranged from 349.69 to 351.84 ms. The final CPU profile, stack profile, timer and validation replays also agreed with the timed preview traces. A different interleaving or host load can still change outcomes near the time limits.

## Rendering

The [Wave 1B measurements and experiments](wave1b.md) isolate the renderer at that commit. The combined timings above include the Wave 2B geometry changes. The original board snapshots, missing Jetson model inventory and render settings are unchanged. At the requested 1600 × 900 setting the renderer produced 1568 × 872 pixels, as at baseline.

All 18 timed PNGs matched the corresponding scalar SAH and four-wide captures byte for byte. The [hashes](render-hashes.csv) also cover the linear RGBA buffers in the two separate diagnostic builds from Wave 1B. Each 21,876,736-byte buffer matched exactly. Each board had zero changed pixels across 15 pairs of final PNGs. Original stochastic images differ from the seeded output. The [image metrics](images.csv) contain the six original PNG comparisons and a linear comparison per board. Values below are means over the six PNG comparisons.

| Board | MAE | RMS | PSNR dB | SSIM |
|---|---:|---:|---:|---:|
| Jetson | 0.00236428 | 0.05221583 | 73.7752 | 0.999998630 |
| Hubble | 0.00203878 | 0.05403378 | 73.4786 | 0.999998478 |
| Miner | 0.00069452 | 0.02923847 | 78.8140 | 0.999999081 |

Jetson's separate phase capture spent 1,144.57 ms loading the board and 1,116.74 ms constructing the scene. Those two phases alone exceeded 1,700 ms. The trace fell from 6,481.95 ms to 1,285.72 ms, a 5.04× improvement. Hubble and Miner tracing took 646.94 ms and 556.05 ms, each longer than its full render target. The hybrid renderer still builds both a midpoint packet tree and a singleton SAH tree to retain the exact packet and neighbouring-leaf behavior on these fixtures.

## Changes to PNS

Hubble's geometry-dependent clearance rules use one area predicate and a disjunction of three courtyard predicates. The compact cache uses the results of KiCad's own compiled conditions on each temporary segment, including layer and boundary handling. A last-probe lookup avoids repeating those tests across obstacles. Unsupported expressions and pair-dependent rules retain the existing key. Multi-segment lines under geometry-dependent rules retain the full segment evaluation path. Only board-backed obstacles qualify. The compact key retains both nets, board identity, layer ranges, width, free-pad flags, item kinds, epsilon mode and argument order. Invalidation follows the owner and the routing session.

Two copper segments can reject a distant contact using the maximum of the board minimum and the worst copper and physical clearance rules. The R-tree shared with edges and pad overrides keeps its original radius. A cluster without an area cap can filter neighbours that cannot enter the queue before running expensive collision predicates. Capped searches still need the original visit order and extent tests. Segment contacts are reusable within one fixed walkaround world and policy. A broader cache across route calls slowed all six smoke cases and was discarded.

The self-intersection sweep sorts by minimum X, filters Y intervals with two units of padding and checks the original integer predicates. It tracks the lexicographically first segment pair independently of traversal order. At 32 active edges it can switch to an indexed interval sweep. The bound is O(n log n + k) for k overlapping expanded **boxes**, which can still be quadratic. Short chains under 64 segments use the bounded direct scan. The tests compare the returned indices and point with exhaustive search, including nearly vertical, dense, closed and near-tolerance cases. Plain-line compaction also has 512 randomized comparisons.

## Diagnostic replays

The [timer and stack summary](router.csv), [move timers over 50 ms](slow-moves.csv), [per-move sampled callers](slow-stacks.csv) and [inclusive source locations](router-sites.csv) use separate diagnostic runs. Nested shares overlap. The location table retains up to 40 router, geometry and DRC source sites per group. A timer indication of expiry belongs to the diagnostic move only. It cannot establish why another process returned a particular preview.

Each pair below compares Wave 2 with Wave 2B. Sample counts cover the whole replay, including fast moves.

| Replay | Over 50 ms | Expired moves | All samples | QueryColliding | Clearance | SelfIntersecting |
|---|---:|---:|---:|---:|---:|---:|
| Jetson shove | 63 → 45 | 6 → 6 | 3423 → 2282 | 2156 → 1133 | 982 → 433 | 140 → 116 |
| Jetson walkaround | 12 → 5 | 0 → 0 | 1313 → 755 | 789 → 260 | 337 → 80 | 47 → 50 |
| Hubble shove | 11 → 5 | 1 → 1 | 1116 → 663 | 651 → 277 | 451 → 196 | 92 → 55 |
| Hubble walkaround | 22 → 5 | 0 → 0 | 1218 → 813 | 664 → 335 | 434 → 246 | 102 → 68 |
| Miner shove | 18 → 16 | 6 → 6 | 1811 → 1148 | 914 → 440 | 306 → 136 | 265 → 202 |
| Miner walkaround | 26 → 9 | 0 → 0 | 1357 → 946 | 590 → 237 | 116 → 47 | 280 → 293 |

Jetson shove expired on moves 123, 124, 196, 197, 200, 212. Together they took 2,108.48 ms.

Hubble shove expired on move 243, which took 349.99 ms.

Miner shove expired on moves 53, 160, 256, 336, 382, 384. Together they took 2,105.84 ms.

The independent validation replay called the router's collision check in the current preview node for all 2,528 moves. It found zero solid or at-cursor collisions. Jetson shove moves 123 and 124 still reported movable-item contact, also observed at baseline. Miner shove move 160 yielded a zero-segment preview in validation. These observations describe previews. They do not constitute a DRC check of newly committed copper.

The 350 ms native shove limit remains in force, as do the 250 shove and 40 walkaround iteration settings. The expired moves alone exceed the entire replay budgets on Jetson and Miner. Jetson moves 123 and 124 called walkaround 231 and 229 times. Jetson move 200 spent 296.50 ms in optimization with one walkaround call. Miner move 160 entered the shove engine twice in this replay, versus once in the earlier timer runs.

Among slow Jetson shove moves, 49.0% of samples included collision queries. The index visitor's call into item collision accounted for 35.9%. Among slow Hubble walkaround moves, 45.3% included the clearance resolver's copper rule query. The 150 samples in this group give limited precision. On Miner walkaround, 69.7% of slow samples included the walkaround graph and 46.9% included self-intersection. The sweep did not reduce the sampled cost of self-intersection across the full Miner walkaround replay.

## Independent router checks

An initial candidate reused a result based on the owned obstacle address without checking mutable properties. Two Jetson shove clearance comparisons disagreed with fresh evaluation in an untimed stress replay. A focused test that changed the obstacle's net or free-pad flag in place reproduced four stale values. The final build checks the additional key fields and restricts the compact cache to board-backed obstacles. The focused test passed. The exact reason for each of the two original mismatches was not captured.

In the [full decision replay](router-checks.csv), all 45,423,100 compact-cache hits matched fresh rule resolution. All 3,601,885 copper bound rejections returned empty collision sets under the full item predicate. All 1,395,872 reused segment contact lists matched fresh queries, including clearance and order. A second Jetson shove replay checked 15,986,028 clearances, 1,553,415 bounds and 427,024 lists without discrepancies. These diagnostic calls add work and can change the path taken under a deadline. They cover the decisions reached in those replays.

## Timing increases

Of the 110 timing cells, 42 increased and seven increased by more than 10%. Four of the seven were Jetson load or ratsnest cases. The remaining three were Jetson SVG, Jetson ERC and Miner in-editor DRC. No optimizations from Waves 3 or 4 are included.

The [independent repeats](confirmation.csv) include 42 more processes. Operations with a slowdown over 10% in either mode were repeated in both modes, along with Miner render. These times do not replace the primary results.

| Slower cell | Baseline ms | Current ms | Repeat ms | Alternating original ms | Alternating current ms |
|---|---:|---:|---:|---:|---:|
| jetson erc cold | 1772.471 | 2103.336 | 1797.244 | — | — |
| jetson pcb_load cold | 1248.472 | 1667.180 | 1001.110 | — | — |
| jetson ratsnest cold | 15.513 | 17.286 | 17.754 | 17.336 | 18.713 |
| jetson sch_load warm | 574.567 | 803.754 | 533.190 | — | — |
| jetson sch_load cold | 601.817 | 969.537 | 546.175 | — | — |
| jetson svg cold | 2224.357 | 2573.186 | 2233.390 | — | — |
| miner drc_engine cold | 217.708 | 269.715 | 239.052 | — | — |

The [alternating trials](w2bf-pairs.csv) cover engine cases that remained over 10% slower on both passes. Six pairs reverse order on every other pair. Both executables use the current shared libraries. This control can identify differences between executables but cannot isolate changes in shared libraries.

Six of the seven timing increases were below 10% on repeat. Jetson cold ratsnest remained slower. In alternating trials the current executable was slower in five of six pairs, with a 7.94% increase in the ratio of the two medians. Of 129 final exclusive samples, 25 landed in the allocator, 23 in shared pointer code and 16 in tree operations. No sample landed in a modified source file. This does not rule out indirect effects or a performance regression.

## Reproduction

Use the same [Phase 1 input inventory](../../README.md), saved baseline executables and [Wave 1B scalar and four-wide captures](wave1b.md). Preserve the original run directories for the baseline and Wave 2. Rebuild the optimized QA probes with `qa/perf/build_probes.py` before running these commands. The QA replay and decision checker each require a fresh run directory. Resolve stacks before relinking any binaries. The strict audit is part of `run.sh`. Preserve its exit code even when continuing to the other comparisons.

```sh
dest=qa/perf/results/waves-b
analysis=qa/perf/analysis
python3 -B "$analysis/instrument.py" "$BUILD" router
xvfb-run -a python3 -B "$analysis/profile.py" "$ROOT" "$BUILD" validity-w2bf --validate-pns --stages shove walkaround
xvfb-run -a python3 -B "$analysis/profile.py" "$ROOT" "$BUILD" inclusive-w2bf --stages shove walkaround
python3 -B "$analysis/stacks.py" "$ROOT/inclusive-w2bf"
xvfb-run -a python3 -B "$analysis/profile.py" "$ROOT" "$BUILD/timers" timings-w2bf --timers --stages shove walkaround
python3 -B "$analysis/instrument.py" "$BUILD" router --verify-pns
xvfb-run -a python3 -B "$analysis/profile.py" "$ROOT" "$BUILD/verify-pns" verify-w2bf --timers --stages shove walkaround
python3 -B "$analysis/check_router.py" "$ROOT/verify-w2bf" "$dest"
xvfb-run -a python3 -B "$analysis/plot_control.py" "$ROOT" "$BUILD" plot-control-2bf
rc=0
bash "$analysis/run.sh" "$ROOT" "$BUILD" w2bf || rc=$?
OPENBLAS_NUM_THREADS=1 python3 -B "$analysis/images.py" "$ROOT" w2bf --captures binary quad
python3 -B "$analysis/router_evidence.py" "$ROOT" "$dest" --run w2bf --validity validity-w2bf
python3 -B "$analysis/compare.py" "$ROOT" w2bf "$dest" --plot-control plot-control-2bf
python3 -B "$analysis/preview_changes.py" "$ROOT" "$dest" w2 w2bf
export KPERF_VIRTUAL_DISPLAY=1 LC_ALL=C.UTF-8 PYTHONDONTWRITEBYTECODE=1
xvfb-run -a python3 -B "$analysis/confirm.py" "$ROOT" "$BUILD" w2bf "$dest"
xvfb-run -a python3 -B "$analysis/load_pairs.py" "$ROOT" "$BUILD" "$dest" --run w2bf --repeat-slow
exit "$rc"
```
