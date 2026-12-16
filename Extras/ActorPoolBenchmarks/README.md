# Packaged actor lifecycle benchmark

Enable this default-disabled companion only in the benchmark host. The game runs the workload only with `-ActorPoolBenchmark` in a started standalone game world. No project asset, editor automation module, or commandlet is required at runtime.

## Build and run

From the ActorPool plugin workspace, generate the temporary fixture and package both Development and Shipping with the verification harness.

```powershell
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:/Epic Games/UE_5.7' `
    -Companion ActorPoolBenchmarks -SkipAutomation -Package
```

Record the reported output directory. In either package, run the real game binary in the `ActorPoolHost/Binaries/Win64` directory. Add the configuration suffix to the Shipping executable when present. The benchmark exits after saving its reports.

```powershell
$ActorPoolBenchmarkOut = Join-Path ([System.IO.Path]::GetTempPath()) 'ActorPoolBench-Development'
& '<package>/Windows/ActorPoolHost/Binaries/Win64/ActorPoolHost.exe' `
    -Unattended -NullRHI -NoSound -NoSplash -notraceserver -ActorPoolBenchmark `
    -ActorPoolBenchmarkActors=64 -ActorPoolBenchmarkGroups=16 `
    -ActorPoolBenchmarkRepetitions=8 -ActorPoolBenchmarkSeed=5489 `
    "-ActorPoolBenchmarkOut=$ActorPoolBenchmarkOut"
```

Keep distinct output directories for configurations and repeat runs. Defaults are 64 concurrent actors, 16 sample groups per mode, eight repetitions, and seed 5489. The accepted bounds are 1–256 actors, 1–128 groups, and 1–32 repetitions. Use a clean, idle standalone process and retain the engine build log, repository revision, invocation, and report files. Run with the same renderer, sound, and rate-limiting options before comparing results.

## Workload and reports

- Each measured group acquires or spawns all actors before releasing or destroying them. Native and warm groups use the same actor class and seeded transforms and verify actual placement. `ATargetPoint` exercises a minimal actor and `ATriggerBox` adds a primitive overlap component. Warm pools are fully loaded before timing. Native and warm order alternates by repetition.
- Cold groups time prewarm of an empty, metadata-reserved pool using explicit loading-budget override. This counts physical actor creation and inactive setup at the pool's spawn anchor. Placement and release use the warm comparison. Cold trim completes before the next sample and is outside the operation timer.
- `samples.csv` contains one row per measured group, with elapsed wall time on the game thread, wall interval until the next world tick, and GC events over that interval. Divide game-thread elapsed milliseconds by actors per group for amortized cost. Summarize percentiles across groups per actor class and mode, retaining raw repetitions and order.
- `metadata.json` records success, engine and build configuration, hardware, workload controls, expected report size through actual sample count, and process resident memory before and after the matrix. An exit code of zero and `success: true` together indicate a completed run. The default matrix has 768 rows and 49,152 actor operations.
- The next-tick interval includes normal engine work and process scheduling. The runner does not force GC between samples. Actor and platform details affect both GC and rendering. NullRHI results do not measure rendered, physics-heavy, AI, streaming, or replicated workloads.

## Retained Win64 reference runs

UE 5.7.4 Development and Shipping packages on a Ryzen 9 9950X3D, Windows 10.0.26300, NullRHI and sound disabled. Each default 64-actor, 16-group, eight-repetition matrix produced 768 rows, with zero completed GC events during sampled frame intervals. Runs used `-notraceserver` with no trace capture or pool console diagnostic commands. The Development log recorded no trace startup and loaded the packaged default `/Engine/Maps/Templates/OpenWorld`. Pool counters remained enabled. These runs record elapsed timing and process-wide resident memory.

The staged `ActivationPlan.cpp` used for both packages has SHA-256 `eff8a8dade803ea22dff986759feafaa1b098988a2b70038ce580a9f0b649e3a`. It includes the raw collision-mode gating fix. Values are p95 game-thread elapsed microseconds per actor from 128 group samples per cell.

| Configuration | Actor | Native spawn/destroy | Warm acquire/release | Cold prewarm |
| --- | --- | ---: | ---: | ---: |
| Development | `ATargetPoint` | 10.041 | 1.033 | 8.675 |
| Development | `ATriggerBox` | 17.773 | 10.581 | 15.136 |
| Shipping | `ATargetPoint` | 10.239 | 0.766 | 6.164 |
| Shipping | `ATriggerBox` | 15.320 | 6.364 | 12.297 |

- Development [raw samples](Results/Win64-Development/samples.csv) and [run metadata](Results/Win64-Development/metadata.json).
- Shipping [raw samples](Results/Win64-Shipping/samples.csv) and [run metadata](Results/Win64-Shipping/metadata.json).

### Earlier snapshot

The earlier UE 5.7.4 package used the same workload matrix before the raw collision-mode fix. Its command omitted `-notraceserver`. It produced these p95 values, in the same units. The native control also varied between runs, so these two snapshots describe observed costs on this host.

| Configuration | Actor | Native spawn/destroy | Warm acquire/release | Cold prewarm |
| --- | --- | ---: | ---: | ---: |
| Development | `ATargetPoint` | 10.127 | 0.897 | 8.448 |
| Development | `ATriggerBox` | 20.155 | 5.317 | 17.219 |
| Shipping | `ATargetPoint` | 7.092 | 0.745 | 5.892 |
| Shipping | `ATriggerBox` | 14.189 | 3.359 | 12.459 |

## Sustained occupancy and process memory

Use the packaged Development executable and the same NullRHI, sound, and trace options as the lifecycle benchmark. Run each case in a fresh process. This loop alternates which mode runs first between seeds.

```powershell
$OutputRoot = Join-Path ([System.IO.Path]::GetTempPath()) 'ActorPoolBench-Occupancy'
foreach ($Seed in @(5489, 10937)) {
    $Modes = if ($Seed -eq 5489) { @('native', 'warm') } else { @('warm', 'native') }
    foreach ($Actor in @('target', 'trigger')) {
        foreach ($Percent in @(10, 50, 90, 100)) {
            foreach ($Mode in $Modes) {
                $Out = Join-Path $OutputRoot "$Actor-$Percent-$Seed-$Mode"
                $Options = @('-Unattended', '-NullRHI', '-NoSound', '-NoSplash',
                    '-notraceserver', '-ActorPoolOccupancyBenchmark',
                    "-ActorPoolOccupancyActor=$Actor", "-ActorPoolOccupancyMode=$Mode",
                    "-ActorPoolOccupancyPercent=$Percent", "-ActorPoolOccupancySeed=$Seed",
                    ('-ActorPoolOccupancyOut="{0}"' -f $Out))
                $Run = Start-Process -FilePath $DevelopmentExecutable -ArgumentList $Options `
                    -WindowStyle Hidden -Wait -PassThru
                if ($Run.ExitCode -ne 0) { throw "Occupancy run failed ($($Run.ExitCode))" }
                $Metadata = Get-Content -Raw (Join-Path $Out 'metadata.json') | ConvertFrom-Json
                if (!$Metadata.success) { throw "Occupancy report failed" }
            }
        }
    }
}
```

Set `$DevelopmentExecutable` to the actual packaged binary under `ActorPoolHost/Binaries/Win64`. The two modes hold the same population, rounded down to 51, 256, 460, or 512 active actors. The warm mode prewarms 512 actors. Each frame exchanges eight selected actors using the same deterministic slot rotation and transforms. Both modes release or destroy the batch before reacquiring or spawning replacements, including at full occupancy. Each process produces 240 measured frames and 1,920 exchanges.

- `frames.csv` records exchange wall time and the following world-tick interval, which includes GC and the rest of the frame. Every 60th measured frame requests a full GC in both modes. Keep these frames in the frame percentile distribution and use the explicit marker to inspect their cost. `metadata.json` records completed frames and exchanges along with the actor class, mode, configuration, seed, and machine.
- `memory.csv` snapshots post-GC process working set and private commit at baseline, steady, and released checkpoints. The warm mode also records a post-trim checkpoint with zero live actors. The report includes actual active and free actors and the pool's metadata estimate. The process counters include engine caches and allocator retention. Treat deltas as whole-process observations.
- NullRHI isolates the headless game workload. These samples cover the selected lightweight actors under sustained occupancy with scheduled GC. Rendered frame pacing, replication, and physics-heavy gameplay require separate measurements.

### Win64 occupancy reference

UE 5.7.4 changelist 51494982, Win64 Development, Ryzen 9 9950X3D, Windows 10.0.26300, NullRHI, packaged default `/Engine/Maps/Templates/OpenWorld`, trace capture and sound off. The two-seed matrix completed 32 processes, 7,680 frames, 61,440 exchanges, and 128 scheduled full GCs. No other collections were observed during sampled frames. Reported percentiles use nearest rank across 480 frames per actor, occupancy, and mode.

| Actor | Native frame p99 across occupancies | Warm frame p99 across occupancies |
| --- | ---: | ---: |
| `ATargetPoint` | 2.466–3.692 ms | 1.521–1.707 ms |
| `ATriggerBox` | 3.053–4.391 ms | 1.836–2.754 ms |

Warm cases held 512 live actors through the measured steady and released checkpoints. After trim, their live actor counts reached zero and the pool's metadata estimate remained 143,776 bytes. Process private commit remained above baseline on this run. [Frame percentiles](Results/Win64-Development-Occupancy/summary.csv), [per-seed footprint checkpoints](Results/Win64-Development-Occupancy/footprints.csv).

## Rendered occupancy

The same occupancy runner accepts `-ActorPoolOccupancyActor=mesh` for the packaged stock Engine cube. Each actor has one movable static mesh component with collision and overlaps disabled. A fixed camera and one movable directional light render the entire 512-slot grid. This workload has no actor tick, physics, replication, particles, or project assets.

Package the companion using the build procedure above. Pass `/Engine/Maps/Entry` as the first game argument to select the cooked empty map explicitly. Use the same mode, occupancy, and seed matrix as the sustained occupancy run. Replace the actor choice with `mesh` and replace `-NullRHI` with `-d3d12 -RenderOffscreen -Windowed -ResX=1280 -ResY=720 -ForceRes -NoVSync` on Win64. Keep rendered output in a separate directory. Offscreen mode runs the renderer on the selected GPU without using display presentation as a timing signal.

A rendered case waits 30 frames before each viewport readback and saves `baseline.png` before creating actors and `active.png` with the full active population. The run requires a live RHI, cooked cube asset, stable viewport size, and a visible change in the captured viewport. The readbacks sit outside the measured frame window. Inspect the screenshots along with `metadata.json`, which records actual GPU, RHI, resolution, and lit-pixel counts.

The lifecycle and frame-wall columns use the occupancy harness's existing timers. Added game-thread, render-thread, and GPU-busy columns use the same raw engine counters as the engine unit stats. These are sampled at the next world tick. Render and GPU work can lag the game thread, so use each counter as a distribution over the run. A zero GPU value indicates an unavailable timing sample. This reference represents visible stock geometry in an offscreen packaged game. It does not measure display presentation, production assets, or rendered network play.

### Win64 rendered occupancy reference

UE 5.7.4 changelist 51494982, Win64 Development packaged game, Ryzen 9 9950X3D, Windows build 26300, NVIDIA GeForce RTX 5080 driver 621.47, D3D12 with feature level SM5. The game used the cooked Entry map and an actual 1280×720 offscreen viewport. Each mode used two seeds at each occupancy with 51, 256, 460, or 512 active actors.

The 16 fresh processes completed 3,840 frames, 30,720 actor exchanges, and 64 scheduled full GCs. No other collections were observed during sampled frames. All 3,840 GPU samples were nonzero. The 100% warm reference image contained the full 32×16 cube grid. That capture had 634,406 lit pixels with 226 in its matching baseline. Per-cell percentiles use nearest rank over 480 frames.

| Metric across occupancies | Native | Warm |
| --- | ---: | ---: |
| Exchange wall time p95 | 0.318–0.452 ms | 0.062–0.075 ms |
| Whole-frame interval p50 | 1.934–2.069 ms | 1.963–2.129 ms |
| Whole-frame interval p99 | 4.640–5.989 ms | 2.932–4.248 ms |
| GPU busy p95 | 1.127–1.251 ms | 1.062–1.264 ms |

Pooled actor exchange and sampled frame-tail intervals were lower in these cases. Median whole-frame pacing and GPU busy time were close across modes. The frame intervals include scheduled GC and normal workload beyond the timed exchange. [Rendered occupancy percentiles and capture checks](Results/Win64-Development-Rendered-Occupancy/summary.csv).

## Diagnostics allocation probe

Use an engine with Memory Trace and CPU Profiler Trace enabled. On Win64, the Development Editor target provides both. Build and retain a temporary fixture with `-Companion ActorPoolBenchmarks -SkipAutomation -KeepFixture`. Launch both passes in game mode through the same fixture.

```powershell
$Editor = Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
$Common = @($FixtureProject, '/Engine/Maps/Entry', '-game', '-Unattended',
    '-NoP4', '-NullRHI', '-NoSound', '-NoSplash', '-notraceserver')
$Trace = Join-Path $ProbeDirectory 'allocations.utrace'
$Probe = Join-Path $ProbeDirectory 'probe.json'
$Analysis = Join-Path $ProbeDirectory 'analysis.json'

& $Editor @Common -ActorPoolDiagnosticsProbe -trace=memalloc,callstack,module `
    "-tracefile=$Trace" "-ActorPoolDiagnosticsReport=$Probe"

& $Editor @Common -ActorPoolDiagnosticsAnalyze "-ActorPoolTraceInput=$Trace" `
    "-ActorPoolDiagnosticsReport=$Probe" "-ActorPoolDiagnosticsAnalysis=$Analysis"
```

Set `$EngineRoot` to the Unreal installation directory, `$FixtureProject` to the retained `.uproject`, and `$ProbeDirectory` to an existing output directory. Both commands must exit with code zero, with `passed: true` in the analysis report. Capture and analysis run in separate processes. The `.utrace` can exceed 200 MiB.

Each measurement window runs 256 acquire/resolve/release/stale-resolve iterations on a single prewarmed `ATargetPoint`, followed by one pool scheduler tick. Both modes verify actor identity, lease state, pool counters, and pool invariants. CPU tracing starts disabled, then enables for the control. CSV capture stays off. Four malloc/free canaries bound the measurement windows. The analyzer checks their address, size, order, and common thread and counts live and freed allocation events between each pair.

UE 5.7.4 Win64 Development Editor with NullRHI found all four canaries among 10,997,656 allocation events, observed zero game-thread allocation events in each measured window, and passed both modes' semantics checks. The measured scope is warmed game-thread runtime for this actor and workload. Startup, cold creation, other threads, and active CSV capture are outside that measurement.
