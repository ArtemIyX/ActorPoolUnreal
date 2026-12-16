# Native storage benchmark

Build and run with CMake from the plugin root. Example for Visual Studio PowerShell

```powershell
$ActorPoolBenchmarkBuild = Join-Path ([System.IO.Path]::GetTempPath()) "ActorPoolNativeBenchmark"
cmake -S Tests/Benchmarks/Native -B $ActorPoolBenchmarkBuild -A x64
cmake --build $ActorPoolBenchmarkBuild --config Release
& (Join-Path $ActorPoolBenchmarkBuild "Release/ActorPoolNativeBenchmark.exe") 10000 5 5489 |
    Set-Content -Encoding utf8 ./actor-pool-native.csv
```

For a single-configuration CMake generator, use `-DCMAKE_BUILD_TYPE=Release` and run the executable from the build directory. Optional positional arguments are sample pairs, repetitions, base seed, and a path for per-pair raw CSV. Raw sample output is disabled by default and can be large. Repetition N uses base seed + N with unsigned arithmetic. Generate CSV outside the repository or keep raw files untracked during measurements.

## Workload and interpretation

- Sweep 100, 1,000, 10,000, and 100,000 slots across 1, 16, 128, and 1,000 pools wherever each pool can contain at least one slot.
- Measure 10%, 50%, 90%, and 100% target lease occupancy. Round down per pool with a one-active-lease minimum. `active_slots` captures the actual total.
- Measure cold metadata reservation and fake actor population separately. The actor-free population path executes slot creation transitions with pre-reserved metadata.
- Prime with 1,000 exchange pairs for each trial, then time one acquire/release pair per sample. Choose a pool and active slot from a seeded trace built before measurement. Release first when the selected pool is full, so all pairs preserve occupancy.
- Report nearest-rank p50, p95, p99, and maximum of individual timed pairs per repetition. `clock_p50_ns` shows the observed timer floor from consecutive clock calls. Compare trials with the same clock, build, and CPU conditions. The reported durations include the timer cost.
- Allocation counts instrument the harness's global scalar `operator new` used by the storage's vectors and pages. Execution fails if any such allocation occurs during reserved warm pairs. The harness also verifies final slot invariants and all surviving leases for each trial.
- Keep compiler/version, generator, build configuration, hardware, OS, commit, and invocation with raw output. Run on a quiet machine. Retain every repetition and report variability when summarizing.

These results measure lifecycle bookkeeping with fake actors. Actual actor construction, reset, callbacks, physics, GC, networking, scheduling, and host-frame costs require the engine benchmarks.
