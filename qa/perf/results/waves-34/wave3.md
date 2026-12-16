# Wave 3 library loading

The subsequent full QA run exposed a cancellation regression in the initial concurrency policy. [Wave 4](wave4.md) includes the correction and reruns every library workload. See the [adapter scheduling evidence](diagnostics.md) for the failing case and the focused retest.

[Timings, CPU, p95 and fingerprints](library-delta.csv) cover 60 fresh processes against Phase 1.
[Separate phase timers](library-phases.csv) use the previous wave, the UUID change alone and the combined patch, in that order. Library teardown is outside the timed search. CLI stages include startup and teardown.

| Warm median, ms | Phase 1 | Wave 3 | Speedup |
|---|---:|---:|---:|
| Footprint search | 3612.629 | 499.525 | 7.23× |
| Symbol search | 887.533 | 316.401 | 2.81× |
| Jetson CLI DRC | 5550.110 | 5215.709 | 1.06× |
| Hubble CLI DRC | 2950.347 | 2905.603 | 1.02× |
| Miner CLI DRC | 2548.133 | 2495.137 | 1.02× |
| Jetson ERC | 1803.332 | 1785.489 | 1.01× |
| Hubble ERC | 1550.514 | 1209.288 | 1.28× |
| Miner ERC | 1466.200 | 1135.150 | 1.29× |

The original 10× search targets remain open. Before changing UUID generation the inclusive stack samples placed 46.6% of footprint CPU and 70.5% of symbol CPU under KIID. After that change, allocator arena growth through mprotect accounted for 59.0% and 63.7%. A diagnostic sweep of 8, 12, 16, 22 and 30 workers favored eight for the native bulk loads on this 32-thread glibc host. File size ordering did not help consistently. The timed binaries use the system allocator.

The native footprint plugin now hands the parsed objects to the adapter under its plugin lock. The Linux name index rechecks every filename, device, inode, size, modification time and change time before reuse. A mismatch falls back to normal enumeration. Name lookup fell from 2207.8 to 46.0 ms in the probes. The combined wait for workers still took 473.4 ms for footprints and 299.0 ms for symbols. Both paths still parse the libraries and report errors.

The 11 KIID and 14 footprint adapter tests passed. The library probes checked zero load errors, 155 footprint libraries with 15,468 names and 79 hits, and 223 symbol libraries with 22,911 names and 76 hits. The four library outputs matched byte for byte and the six CLI outputs matched under the original normalization. The table-only cold groups were recollected after the first newly copied config files remained resident, keeping the invalid groups separately. Host I/O pressure reached 56.8% on a 10-second average in the replacement symbol table trials. The cold symbol table median of 62.205 ms includes these stalls. Each included cold trial had zero resident input pages. Each warm trial had full residency.

Use `analysis/job_phases.py BUILD` for private instrumented binaries, then `analysis/profile.py ROOT BUILD/phases NAME --timers` with the desired projects and stages. `analysis/phase_table.py ROOT NAME ...` exports the checkpoints. `analysis/library_delta.py ROOT RUN OUTPUT.csv` verifies the focused results against the original artifacts. Inclusive stacks use the existing separate unwind sampler.
