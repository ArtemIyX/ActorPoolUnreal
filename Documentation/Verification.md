# ActorPool 2.0 preview verification

The Win64 runs used Unreal Engine 5.7.4 CL 51494982, Visual Studio 2026 x64 MSVC 19.52, and Windows SDK 10.0.26100.0. Evidence paths are relative to the runner machine's temporary directory. Reproduce the runs with the [headless verification commands](../Tests/Scripts/README.md).

## Build and correctness evidence

| Check | Result | Evidence |
| --- | --- | --- |
| 1.x baseline at `f74efd1` | Win64 Development Editor build passed in an isolated temporary host. | `ActorPoolVerification/75a5f2c6d3774786b05476d22dede385/build.log` |
| Portable C++20 with MSVC | CTest Debug 4/4, Release 4/4. Suites cover storage and its 100-seed model, recycler, scheduler/inbox and prewarm tickets. | `ActorPoolPortableFinal-674128/Testing/Temporary/LastTest.log` |
| 2.0 runtime editor and automation | Win64 Development Editor build and 28/28 headless tests passed with zero automation warnings and failures. The tests include saved example reload, cancel-before-enable, provider drain, level removal, preview-world exclusion, pause and time dilation, and profile GC retention. | `ActorPoolClockGcRun/e660a9ff0ef34f2e964825c16e62294f/{build.log,automation/index.json}` |
| Win64 cooked Development and Shipping | Build, cook, stage and archive passed on the 17-test runtime snapshot. Game receipts and staged files exclude `ActorPoolTests`. The Development package mounted ActorPool and exited cleanly from a NullRHI smoke launch. | `ActorPoolReleaseCoreFinal/4e8489a611944ea3a86ecf1797aad9c5/{receipts-Development,receipts-Shipping,packaged-development.log}` |
| Optional inspector Slate and PIE | `InspectorSlate.PIEWorldSelection` passed in a non-unity D3D11 editor on an isolated Windows desktop. The normal registered tab handled keyboard selection of a live PIE world, showed its registered pool, and cleared selection and rows after PIE ended. NullRHI framework discovery still listed the headless inspector test and omitted the render-only test. | `APSln/53d822cde2594d42bc27032ec374cef9/{native2-slate-automation/index.json,nullrhi-list.log}` |
| Optional editor inspector | Isolated Win64 Development Editor build and 3/3 inspector tests passed. One fixture warned that it began world teardown twice. | `ActorPoolVerification/167e44ae2b414a0893263b08e2c4542d/{build.log,automation/index.json}` |
| Optional network protocol | Isolated Win64 Development Editor build and 3/3 lifetime tests passed for awake adapter behavior, ordering and wire format. | `ActorPoolVerification/5137835da30044adb1eaadb22a2b7bd6/{build.log,automation/index.json}` |
| Optional network in separate processes | Listen and dedicated generic replication passed with two remote clients, 60 ms simulated latency, and 5% packet loss. Verified reuse, stale RPC rejection, non-owner rejection, late join, and relevancy re-entry. | `APNet/e37a7ef762/Listen/server.log`, `APNet/faa8a5e758/Dedicated/server.log` |
| Optional AI path following | Win64 non-unity build and 3/3 tests passed. A transient Recast mesh supported real pawn displacement. Release aborted the active path once while the controller still possessed the pawn and left it idle and motionless. The next lease reused the same pawn and controller, rejected the old handle, and moved on a new path. | `APAI/266fcab948404c6a94cda88050eb4bc7/{ai7/index.json,ai7.log}` |
| Optional AI module | Isolated Win64 Development Editor build and 2/2 headless pawn/controller contract tests passed. | `ActorPoolVerification/910912c69318452788420961cf15fdc2/{ubt-ai-layout.log,automation-ai-layout/index.json}` |
| Win64 combined non-unity | The `ec920e2` snapshot plus the exact PIE restart fixture built separate C++ translation units for core, Net, Editor, Niagara, and AI. All 48 headless tests passed with zero warnings or failures. | `APUEPIE/39a2ad28c0e04632a951da346adb664c/{build.log,automation/index.json}` |
| Win64 combined non-unity at `8c2dbe9` | 54/54 headless tests passed, with zero automation warnings, failures, or skipped tests. The build emitted a non-preferred MSVC warning and two UE engine-header `C4864` warnings. | `APFinalUE/3074fce5bfb44d61966782d24e7d306c/{build.log,automation/index.json,net-input-sha256.txt}` |
| Win64 combined non-unity at `ce6a9e5` | 56/56 headless tests passed, including adapter reset retirement and disabled component tick. Zero automation warnings, failures, or skipped tests. The build emitted a non-preferred MSVC warning and two UE Core `C4864` warnings. | `APCe6UE/8614afdfc8c244e9854214fb63df1881/{build.log,automation/index.json}` |
| Win64 combined non-unity at `aca558b` plus the updated deferred inbox fixture | 59/59 passed with all four companions and zero automation warnings or failures. The updated deferred test reached worker submission before and after world teardown. | `APDeUE/96acc597debe4decb0c25f733d6c81fe/{build.log,automation/index.json}` |
| Win64 combined non-unity at `bd0ee03` plus the generation guard | 60/60 passed with all four companions and zero automation warnings or failures. The opt-in Niagara render test used its separate D3D11 run. | `APGeneration-38kzWz/artifacts/b659344d1b94478abb406adc2ff4ff95/{build.log,automation/index.json}` |
| Cooked editor and test-module exclusion | Win64 non-unity Development and Shipping packages passed with `ActorPoolEditor` enabled in the host. Game receipts, monolithic linker responses, and staged binaries excluded the editor and uncooked modules. The actual linker inputs included the core runtime. | `AGV/570e21ec6d214a98b30640e14f68b1c3/{receipts-Development,receipts-Shipping,packaged-development.log}` |
| Win64 combined non-unity at `866d010` | 61/61 headless tests passed with all four companions and zero automation warnings, failures, or unrun tests. The build emitted two `C4864` warnings in an Unreal Engine header. | `AP66-uKAQJN/run/2d54dc79c3644a63aee550235ec0c7e2/{build.log,editor.log,automation/index.json}` |
| Cooked Win64 package with all five companions | Non-unity Development and Shipping passed with AI, Benchmarks, Editor, Net, and Niagara enabled. Both game receipts, actual monolithic linker responses, and staged binaries excluded `ActorPoolAITests`, `ActorPoolEditor`, `ActorPoolEditorTests`, `ActorPoolNetTests`, `ActorPoolNiagaraTests`, and `ActorPoolTests`. Development also reached initialization headlessly. | `APF/f5d5b326bdb84b358c80480062ec98ee/{fixture-source.json,receipts-Development,receipts-Shipping,packaged-development.log}` |
| Win64 combined non-unity at `5372311` | 61/61 headless tests passed with all five companions staged. Automation reported zero warnings, failures, or skipped tests. UBT emitted a compiler preference warning and two UE header `C4864` warnings. | `APO/18db4a21c3f9452d998c6b567526a661/{build.log,editor.log,automation/index.json}` |
| Combined cooked verification at `cd2fda3` | All five companions packaged with examples, three cooked travel cycles, and the Shipping handle probe enabled in one non-unity run. Development verified the saved Blueprint examples and 192 matched burst acquisitions and releases. Shipping produced the nonce-bound malformed-handle result. Both game binaries excluded the six descriptor-selected editor and test modules. | `APC/3b303a65b8fc4e06b7af0306a3231154` |
| Cooked Blueprint examples | Win64 non-unity Development and Shipping build, cook, stage, and archive passed. Both excluded the test module. A packaged Development game loaded both profiles and verified Blueprint activation and reset. The Shipping cook produced all three sample packages. | `APC3/b06eedb97e6c4977b3c371dc5807ce43/{packaged-examples.log,cooked-sample-files.txt}` |
| Cooked Shipping handle probe | Win64 non-unity Development and Shipping build, cook, stage, and archive passed. Development mounted ActorPool, and both packages passed the receipt and staged-file checks. The Shipping game exited 0 after writing the run-specific T39 marker. | `APT39Final/5e6830484c8a4f90bcc52b73b7c91dc0/{packaged-shipping-handles.txt,packaged-development.log,receipts-Development,receipts-Shipping}` |
| 30-minute soak | A detached headless run passed with 209,709 iterations, 3,355,368 acquisitions, 18,826 external destructions, 2,621 world replacements, and 5,242 explicit GC cycles. This soak used the earlier verified core snapshot and transient world replacement. | `ActorPoolStress30MinFinal/7be4a549ee374badb2f28bd7c458b3f8/automation/index.json` |
| 60-second soak at `866d010` | The same non-unity host passed with 7,024 iterations, 112,384 acquisitions, 631 external destructions, 87 transient world replacements, and 175 explicit GC cycles. | `AP66-uKAQJN/run/2d54dc79c3644a63aee550235ec0c7e2/{soak.log,soak/index.json}` |
| Cooked travel soak smoke | The Win64 non-unity packaged probe retained its original one-shot travel behavior. The repeated route passed 190 streamed unload and seamless travel cycles over 2.003 seconds, with 191 world epochs, 190 collections, and 12,160 matched acquisitions and releases. | `AP4C/5c768a334375404aa1af1b7895bb1ad2/{packaged-world-soak.txt,packaged-world-legacy.log}` |
| Short soak | Five seconds of churn passed with 9,336 acquisitions, 52 external destructions, 7 world replacements, and 14 explicit GC cycles. | `ActorPoolStressSmokeRetry/a723fcf91efa418f834ae0952b1603ce/automation/index.json` |
| Optional Niagara rendered reuse | Win64 non-unity build and 3/3 tests passed with D3D11 offscreen on an RTX 5080. UE's CPU `SimpleExplosion` completed naturally, restarted at a younger age on the same actor, produced visible pixels in both leases, rejected the stale lease, and returned to a blank capture after early release. The NullRHI run exercised the two contracts and skipped the opt-in render check. | `APNFX/a05ec58bba8d4cbebeb2e2a882e64f3c/{rendered5/index.json,rendered5.log,nullrhi/index.json}` |
| Optional Niagara module | Isolated Win64 Development Editor build passed and 2/2 headless tests passed. | `ActorPoolVerification/047a43c4709243b28c5bfc9b1d32c819/{ubt-niagara-final.log,automation-niagara/index.json}` |

The Unreal harness generates its project in a temporary directory. Unit fixtures use transient worlds and self-contained test data. The core Development package smoke verifies startup and module mounting. The benchmark companion separately exercises packaged Development and Shipping actor lifecycles.

| Design case | Fixture or run | Scope |
| --- | --- | --- |
| T01–T03 | `World.LeaseReuse` | Identical registration returns its original ID. Two profiles of the same class have independent IDs and capacity. Warm reuse keeps the actor, issues a new lease, and rejects release with the previous generation. |
| T05 | Portable `TestPagesAndGenerations` | Reclaim and rebuild a tail page. Its replacement lease receives a greater generation and remains active after the old handle is rejected. |
| T06 | `Capacity.DrainAndTrim` | Completing a drain removes the registration. Registering the same definition again issues a different pool ID. |
| T01, T06, T07 | `Identity.RegistrationLimit`, `Contract.BlueprintPersistence` | A drained registration leaves its ID consumed at the lifetime cap. Idempotent registration still succeeds. The same numeric lease in a new world epoch remains isolated, and persistent and SaveGame archives cannot restore a live Blueprint token. The core-only non-unity run passed 44/44 (`APIdentity/2e8c3694be364d778763abb0aa7659fb`). |
| T07 | Cooked seamless travel | A packaged Development game reaches `PostSeamlessTravel` after server travel. The destination rejects the previous lease as `WrongWorld` and issues and releases a lease under a different world epoch. See `APTravel2/e88d00268ae24341a701651f5a0900c8/packaged-world-transitions.log`. |
| T08, T12 | `AdmissionSafety.InvalidInput`, `AdmissionSafety.FreeDestruction` | Invalid class, transform, and foreign owner return structured errors without a reservation. Destroying a free actor clears its membership and charge, and a replacement uses the recovered capacity with a different lease. Both passed at `APAdmit/4ddb78f09d234211a32435f89d71fe54/automation/index.json`. |
| T09 | `World.LeaseReuse`, `Scheduling.BatchBudget` | A full Reject pool returns `CapacityExhausted` and leaves another profile's free actor alone. Expand consumes the available creation budget and reports `BudgetExhausted` for the next cold acquire. |
| T10, T11 | `Scheduling.RecyclePolicies`, portable `RecycleIndexTests` | The engine reacquires the expected physical victim, revokes its old lease, and preserves the other lease. The portable priority heap covers reprioritization, ties, stale removals, and ordinal ordering. |
| T13, T14 | `World.ExternalInvalidation`, `World.Transactions`, `Lifecycle.AdapterSelfDestruct` | External destruction invalidates an active lease and lets the pool recreate capacity. An actor destroying itself in prepare produces no valid lease. |
| T15 | `SelfReleaseAndProviderDrain` | A self-release requested during prepare skips initialization and enable, runs reset once, and yields no active lease. |
| T16 | `CrossPoolReentrancy` | Recursive acquire of a different pool is rejected from the prepare callback. A deferred cold acquire then grows the target from 256 leased slots to a second page while preserving the outer and all earlier target leases. The non-unity test passed at `APR16/8d37b9585d2744fd8f98ccb386290de6/automation/index.json`. |
| T17 | `Birth.FinishSpawningFailure` | Self-destruction from BeginPlay fails deferred creation, clears the reservation, and lets another pool use the sole world slot. |
| T18 | `Lifecycle.AdapterResetFailure` | A failed reset invalidates the lease and retires the physical actor. The replacement uses a new generation. |
| T19 | `Lifecycle.ComponentBaseline` | Removing a cached component causes stable-plan acquisition to fail safely. |
| T20 | `DynamicComponentPlan` | Adding and replacing runtime components invalidates the plan. Recompilation preserves existing baselines, gates inactive collision, and restores the current components on reuse. A UE owner-level collision override previously masked the raw body-mode write. The corrected Win64 non-unity core run passed 37 tests with zero warnings at `ActorPoolDynamicRun/17c9986811e34ef899ecf06729359b7c/automation/index.json`. |
| T21 | `Lifecycle.ComponentBaseline`, `Lifecycle.DisabledComponentTick` | An initially disabled actor tick stays disabled. A tick-capable Blueprint component authored with tick disabled returns to that baseline after the initializer enables it. The T18 and T21 run passed all 14 lifecycle tests (`APL1821/03ce2d566e114758a4ddbe3b413ce85e`). |
| T22 | `OverlapCallbacks` | Actual overlap callbacks observe the committed lease on enable and an invalidated lease on disable. Warm reuse at the same transform emits a new begin callback with a new generation. The Win64 non-unity run passed at `APOverlap/83972c97f43e4210b3d8a46fa67e6f6b/automation/index.json`. |
| T23 | `LeaseVelocityAndFence`, `UnmanagedSimulationRejected` | A real Chaos body stops simulating and colliding before a managed readiness fence and reuses the same actor with cleared linear and angular velocity. SafeBasic rejects the unmanaged simulating actor. Both focused tests passed. |
| T24 | `MovementReuse` | Native projectile movement ticks on the first lease, clears its updated component on engine stop, and rebinds the component and new velocity on reuse. A second native component tick advances it in the new direction, and release clears moving velocity. The focused result passed at `APMov/86a9748759da477092972fb8a73227bd/automation-retry/index.json`. |
| T25 | `Lifecycle.LeaseTimers` | Release clears owned timers. An old lease cannot install work or remove timers from the next lease. |
| T26 | `Scheduling.IndexedExpiry` | Updating and canceling a deadline supersedes earlier entries. Expiry returns the actor for reuse, and the previous generation cannot schedule another deadline. |
| T27 | `PauseAndDilation` | Real-time expiry proceeds on a paused world tick. Game-time expiry follows the resumed world clock and time dilation. |
| T28 | `Scheduler.DeferredInbox` | A capacity-one endpoint rejects a second command as full. Canceling a queued command yields a canceled completion without issuing a lease. |
| T29 | Portable `InboxConcurrentClose`, `Scheduler.DeferredInbox` | Eight producers race endpoint close in the portable test. In the engine fixture, a worker sees the endpoint full while its world is live and closed across actual teardown. The queued command completes as canceled and owns no lease. See portable ThreadSanitizer evidence below. |
| T04, T30 | `Scheduling.BatchBudget` | A release batch reports separate invalid, released, and duplicate results. Counts show exactly one release. The non-unity run for the updated reuse and batch fixtures passed 36/36 engine tests (`APWorldUE/037d11e9dfbe43af8207619aa55a3700`). |
| T31 | `Capacity.DrainAndTrim`, `Capacity.ShrinkLiveQuota` | Idle trim respects the minimum. Quota reduction preserves both active leases, and returning excess capacity converges to the new limit. |
| Phase 3.1 | `Capacity.AdaptiveRetention` | A warm acquire schedules growth from one live actor to an active lease plus three free actors. Trim retains the free target, preserves an outstanding lease, and stops ticking after retention settles. The focused non-unity run passed (`APAdUE/6948895e26e3458fb76d025e3ccd3e98`). |
| T32 | Portable `TestAdmissionAcrossManyPools` | Eight slot stores share a cap of three. All reject while the cap includes a retiring actor. Confirming removal makes exactly one reservation available to another pool. Debug and Release each passed 4/4 CTest suites (`APT32-6e2dba2da39a420f9762f15d0b66eb8e/{Debug,Release}.xml`). |
| T33 | `StreamedLevelRemoval` | Engine visibility transitions invalidate tracked actors in an in-memory level. The packaged Development probe also leases an actor physically in a cooked streamed sublevel, unloads it, and verifies that the scoped lease is invalidated while the persistent lease survives. |
| T34 | `World.ProfileRetentionGc` | Explicit GC retains the registered profile and the active actor while the pool drains. The released profile becomes collectable after the final lease retires. |
| T35 | `BlueprintOnlyLifecycle`, `Examples.LoadAndReuse` | Blueprint event dispatch works in the generated fixture and after reloading the saved Blueprint and its Local and ServerOnly profiles. The saved actor resets and reuses, and the old lease stays invalid. |
| T36 | `Birth.ManagedTimer` | An actor starts a world timer in BeginPlay. The managed boot reset clears it before lease publication, and a world tick dispatches no birth callbacks. Both birth cases passed at `APBirth/2594fa5edb12461784d7ddae5e1505fb/automation/index.json`. |
| T37 | `SelfReleaseAndProviderDrain`, `PIEProviderRestart` | Live plans retain the provider and refuse unregistration. Two real editor PIE sessions verified that the module denies dynamic reload, PIE teardown drops the provider reference, and restart creates a new epoch that rejects the old lease. The non-unity test passed at `APPIE/723a15accf424a919a9105fe8e998db6/automation/index.json`. |
| T38 | Portable `TestExhaustionAndReservedAllocations` | Inject a generation one step below the maximum. The last lease still resolves after the next acquire rejects without returning a handle. The subsystem checks exhaustion before cold creation, adaptive demand, or forced recycling. Portable Debug and Release passed 4/4 each (`APGenWrapdb7211fc`). |
| T38 world epoch | Checked allocator compile-time assertions | The allocator used by subsystem initialization starts at one, issues the final valid epoch once, and returns zero on every subsequent request without changing the exhausted counter. Assertions use local counters. Win64 non-unity build and 45/45 core tests passed (`APEp-QwZXzL/run/1d7cd621b97f488d86e01b335b9f6bf1`). |
| T39 | Cooked Win64 Shipping handle probe | Rejects wrong-world, unknown-pool, out-of-range slot, unset slot, zero-generation, stale-generation, and inactive replay handles. The current lease and pool counts survive each rejection. |
| T40 | Benchmark diagnostics allocation trace | On Win64 Development Editor with NullRHI, four malloc/free canaries delimited 256 warm `ATargetPoint` lease pairs per mode. The game thread recorded zero allocation events with CPU scopes off and zero with CPU scopes on. CSV stayed inactive and lease, tick, and counter checks passed in both modes. Raw trace and report at `ActorPoolVerification/36eec94cdbb14dce9b597bd494d2a474/{t40-final.utrace,analysis-game-final.json,analysis-game-final-missing-canary.json}`. |
| T41 | `StressPooling.BurstReuse` | The earlier 30-minute soak checked slot invariants, observed actor counts independently, and bounded accounted capacity across 5,242 explicit GC cycles and 2,621 transient world replacements. Cooked seamless travel is covered by the separate T07 probe. |
| T42 | `Scheduling.BatchBudget` | The second synchronous cold acquire reports `BudgetExhausted`. Explicitly scheduled prewarm respects the same frame's creation limit. |
| T43 | `Scheduler.DeferredInbox` | An acquire completion can be claimed once. An abandoned completion releases its lease and makes its actor available again. |
| T44 | Portable `ReadyFairness` | A large ready demand yields to a smaller pool. A low-priority trim also advances alongside the growth workload. |
| T45 | `ProfileRetentionGc` | Full GC retains a registered profile through an outstanding draining lease. The profile becomes collectable after drain finishes. |
| T46 | `Capacity.DrainAndTrim` | Begin drain with one active lease and one free spare. The spare is physically destroyed while the held lease still resolves, and returning the held lease completes the drain. The focused non-unity run passed (`APT46/7fd5315694054b94ba1bb9cc74d06492`). |
| T47 | `ActorPoolNet` separate-process world admission | A real dedicated server acquired both Local and ServerOnly leases. All three remote client worlds acquired a Local lease and rejected ServerOnly registration with `UnsupportedMode` and no pool ID. The ServerOnly actor remained absent from the clients. Listen and dedicated passed at 60 ms lag, ±20 ms packet-lag variance, and 5% loss (`APNet/48d33e311f`). |
| T48 | `Blueprint.ClassCompatibility` | An incompatible output class fails before lease creation. A matching class acquires, resolves, and releases through the Blueprint library. |
| T49 | `DestroyRefusal` | Engine destroy refusal leaves the actor non-issuable and charged against both caps. Authoritative removal confirms EndPlay and releases capacity without reviving the lease. The focused run passed at `APD49/fc613a7bdbee40d39b3c938c3e6ecbc5/automation/index.json`. |
| T50 | `WorldTypePolicy` | Game and PIE worlds initialize separate subsystems. Editor-preview world initialization and Blueprint acquire are excluded. |

### Portable sanitizer runs

Win64 MSVC 19.52 passed all four portable CTest suites with AddressSanitizer in RelWithDebInfo. Configure with `-DCMAKE_CXX_FLAGS="/EHsc /fsanitize=address"` and `-DCMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO="/debug /INCREMENTAL:NO"` and run the tests with the matching x64 MSVC AddressSanitizer runtime in PATH. JUnit evidence is at `APASanaebd8d09/{asan.xml,asan-generation-guard.xml,asan-model-trace.xml}`.

Ubuntu 26.04 under WSL2 compiled the same four C++20 fixtures with GCC 15.2 and `-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer`. All four passed. A separate `-fsanitize=thread` build of `SchedulingTests.cpp` passed 100 consecutive executions with `TSAN_OPTIONS=halt_on_error=1`, including the eight-producer inbox close race. The compiler and headers were extracted under a temporary sysroot. Logs are at `/var/tmp/ActorPoolGcc.EoApHNOd/native` in Ubuntu. This qualifies the portable code on that Linux toolchain. The UE Linux target remains a separate build gate.

### Portable reproduction

Run from the plugin root with CMake and Visual Studio installed. Use a fresh output directory for each snapshot.

```powershell
$ActorPoolPortableBuild = Join-Path ([System.IO.Path]::GetTempPath()) "ActorPoolPortable-$([guid]::NewGuid().ToString('N'))"
cmake -S Tests/Native -B $ActorPoolPortableBuild -A x64
cmake --build $ActorPoolPortableBuild --config Debug
ctest --test-dir $ActorPoolPortableBuild -C Debug --output-on-failure
cmake --build $ActorPoolPortableBuild --config Release
ctest --test-dir $ActorPoolPortableBuild -C Release --output-on-failure
```

The measured CTest wall times were 1.34 seconds for Debug and 0.65 seconds for Release. MSBuild emitted its temporary-directory incremental-build warning. Both configurations built in the new output tree.

The storage model runs 100 seeds with 10,000 operations per seed. Run `ActorPoolNativeTests.exe 26` to select an individual seed. If an assertion fails, the test logs the original seed and step, then removes operations until no single remaining operation can be removed while reproducing that assertion. Save the printed numeric rows to a file and run `ActorPoolNativeTests.exe --replay trace.txt` to replay it. An isolated fault reproduced a seed 26 failure with four operations instead of the original 66-operation prefix. Removing any one of the four made it pass. Latest Debug and Release each passed 4/4 (`APTraceff62d578`).

## Benchmarks

The legacy `f74efd1` Development Editor run measured p50/p95 of 58.06/83.75 µs for native spawn/destroy, 2.34/3.25 µs for 1.x warm reuse, and 40.00/89.21 µs for 1.x cold prewarm. The legacy fixture uses the same sampling schedule and transforms with an `IPoolable` TargetPoint subclass. Its implementation order and reserve behavior differ from 2.0. Keep each run's native control with its results when comparing the two sessions. [Reproduction and 264 raw legacy samples](../Tests/Benchmarks/Legacy/README.md)

The native Release run on a Ryzen 9 9950X3D covered 280 trials and 2.8 million warm acquire/release pairs. The instrumented warm loops recorded zero allocations. Trial p95 ranged from 100 to 200 ns per pair. All five 10,000-slot, single-pool, 50% occupancy trials reported 100 ns p95, at approximately the measured timer granularity. This measures native metadata operations. Raw CSV and the summary are under `ActorPoolNativeBenchmark/{samples.csv,summary.csv}`.

The Win64 Development Editor actor benchmark used NullRHI and matched the actor class and transform sequence. Warm and native timings are per-operation means across timed batches. The cold column measures per-actor prewarm cost over eight repeats.

| Path | Samples | p50 µs/op | p95 µs/op | Max µs/op |
| --- | ---: | ---: | ---: | ---: |
| Native spawn and destroy | 128 | 41.69688 | 56.52344 | 60.29063 |
| Warm acquire and release | 128 | 1.29063 | 1.39531 | 1.97187 |
| Cold prewarm | 8 | 35.25312 | 42.83437 | 42.83437 |

The [reference CSV](../Tests/Benchmarks/UE57-Win64-DevelopmentEditor-NullRHI.csv) contains the editor actor samples. Runner output is under `ActorPoolBenchmarkFinalRun/8785bda7a6e84d489736fb3dbace81d8/{editor.log,automation/index.json}`.

The Win64 packaged benchmark companion ran the complete 768-sample matrix in each of Development and Shipping with NullRHI, yielding 49,152 actor operations per configuration. No GC completed during the sampled frame intervals. Values below are p95 game-thread microseconds per actor, derived from 128 timed group samples in each cell.

| Configuration | Actor | Native spawn/destroy | Warm acquire/release | Cold prewarm |
| --- | --- | ---: | ---: | ---: |
| Development | `ATargetPoint` | 10.041 | 1.033 | 8.675 |
| Development | `ATriggerBox` | 17.773 | 10.581 | 15.136 |
| Shipping | `ATargetPoint` | 10.239 | 0.766 | 6.164 |
| Shipping | `ATriggerBox` | 15.320 | 6.364 | 12.297 |

These measurements include the raw collision-mode correction. Warm TriggerBox p95 increased from 5.317 to 10.581 µs in Development and from 3.359 to 6.364 µs in Shipping across these snapshots. The native controls also varied. The corrected package runs used no trace capture. The separate T40 warm-actor probe measured game-thread allocation events with CPU scopes off and on. An isolated Development ABBA experiment reduced TriggerBox warm p95 from 11.628 to 6.514 µs by bypassing an additional filter refresh under the actor gate. The production implementation retains the general component transition because the experiment did not qualify welded, simulated, and custom primitive side effects. See `ActorPoolVerification/38666a54c69e4585826f1611bcc4b23d/comparison.json`.

- Development [raw samples](../Extras/ActorPoolBenchmarks/Results/Win64-Development/samples.csv) and [run metadata](../Extras/ActorPoolBenchmarks/Results/Win64-Development/metadata.json).
- Shipping [raw samples](../Extras/ActorPoolBenchmarks/Results/Win64-Shipping/samples.csv) and [run metadata](../Extras/ActorPoolBenchmarks/Results/Win64-Shipping/metadata.json).

### Sustained occupancy

The cooked Win64 Development occupancy probe ran 32 standalone NullRHI cases across two actor families, four occupancies of a 512-slot pool, native and warm modes, and two seeds. The cases exchanged eight actors per frame over 7,680 measured frames. All 128 scheduled full garbage collections completed. Warm cases checked active and free counts, released their leases, and trimmed to zero live actors.

| Actor | Native frame interval p99 | Warm pooled frame interval p99 |
| --- | ---: | ---: |
| `ATargetPoint` | 2.466–3.692 ms | 1.521–1.707 ms |
| `ATriggerBox` | 3.053–4.391 ms | 1.836–2.754 ms |

Warm trim retained 143,776 estimated bytes of pool metadata. Process private commit stayed above baseline after trim in the measured runs. The benchmark reports process footprint separately from pool metadata. Build and raw captures are at `ActorPoolVerification/0cb04fd24ef04398971115b450261434-direct`. [Frame percentiles](../Extras/ActorPoolBenchmarks/Results/Win64-Development-Occupancy/summary.csv) and [footprint checkpoints](../Extras/ActorPoolBenchmarks/Results/Win64-Development-Occupancy/footprints.csv).

The Win64 Shipping package with the benchmark companion also built, cooked, and staged in non-unity mode. The archived executable completed the warm `ATargetPoint` case at 100% occupancy with seed 5489. It reported 512 active actors, 240 measured frames, 1,920 exchanges, four scheduled GCs, and zero live actors after trim. Shipping evidence is at `AOV/98a0917754b6415c82370d9470431224/occupancy-Shipping-target-100-5489-warm`.

### Rendered occupancy

The packaged Win64 Development game ran 16 additional cases on the cooked Entry map using an RTX 5080, D3D12/SM5, and a 1280×720 offscreen viewport. Each occupied actor rendered a stock movable cube with no physics or actor tick. Camera and lighting were fixed. Readbacks outside the timing window confirmed visible output. The 512-actor warm capture had 634,406 lit pixels compared with 226 in its baseline.

| Metric across occupancies | Native | Warm pooled |
| --- | ---: | ---: |
| Exchange p95 | 0.318–0.452 ms | 0.062–0.075 ms |
| Whole-frame interval p99 | 4.640–5.989 ms | 2.932–4.248 ms |
| GPU busy p95 | 1.127–1.251 ms | 1.062–1.264 ms |

The 3,840 measured frames included 30,720 actor exchanges and 64 scheduled full GCs. Whole-frame intervals include the GC and other frame work. GPU counters measure pipelined work in this offscreen fixture. Raw frames, logs, images, and source fingerprints are under `APRMesh/4552a0f42ac44f8bb5b5dc012e7e1daa`. Earlier NullRHI packages launched without a positional map and used OpenWorld. [Rendered occupancy summary](../Extras/ActorPoolBenchmarks/Results/Win64-Development-Rendered-Occupancy/summary.csv).

The archived Win64 Shipping executable also completed the warm rendered case at 100% occupancy with seed 5489. It rendered 512 active cubes into a D3D12 offscreen capture with 657,416 lit pixels versus 256 in the baseline. Its 240 measured frames covered 1,920 exchanges, four scheduled collections, and zero remaining live actors after trim. Raw output is at `APC/3b303a65b8fc4e06b7af0306a3231154/rendered-Shipping-mesh-100-5489-warm`.

### CPU capture timing

Four runs used the same cooked Win64 Development baseline in off/on/on/off order. Each process used NullRHI, the same seed and workload, and emitted 768 samples with zero completed GC events during sample intervals. The on runs recorded a CPU trace to file. Values are p95 game-thread microseconds per actor.

| Run | Warm TargetPoint | Native TargetPoint | Warm TriggerBox | Native TriggerBox |
| --- | ---: | ---: | ---: | ---: |
| Off A | 0.695 | 9.178 | 9.378 | 16.881 |
| On A | 0.922 | 10.475 | 9.636 | 18.437 |
| On B | 0.894 | 9.941 | 9.714 | 17.655 |
| Off B | 0.770 | 8.641 | 9.070 | 16.711 |

The native controls also shifted when CPU capture was active. These timings describe process-wide capture effects on these workloads. The four raw matrices, logs, and two traces are under `APDiagTiming083/{OffA,OnA,OnB,OffB}`.

## Network verification

These suites used separate UE 5.7 listen and dedicated server processes with two or three remote clients. Evidence directories contain a server log and the individual client logs for each server mode.

| Design case | Observation | Evidence |
| --- | --- | --- |
| N01, N02, N06, N08 | Awake clients converged on rapid reuse, rejected an old RPC, and reconstructed the actor after relevancy loss. The extended run also verified versioned poses and idle trim at 60 ms lag, ±20 ms packet-lag variance, and 5% loss. Every peer logged the simulated packet settings. | `APNet/daf5f5aa22` |
| N03, N07 | Clients observed owner and instigator transfer, rejection of a prior-owner action, and the current incarnation on late join during active and inactive lifetimes. | `APNet/3890f760e5` |
| N04, N05, N14 | The opt-in Dormant Idle adapter delivered inactive state, reached server and client dormancy, and woke the retained replicas on reuse, including rapid reuse. | `APNet/cd4ca4f46c` |
| N09 | Both remote observers received two ordered poses. The server rejected a stale request before it moved the reused actor. Awake and Dormant Idle passed at 60 ms lag and 5% loss. | `APNet/3270cdc71c`, `APNet/1abcd8cf26` |
| N10 | The generic Awake registered subobject example gated a parent-first update, retained subobject identity through reuse, delivered a matching payload to a late joiner, and removed the replica on drain. | `APSubobject/923bde22d0` |
| N12 | The Awake lifetime and versioned pose suite passed with Generic, Iris, and UE 5.7 `BasicReplicationGraph`. Every peer proved the active backend. Each backend passed both server modes at 60 ms lag, ±20 ms packet-lag variance, and 5% loss. Alternate backend runs covered reuse, owner transfer, late join, idle trim, disconnect, and drain. | `APNet/244b812033`, `APNet/f626c563f7`, `APNet/bfab813558` |
| N11, N13 | The server-only actor was absent on both remotes. The server retained its lease after the owner disconnected, then drained and removed the remaining replica. A separate Dormant Idle run trimmed the free replica and kept the active actor's identity and pose. | `APNet/ad4ce07908`, `APNet/babdf1006b` |

### Generic connection cost

Nine real dedicated-mode Development Editor loopback runs compared 16 lifetimes per connection. Each run required 32 matched observation acknowledgements and verified the expected replica or local proxy at every transition. The server measured whole-connection counters, including control RPCs and background connection traffic, and separately timed the game-thread lifecycle operation.

| Mode | Outbound engine bytes per run | Lifecycle p50 / p95 |
| --- | ---: | ---: |
| Native spawn and destroy | 7,583–7,784 | 94.1 / 129.1 µs |
| Awake warm pooling | 9,102 | 21.3 / 31.0 µs |
| ServerOnly with a local proxy control | 7,148–7,262 | 12.9 / 18.2 µs |

Warm pooling retained the hidden replica between uses. ServerOnly had no actor replica, and the control schedule drove its local proxy. The values describe these Generic NullRHI loopback runs. Raw logs and samples are at `ANCost/fb15c7b9818945799e4c02edf6126283/evidence/4b159f73fe`. [Reproduction and counter scope](../Extras/ActorPoolNet/Tests/NetworkCost.md).

## Qualification still required

- **Core T01–T50.** All 50 design cases have evidence rows above. T38 covers the registration cap, lease generation boundary, and checked world epoch allocation. The T40 zero-allocation result covers the warmed `ATargetPoint` path in Development Editor. The cooked timing comparison measures process-wide CPU capture. Wider rendered workloads still need qualification. The 30-minute T41 run covers transient world replacement and explicit GC.
- **Network.** Alternate backend evidence covers the Awake path with the exact Basic Replication Graph setup and Iris default descriptors. Dormant Idle, actor-level relevancy, and the registered subobject example have Generic evidence. N15 applies if the prediction extension ships.
- **Unreal Linux.** The installed UE 5.7.4 Launcher engine rejects `UnrealGame`, `UnrealClient`, and `UnrealServer` for Linux Development before compilation. Client and Server each returned UBT exit code 6 for missing Linux target files. UBT also reported the required SDK `v26_clang-20.1.8-rockylinux8` invalid. The installed Launcher configuration names the Linux Game target only. The official development container was inaccessible with the current credential. A Linux engine with Client and Server targets enabled is required for separate headless build and package qualification. See `APLinuxProbe-evidence.json` and `APLinuxProbe-UBT-{Client,Server}.log` for local checks and sizing.
- **Project content.** The local Rockbelt inventory found no materialized 1.x migration candidates. Recheck representative legacy assets if they become available. Authored Niagara systems and project-specific navigation, AI behavior, and cleanup remain workload-specific.
- **Performance.** Measure end-to-end frame percentiles, allocations and retained memory under representative rendered and networked workloads before promoting the preview to a release claim.
