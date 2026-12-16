# Headless verification

From the plugin root, point the runner at a licensed Unreal Engine 5.7 installation.

```powershell
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7'
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7' -Filter ActorPool.Unit
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7' -Companion ActorPoolNet -Filter ActorPool.Net
.\Tests\Scripts\Verify-ActorPool.ps1 -EngineRoot 'C:\Epic Games\UE_5.7' -Package
```

The runner creates a minimal C++ host under a unique temporary directory, copies the current plugin source into it, builds Win64 Development Editor, and runs editor automation under NullRHI. It fails on build or editor errors, a missing report, zero executed tests, or any failed, incomplete, or unrun tests. The default and unit filters require `ActorPool.Unit.Smoke` to appear. The timed editor process is stopped if the report cannot complete within the configured watchdog. The generated host is removed after the run. The printed output path retains the build log, editor log, report, and requested package archives.

Pass `-NoUnity` to compile the editor target, and any requested package targets, with UBT's `-DisableUnity`. Pass `-Project` and an optional `-EditorTarget` to test an existing host in place. Pass `-PluginSource` to build an older plugin checkout in the temporary host. Use `-SkipAutomation` only for intentional build-only runs, such as a legacy checkout without automation. Optional companion plugins are staged separately from `Extras`. For a multi-companion Win64 run, use a short `-OutputRoot` if UBT rejects a generated response-file path longer than 260 characters. A separate-process test driver can use `-KeepFixture` to take ownership of the temporary host for that run and remove it after the driver exits.

Run the editor-only timing fixture with `-Filter PerfPooling.EquivalentActorLifecycle`. It alternates native spawn/destroy and warm acquire/release on the same actor class and transform sequence. Eight repeats each contain sixteen timed batches of 64 operations. A separate 32-actor cold prewarm sample uses reserved metadata each repeat. Search the retained editor log or automation report for `ActorPoolBenchmarkSample` and `ActorPoolBenchmarkSummary`. The [reference sample](../Benchmarks/UE57-Win64-DevelopmentEditor-NullRHI.csv) was captured on UE 5.7.4 CL 51494982, Win64 MSVC 14.52.37032, and Windows SDK 10.0.26100.0 on December 16, 2026. The output is elapsed game-thread microbenchmark time in Development Editor with NullRHI, so it does not measure rendered frame performance or full gameplay workloads.

Run burst, external destruction, GC, trim, and world replacement together with `-Filter StressPooling.BurstReuse`. The default is three seconds. Use `-StressSeconds 1800 -EditorTimeoutSeconds 2000` for the 30-minute soak gate. The report records operations, world replacements, GC cycles, and process-wide physical memory endpoints. This fixture uses isolated world replacement. Streaming and seamless travel require their own scenario.

Package mode builds, cooks, and stages Win64 Development and Shipping against the Engine Entry map. It checks game receipts and packaged files for the uncooked test module. Add `-VerifyExamples` to explicitly cook the optional examples in the temporary host. The Development package then loads the saved Local and ServerOnly profiles and exercises the pooled Blueprint's acquire and release hooks. Cook and packaging require the appropriate platform toolchain.

Use `-Package -VerifyWorldTransitions -NoUnity -SkipAutomation` for the cooked world-transition gate. The temporary editor host generates three blank fixture maps. The packaged Development game streams one out with an active level-scoped lease, keeps a persistent lease alive through the unload, then performs seamless server travel. It verifies the old lease is rejected in the destination and successfully leases there. The run retains map-generation and packaged-world-transition logs.
