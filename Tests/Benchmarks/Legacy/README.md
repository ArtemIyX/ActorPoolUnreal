# ActorPool 1.x lifecycle baseline

Baseline source is pinned to `f74efd1fcde7d982ae86de53cb996dc5e71743d3`. The runner checks it out into a temporary detached Grit worktree, copies the legacy plugin, and stages the uncooked benchmark module in that copy. The source checkout is removed after verification. The build, headless editor log, and automation report remain in the temporary output directory.

```powershell
& ./Tests/Benchmarks/Legacy/Run-LegacyActorPoolBenchmark.ps1 -EngineRoot 'C:/UE/UE_5.7'
```

By default the raw CSV is written to the run directory. Pass `-Csv <path>` to retain a run at another location. Pass `-GritPath <path>` if Grit is outside the process search path. The default output root uses a short directory name to keep UBT action paths within the Win64 path limit.

## Workload and comparison

- Native and warm paths each warm up 64 operations. Timed work alternates native-first and pool-first across eight repeats of 16 groups of 64 operations. Every group reports microseconds per operation.
- Warm pooling starts with one prewarmed actor and performs sequential acquire, transform, release. The native control creates and destroys the same actor class used by the legacy pool.
- Cold prewarm retains eight batches of 32 physical actors. Legacy manager construction occurs outside the timed interval, matching how the 2.0 benchmark excludes registry creation. Legacy initialization includes dynamic array growth. The 2.0 benchmark reserves cold-slot metadata before timing.
- The legacy fixture subclasses `ATargetPoint` to implement the required `IPoolable` events. Its hooks manage visibility and collision while the actor remains inert. The 2.0 workload uses bare `ATargetPoint` and its cached lifecycle adapter. The 1.x manager dispatches activation before the caller applies placement and accepts release by actor pointer. The 2.0 path validates placement and requires a lease. Both runs use the same transform grid and keep the actor class free of overlap reactions.
- These samples measure single-threaded lifecycle work from a standalone headless Editor process without rendering, network traffic, or a timed world tick. They cannot establish production frame-percentile, GC, network, or memory behavior.

## Retained run

`LegacyActorLifecycle.csv` contains 264 samples from Win64 Development Editor with Unreal Engine 5.7.4 CL 51494982, MSVC 14.52.37032, Windows 11 Pro build 26300, and an AMD Ryzen 9 9950X3D. The timings are microseconds per operation. The p50 statistic uses the upper middle sample to match the 2.0 fixture. The p95 is nearest rank.

| Path | Samples | p50 | p95 | Max |
|---|---:|---:|---:|---:|
| Native spawn/destroy | 128 | 58.06406 | 83.75000 | 130.77031 |
| Legacy warm acquire/release | 128 | 2.33594 | 3.24687 | 3.59062 |
| Legacy cold prewarm | 8 | 40.00312 | 89.20938 | 89.20938 |

Run `Tests/Scripts/Verify-ActorPool.ps1 -EngineRoot <path> -Filter PerfPooling.EquivalentActorLifecycle` for current 2.0 measurements in the same fixture environment.
