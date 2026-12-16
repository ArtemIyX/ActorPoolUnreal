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
    -Unattended -NullRHI -NoSound -NoSplash -ActorPoolBenchmark `
    -ActorPoolBenchmarkActors=64 -ActorPoolBenchmarkGroups=16 `
    -ActorPoolBenchmarkRepetitions=8 -ActorPoolBenchmarkSeed=5489 `
    "-ActorPoolBenchmarkOut=$ActorPoolBenchmarkOut"
```

Keep distinct output directories for configurations and repeat runs. Defaults are 64 concurrent actors, 16 sample groups per mode, eight repetitions, and seed 5489. The accepted bounds are 1–256 actors, 1–128 groups, and 1–32 repetitions. Use a clean, idle standalone process and retain the engine build log, repository revision, invocation, and report files. Run with the same renderer, sound, and rate-limiting options before comparing results.

## Workload and reports

- Each measured group acquires or spawns all actors before releasing or destroying them. Native and warm groups use the same actor class and seeded transforms and verify actual placement. `ATargetPoint` exercises a minimal actor and `ATriggerBox` adds a primitive overlap component on the empty Entry map. Warm pools are fully loaded before timing. Native and warm order alternates by repetition.
- Cold groups time prewarm of an empty, metadata-reserved pool using explicit loading-budget override. This counts physical actor creation and inactive setup at the pool's spawn anchor. Placement and release use the warm comparison. Cold trim completes before the next sample and is outside the operation timer.
- `samples.csv` contains one row per measured group, with elapsed wall time on the game thread, wall interval until the next world tick, and GC events over that interval. Divide game-thread elapsed milliseconds by actors per group for amortized cost. Summarize percentiles across groups per actor class and mode, retaining raw repetitions and order.
- `metadata.json` records success, engine and build configuration, hardware, workload controls, expected report size through actual sample count, and process resident memory before and after the matrix. An exit code of zero and `success: true` together indicate a completed run. The default matrix has 768 rows and 49,152 actor operations.
- The next-tick interval includes normal engine work and process scheduling. The runner does not force GC between samples. Actor and platform details affect both GC and rendering. NullRHI results do not measure rendered, physics-heavy, AI, streaming, or replicated workloads.

## Retained Win64 reference runs

UE 5.7.4 Development and Shipping packages on a Ryzen 9 9950X3D, Windows 10.0.26300, NullRHI and sound disabled. Each default 64-actor, 16-group, eight-repetition matrix produced 768 rows. No GC completed during the sampled frame intervals. Values below are p95 game-thread elapsed microseconds per actor, derived from 128 group samples in each cell.

| Configuration | Actor | Native spawn/destroy | Warm acquire/release | Cold prewarm |
| --- | --- | ---: | ---: | ---: |
| Development | `ATargetPoint` | 10.127 | 0.897 | 8.448 |
| Development | `ATriggerBox` | 20.155 | 5.317 | 17.219 |
| Shipping | `ATargetPoint` | 7.092 | 0.745 | 5.892 |
| Shipping | `ATriggerBox` | 14.189 | 3.359 | 12.459 |

- Development [raw samples](Results/Win64-Development/samples.csv) and [run metadata](Results/Win64-Development/metadata.json).
- Shipping [raw samples](Results/Win64-Shipping/samples.csv) and [run metadata](Results/Win64-Shipping/metadata.json).
