# Wave 5 results

**Two of 55 warm workloads passed 10×.** Both are repeat library name searches. With empty KiCad caches, neither search reached 10×. None of the end-to-end DRC, routing or rendering runs reached its requested wall time. All 55 workloads passed the strict audit. The equivalence checks cover the recorded outputs, with qualifications for the preview geometry, stochastic images and build identifiers below.

| Input file state | Phase 1 sum | Wave 4 sum | Wave 5 sum | Speedup vs Phase 1 | Reduction | Faster | At least 10× |
|---|---:|---:|---:|---:|---:|---:|---:|
| Warm | 149.481 s | 64.579 s | 53.323 s | 2.803× | 64.33% | 53/55 | 2/55 |
| Cold | 152.941 s | 66.777 s | 54.714 s | 2.795× | 64.23% | 53/55 | 1/55 |

Wave 5 reduced the sum of warm medians by 17.43% from Wave 4. The [full before/after scorecard](comparison.md) shows all 55 operations in both modes. The [timings CSV](wave5.csv) includes CPU, p95 and per-move statistics. The [330 individual trials](wave5-measurements.csv) include mincore residency, load and I/O pressure. See also [ranked profiles](profile.md), [implementation details and controls](diagnostics.md) and [reproduction instructions](reproduce.md).

## Targeted warm medians

Times are wall milliseconds. Speedups and reductions compare against Phase 1. The table rounds for display. The [machine-readable scorecard](wave5.csv) retains the measured values.

| Board | Operation | Phase 1 | Wave 4 | Wave 5 | Speedup | Reduction |
|---|---|---:|---:|---:|---:|---:|
| Libraries | fp_search | 3,612.629 | 629.122 | 85.750 | 42.130× | 97.63% |
| Libraries | sym_search | 887.533 | 352.744 | 40.644 | 21.837× | 95.42% |
| Jetson | drc_engine | 3,370.199 | 1,767.697 | 1,345.522 | 2.505× | 60.08% |
| Hubble | drc_engine | 117.488 | 114.544 | 107.323 | 1.095× | 8.65% |
| Miner | drc_engine | 220.867 | 212.594 | 181.384 | 1.218× | 17.88% |
| Jetson | drc_cli | 5,550.110 | 4,806.915 | 3,888.172 | 1.427× | 29.94% |
| Hubble | drc_cli | 2,950.347 | 711.443 | 448.467 | 6.579× | 84.80% |
| Miner | drc_cli | 2,548.133 | 931.793 | 707.836 | 3.600× | 72.22% |
| Jetson | shove | 20,971.586 | 8,639.095 | 7,544.450 | 2.780× | 64.03% |
| Hubble | shove | 13,484.679 | 2,605.802 | 2,132.884 | 6.322× | 84.18% |
| Miner | shove | 13,420.888 | 4,464.058 | 3,887.079 | 3.453× | 71.04% |
| Jetson | walkaround | 8,217.930 | 2,238.637 | 1,884.351 | 4.361× | 77.07% |
| Hubble | walkaround | 13,802.335 | 2,920.201 | 2,328.204 | 5.928× | 83.13% |
| Miner | walkaround | 12,388.573 | 3,812.202 | 2,282.582 | 5.427× | 81.58% |
| Jetson | render | 9,731.738 | 4,001.044 | 3,510.489 | 2.772× | 63.93% |
| Hubble | render | 6,002.578 | 1,173.384 | 920.571 | 6.520× | 84.66% |
| Miner | render | 3,494.510 | 1,157.013 | 969.783 | 3.603× | 72.25% |
| Jetson | step | 1,975.130 | 1,679.947 | 1,534.425 | 1.287× | 22.31% |
| Hubble | step | 2,478.610 | 2,427.493 | 2,271.142 | 1.091× | 8.37% |
| Miner | step | 1,868.397 | 2,082.426 | 1,799.440 | 1.038× | 3.69% |

## First use and repeat searches

The main benchmark runs jobs in a fixed sequence in a private KiCad home. An earlier DRC or ERC process can validate libraries before the search trials. A cold trial evicts input pages. It retains any KiCad validation records. The two cache states must be distinguished.

| Operation | Warm first use | Warm repeat | Cold first use | Cold repeat | Warm first use vs Phase 1 |
|---|---:|---:|---:|---:|---:|
| Footprint search | 484.554 | 81.933 | 973.171 | 630.461 | 7.456× |
| Symbol search | 329.752 | 33.273 | 411.832 | 177.041 | 2.692× |

Each cell above has three processes. Each [pair](library-trials.csv) starts in a new private home and compares both raw outputs to Phase 1. An initial control run stopped because nine pages of a newly copied table remained resident in a cold trial. The control now syncs the new private table before eviction. All 24 replacement trials met the exact residency and artifact checks. The 330 primary measurements were independent of this control. The [phase samples](library-phases.csv) show where time went before and after validation. The [object comparison](library-objects.csv) separately exercises deferred materialization.

## Verification

- [Strict comparison](equivalence.csv) passed 110 timing cells with three processes per cell. Of the 55 workloads, 25 had byte-identical artifacts, 12 matched after normalization, nine required the [plot version control](../../analysis/plot_control.py), three used the deterministic scalar renderer and six used the router preview gates. DRC engine artifacts were byte-exact. CLI DRC, ERC and STEP matched after normalization on every board. The [ear-test replay](ear-checks.csv) rechecked 833,573,777 rejected candidates.
- All 18 PNGs matched the seeded scalar output byte for byte. The three linear RGBA captures also matched the seeded scalar and previous deterministic renderers. Relative to the stochastic Phase 1 images, minimum PNG PSNR was 73.319 dB and minimum SSIM was 0.999998339. The corresponding linear minima were 75.169 dB and 0.999999063. The [per-image metrics](images.csv) include mean absolute and RMS errors. Jetson's [trace capture](render-phases.csv) took 1,028.881 ms. Hubble and Miner took 574.293 and 451.955 ms.
- Across 36 timed router processes there were zero variable moves, zero assertions and no losses on the [success, cursor, width and target gates](routes.csv). The separate collision validation found no collisions in 2,528 moves. Miner shove move 160 had no segments, as in Wave 4. [Timer probes](router.csv) recorded four expired moves for Jetson shove, one for Hubble shove and five for Miner shove. All walkaround timers recorded zero. Jetson shove p95 fell from 349.922 to 108.791 ms.
- [Stock QA](stock-qa.csv) passed all 13 groups in 128.12 s with two jobs. The separate geometry runner passed all 722 cases. The tests cover the recorded boards and fixtures. No packaged runtime or live IPC editor was exercised.

## Why 12 preview traces changed since Wave 4

The [preview comparison](preview-changes.csv) found two changed Jetson shove moves and ten changed Hubble moves. Jetson moves 123 and 124 now reach the cursor before the budget expires. Hubble retained its success, cursor and target counts. The old temporary clearance key could identify distinct multi-segment routes as the same line when they had the same endpoints.

An additional [single-pass stress control](line-control.csv) recomputed every classified line against every segment. Its trace comparison **failed** on 17 of 864 previews, including eight of the ten changed Hubble previews. It hit 19 native deadlines. [Individual differences](line-differences.csv) include later moves following a timeout. This timing-sensitive run cannot establish shape equivalence.

To separate evaluation cost from route decisions, the [partitioned control](line-parts.csv) repeated both Hubble schedules 16 times. It recomputed every sixteenth classified line query per move, rotating the offset. Every replay used the native limits. All 13,824 preview records matched the timed build. For each of the ten changed moves, the query count was stable across all 16 partitions, no deadline expired and the [partitions](line-probes.csv) collectively covered 21,291 line calls. The shadow endpoint key would have reused a different clearance on 1,366 calls in these moves in the first partition. The compact key had zero detected discrepancies. This provides evidence for the changed geometry while retaining the failure record from the single-pass control.

## Remaining gaps

The [provider pass](providers.csv) measured 1,371.1 ms for Jetson DRC. Silkscreen fell from 432.1 to 164.8 ms. Cache generation took 177.2 ms, sliver checking 158.5 ms, edge clearance 130.3 ms, copper width 128.2 ms and solder mask 105.2 ms. The [job pass](job-phases.csv) still spent about 1,108 ms on Jetson schematic parity and 196 ms on Hubble parity. The serial stages keep the summed CPU cost from translating into proportional wall-time savings.

Miner STEP no longer showed the historical slowdown. Its primary and repeat warm medians were 1,799.440 and 1,766.360 ms against 1,868.397 ms in Phase 1. The [six alternating pairs](step-pairs.csv) measured 1,723.725 ms on the saved Wave 4 build and 1,734.039 ms on this build. Both outperform the historical baseline in this control. This small difference does not establish a code-level fix or the cause of the previous slowdown.

The [42 extra confirmation trials](confirmation.csv) include every slower primary cell. Hubble fill was 1.32% slower warm and 0.15% slower cold. Both repeats beat the baseline. Miner warm board load was 39.691 ms against 37.588 ms and repeated at 37.727 ms. Miner cold ratsnest was 1.359 ms against 1.307 ms and repeated at 1.359 ms. Those two small timing increases remain unresolved. The original trial medians stand.
