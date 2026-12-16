# Wave 1 measurements

[Timings and image metrics](wave1.csv) use the same three fresh processes per cache mode as Phase 1. All fixture residency checks passed. The full 13-group QA run passed in 160.82 s. The warm medians missed the 10x target on all three boards. The missing Jetson models from Phase 1 are still absent.

## Untimed diagnosis

The stack sampler interrupts each thread after 4 ms of thread CPU time. It walks up to 48 frames from the signal context with libunwind and maps return addresses to callers. It counts one sample at most once per function. Inclusive percentages overlap. These profiles run separately from benchmarks. For builds without libunwind the original leaf-only sampler remains available.

| Board | Baseline samples | shadeHit | IntersectP | BBOX_3D::Intersect | After seeding, IntersectP | After seeding, BBOX_3D::Intersect |
|---|---|---|---|---|---|---|
| Jetson | 16188 | 86.7% | 43.7% | 44.5% | 46.7% | 47.4% |
| Hubble | 7220 | 87.3% | 30.5% | 28.4% | 38.2% | 34.3% |
| Miner | 7499 | 86.6% | 36.3% | 31.5% | 43.0% | 36.6% |

The table below gives wall milliseconds from single timer passes. Layers and BVH are included in scene. Post includes shading and blur. The after pass also saves raw RGBA data during the shading phase for the correctness check. CLI startup, uninstrumented work, conversion and destruction are outside these phases. The end-to-end timings in the CSV include all production work and no probes.

| Board | Pass | Board load | Scene | Layers | BVH | Preview | Trace | Post | Save |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Jetson | Base | 1118.07 | 1374.03 | 477.05 | 221.97 | 22.86 | 6481.95 | 110.51 | 52.17 |
| Jetson | Wave 1 | 1118.67 | 1421.81 | 501.39 | 203.68 | 21.37 | 2563.68 | 80.41 | 51.98 |
| Hubble | Base | 27.34 | 85.09 | 63.22 | 6.50 | 10.59 | 2681.14 | 109.64 | 38.92 |
| Hubble | Wave 1 | 32.18 | 89.66 | 68.57 | 5.77 | 10.74 | 890.10 | 78.37 | 38.16 |
| Miner | Base | 91.52 | 161.26 | 91.45 | 35.63 | 10.63 | 2572.68 | 102.30 | 38.63 |
| Miner | Wave 1 | 95.15 | 166.38 | 100.45 | 31.15 | 20.64 | 808.02 | 78.22 | 39.17 |

Headless startup caps the general pool at eight workers by default. The offscreen renderer supplies extra workers up to 32 logical processors when there is no explicit thread setting. It reuses the workers for tracing, shading and blur. The two random sequences now wrap in unsigned arithmetic, are local to each thread and restart at each tile or postprocessing row. The SIMD path evaluates the same ray-slope comparisons in parallel across axes. A test exercises 100000 rays against the original scalar predicate at five distance cutoffs. A trial with SAH splitting changed pixels on all boards, so the original split and hit order were retained. No triangle or sample approximation was applied.

## Equivalence

All six measured PNGs of each board match one another, the fixed-stream scalar traversal and the diagnostic capture. All three linear RGBA float buffers before shading match the fixed-stream scalar traversal byte for byte. The original renderer has shared random state and varies from run to run. Its frames differ from these frames. The CSV gives means over comparisons with six original PNGs and a separate comparison with one original linear color capture. RGB error uses full scale 255 for PNG and 1 for the linear buffer. Luminance SSIM uses valid 11 by 11 Gaussian windows with sigma 1.5. The audit retains per-pair alpha and changed-pixel counts separately. The original and optimized Jetson images differed by 26817.5 pixels on average, compared with 26749.9 between original runs. The corresponding numbers were 22733.2 and 22667.7 on Hubble, 15919.7 and 15988.7 on Miner.

## Reproduction

Use the Phase 1 environment from the parent directory with libunwind development headers, NumPy and SciPy. Run from the checkout with absolute ROOT and BUILD paths, a private home and an isolated virtual display. Resolve sampled addresses before rebuilding. For the original stack capture use the baseline binaries and the new QA tools. The reference radiance option recompiles the relevant original translation units from git into a private diagnostic module. The scalar option uses the original BVH and the new seeded renderer.

```sh
mkdir -p "$BUILD/stacks/perf"
ln -s "$BUILD/kicad" "$BUILD/stacks/kicad"
ln -s "$BUILD/perf/qa_pcbnew" "$BUILD/stacks/perf/"
cc -DKPERF_UNWIND -fPIC -O2 -shared qa/perf/sample.c -o "$BUILD/stacks/perf/sample.so" -pthread -ldl -lrt -lunwind
xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD" inclusive
python3 -B qa/perf/analysis/stacks.py "$ROOT/inclusive"
python3 -B qa/perf/analysis/instrument.py "$BUILD" render router
xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD/timers" phases --timers
for kind in reference scalar current; do
    python3 -B qa/perf/analysis/instrument.py "$BUILD" render --radiance "$kind"
    xvfb-run -a python3 -B qa/perf/analysis/profile.py "$ROOT" "$BUILD/$kind" "radiance-$kind" --stages render --timers
done
xvfb-run -a python3 -B qa/perf/bench.py "$ROOT" "$BUILD" w1 --stages render
python3 -B qa/perf/analysis/images.py "$ROOT" w1
```
