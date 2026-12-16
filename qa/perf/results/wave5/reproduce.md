# Reproducing Wave 5

Use the [same local build and frozen fixtures](../../README.md) as Phase 1. Retain the original baseline, Wave 4 manifests and diagnostic captures. Build the QA probes from this revision. Keep both the Wave 4 and current common libraries with their own binaries. The saved Wave 4 build below is named `REF4`. Use private output directories. The timing scripts reuse completed trials in a named run, so choose new names for independent runs. Force the C locale used by the harness. No test needs a live editor.

## Controls

Run the [stack sampler setup](../waves-b/wave1b.md) before the inclusive profiles. The pre-change profiles are from Wave 4. All decision replays, timers, validation and images operate outside the timing trials. The separate library pairs create empty user caches and explicitly set file residency for each process. They require a Linux build with the optional OpenSSL digest support. Use the same KiCad version and configuration directory naming as the baseline.

```bash
set -euo pipefail
umask 077
unset DISPLAY WAYLAND_DISPLAY
export LC_ALL=C.UTF-8 PYTHONDONTWRITEBYTECODE=1
A=qa/perf/analysis
D=qa/perf/results/wave5
mkdir -p "$D"
run_profile() {
    xvfb-run -a python3 "$A/profile.py" "$ROOT" "$@"
}
python3 qa/perf/build_probes.py "$BUILD"
python3 "$A/instrument.py" "$BUILD" router --verify-pns
run_profile "$BUILD/verify-pns" verify5h --timers --stages shove walkaround
python3 "$A/check_router.py" "$ROOT/verify5h" "$D"
run_profile "$BUILD" validity-w5 --validate-pns --stages shove walkaround
python3 "$A/instrument.py" "$BUILD" router
run_profile "$BUILD/timers" timings-w5 --timers --stages shove walkaround
run_profile "$BUILD" inclusive-w5 --stages shove walkaround
python3 "$A/stacks.py" "$ROOT/inclusive-w5"
python3 "$A/router_evidence.py" "$ROOT" "$D" --run w5 --validity validity-w5
for traversal in binary quad
do
    python3 "$A/instrument.py" "$BUILD" render --radiance "$traversal"
    run_profile "$BUILD/$traversal" "radiance-${traversal}5" --timers --stages render
done
python3 "$A/job_phases.py" "$BUILD"
run_profile "$BUILD/phases" t5final --timers --drc-profile \
    --stages drc_cli drc_engine erc pdf gerbers svg drill step
python3 "$A/phase_table.py" "$ROOT" t4final t5final > "$D/job-phases.csv"
run_profile "$BUILD" i5post --stages fp_search sym_search drc_engine drc_cli step render
python3 "$A/stacks.py" "$ROOT/i5post"
python3 "$A/core_evidence.py" "$ROOT" "$D" \
    --profiles i5pre i5post --timers t4final t5final
python3 "$A/verify_ears.py" "$BUILD"
run_profile "$BUILD/verify-ears" ears5final --timers --stages connectivity fill drc_engine
xvfb-run -a python3 "$A/library_objects.py" "$ROOT" "$BUILD" "$D"
xvfb-run -a python3 "$A/library_trials.py" "$ROOT" "$BUILD" "$D" --name first-use5b
xvfb-run -a python3 "$A/step_pairs.py" "$ROOT" "$REF4" "$BUILD" "$D"
xvfb-run -a python3 "$A/plot_control.py" "$ROOT" "$BUILD" plot-control-5
```

The legacy capture label `quad` means the optimized path. On this host `quad5` selects the eight-wide path. The `binary5` diagnostic compiles the scalar SAH traversal and uses virtual primitive calls. `quad4` and `quad` are older deterministic controls. The primary run is independent of these control directories.

## Benchmark and gates

```bash
bash "$A/run.sh" "$ROOT" "$BUILD" w5
OPENBLAS_NUM_THREADS=1 python3 "$A/images.py" "$ROOT" w5 --captures binary5 quad5
python3 "$A/compare.py" "$ROOT" w5 "$D" --wave 5 --plot-control plot-control-5
python3 "$A/preview_changes.py" "$ROOT" "$D" w4 w5
python3 "$A/geometry_evidence.py" "$ROOT" "$D" --ears ears5final \
    --captures quad quad4 binary5 quad5 --run w5
```

The suite runs `audit.py`, `stability.py`, the trial export and the ranked profile report. The comparison checks identical fixtures, model inventories and the measured PCB module for plot controls. Stock QA uses the baseline test environment, isolated HOME and Xvfb, with `ctest -j2 --output-on-failure --no-tests=error -R '^qa_(common|pcbnew(_.*)?|eeschema|cli)$'`. Also run `qa_kimath`. The expanded and new targeted cases are `PNSFirstSelfIntersection` and `SymbolLibraryParseError/IndexedEnumerationAndMaterialization`.

## Additional controls

Run the library phase timers with an empty private home, then in a second home primed by one ordinary search. The initial library profiles in `i5post` include native parsing. `i5reuse` isolates repeat searches. The following commands add the pilot and follow-up controls. Run the single-pass stress check last. It returned a nonzero status on this host because of differing preview traces, documented in [the results](wave5.md).

```bash
run_profile "$BUILD/phases" t5first --timers --projects libraries --stages sym_search fp_search
xvfb-run -a python3 qa/perf/bench.py "$ROOT" "$BUILD" i5reuse --smoke \
    --projects libraries --stages sym_search fp_search
run_profile "$BUILD/phases" i5reuse --timers --projects libraries --stages sym_search fp_search
run_profile "$BUILD" i5reuse --projects libraries --stages sym_search fp_search
python3 "$A/stacks.py" "$ROOT/i5reuse"
python3 "$A/core_evidence.py" "$ROOT" "$D" \
    --profiles i5pre i5post i5reuse --timers t4final t5final
python3 "$A/phase_table.py" "$ROOT" t5first i5reuse > "$D/library-phases.csv"
export KPERF_VIRTUAL_DISPLAY=1
xvfb-run -a python3 "$A/confirm.py" "$ROOT" "$BUILD" w5 "$D" --all-slow --also step
python3 "$A/instrument.py" "$BUILD" router --full-lines
xvfb-run -a python3 "$A/line_parts.py" "$ROOT" "$BUILD" "$D" --parts 16
run_profile "$BUILD/full-lines" line5fresh --projects hubble --timers --stages shove walkaround
python3 "$A/line_evidence.py" "$ROOT" "$D" line5fresh w4 w5
```
