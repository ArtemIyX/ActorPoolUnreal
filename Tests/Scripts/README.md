# Headless verification

From the plugin root, point the runner at a licensed Unreal Engine 5.7 installation.

```powershell
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7'
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7' -Filter ActorPool.Unit
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7' -Companion ActorPoolNet -Filter ActorPool.Net
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7' -Package
```

The runner creates a minimal C++ host under a unique temporary directory, copies the current plugin source into it, builds Win64 Development Editor, and runs editor automation under NullRHI. It fails on build or editor errors, a missing report, zero executed tests, or any failed, incomplete, or unrun tests. The default and unit filters require `ActorPool.Unit.Smoke` to appear. The timed editor process is stopped if the report cannot complete within the configured watchdog. The generated host is removed after the run. The printed output path retains the build log, editor log, report, and requested package archives.

Pass `-Project` and an optional `-EditorTarget` to test an existing host in place. Pass `-PluginSource` to build an older plugin checkout in the temporary host. Use `-SkipAutomation` only for intentional build-only runs, such as a legacy checkout without automation. Optional companion plugins are staged separately from `Extras`. A separate-process test driver can use `-KeepFixture` to take ownership of the temporary host for that run and remove it after the driver exits.

Run the editor-only timing fixture with `-Filter PerfPooling.EquivalentActorLifecycle`. It alternates native spawn/destroy and warm acquire/release on the same actor class and transform sequence. Eight repeats each contain sixteen timed batches of 64 operations. A separate 32-actor cold prewarm sample uses reserved metadata each repeat. Search the retained editor log or automation report for `ActorPoolBenchmarkSample` and `ActorPoolBenchmarkSummary`. The output is elapsed game-thread microbenchmark time in Development Editor with NullRHI, so it does not measure rendered frame performance or full gameplay workloads.

Package mode builds, cooks, and stages Win64 Development and Shipping against the Engine Entry map. It checks game receipts and packaged files for the uncooked test module. Cook and packaging also require the appropriate platform toolchain.
