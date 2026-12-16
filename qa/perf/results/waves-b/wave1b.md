# Wave 1B raytrace

The [render trials](wave1b.csv) include the three cold and three warm processes per board. P95 uses the nearest rank. The wall and CPU columns cover the whole command. Phase values in both rows for a board come from one separate linear RGBA capture. The scene includes layers and BVH. The original Jetson model availability limitations still apply.

| Board | Original trace ms | Scalar SAH trace ms | Four-wide trace ms | Scene ms | End-to-end warm ms | Baseline speedup |
|---|---:|---:|---:|---:|---:|---:|
| Jetson | 6481.95 | 2859.01 | 1285.72 | 1116.74 | 3906.63 | 2.49× |
| Hubble | 2681.14 | 976.82 | 646.94 | 82.52 | 1037.23 | 5.79× |
| Miner | 2572.68 | 923.24 | 556.05 | 146.72 | 1127.56 | 3.10× |

All three missed the requested times. Jetson layer construction alone took 486.03 ms. The layer clipping queries run in parallel with deterministic publication and the two trees build concurrently in disjoint ranges. The upper levels of each tree also split across idle workers. The second tree costs memory and both trees live until scene teardown.

## Controlled experiments

In the Jetson, Hubble, Miner order, changing the whole renderer to SAH with original-index ties and up to eight primitives per leaf changed 9015, 6660, 11214 seeded pixels. With a midpoint tree for closest hits and SAH for shadows alone, the differences were 1745, 4226, 1151. A boolean OR is order-independent only if its operands stay the same. Changing leaf bounds changes which primitives get tested. Singleton splitting for shadows removed all three differences. Applying singleton SAH to the packet path still changed 632, 85, 65 pixels. Packet frustum rejection and reuse of nearby leaves are sensitive to grouping.

The retained implementation keeps the original tree for packets and neighbouring samples. Individual rays use singleton SAH, with co-located centroids sharing leaves. Original indices break exact ties and map secondary hits back to packet leaves. The four-wide layout tests the same six slope inequalities as the scalar code. An occluder hint stores only a node index and rechecks the box, material and primitive on every use. No quality setting or sample count changed.

Jetson inclusive sampling before these changes attributed 47.5% of 14504 samples to shadow traversal. In the new traversal profile before the last ray classification and tile scheduling changes, 3980 of 10250 samples were in shadow traversal and 2748 in closest traversal. Layer item intersections accounted for 12.4% and layer shadow tests 7.0%, overlapping the traversal shares. Triangle intersections accounted for 1.1%. Of 231 main-thread reload samples, 105 included layer construction and 79 polygon booleans.

## Correctness and reproduction

All 18 PNGs matched the respective scalar SAH and optimized captures. Each 21876736-byte linear buffer also matched both scalar SAH and the prior seeded midpoint control. PSNR and SSIM in the CSV are means over six stochastic baseline comparisons. The new BBox3D test covers equal distances, the finite shadow cutoff, parallel rays and packet leaf reuse. These checks cover the fixtures and tested directions. They do not prove equality on arbitrary boards.

Follow the [original profiling instructions](../wave1.md) at the respective revisions for the baseline and previous seeded captures. For this revision run the render instrumentation with each of the radiance arguments `binary` and `quad`, then run the corresponding profiles in `radiance-binary` and `radiance-quad`. Compare with `python3 -B qa/perf/analysis/images.py "$ROOT" "$RUN" --captures binary quad`. The binary capture disables SIMD traversal and uses scalar BBOX_3D predicates with the new tie policy and SAH.

All 13 stock QA groups passed in 162.19 s.
