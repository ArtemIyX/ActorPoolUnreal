# ActorPool 2.0 test report

## Unified plugin modules — 2026-12-17

Verified the consolidated `ActorPool.uplugin` using a fresh temporary C++ project on UE 5.7.4 Win64.

| Check | Result |
| --- | --- |
| Development Editor, non-unity | Passed |
| Headless `ActorPool` automation | 61 passed, 0 failed, 0 warnings, 0 skipped |
| Development and Shipping, non-unity | Build, cook, stage, package, and editor/test module exclusion passed |
| Development packaged game | Startup smoke passed |
| Generic listen-server replication | Passed using the migrated project-based process runner |
| Registered-subobject listen-server replication | Passed using the migrated project-based process runner |

Both packaged configurations exclude `ActorPoolEditor`, `ActorPoolTests`, `ActorPoolAITests`, `ActorPoolNetTests`, `ActorPoolNiagaraTests`, and `ActorPoolEditorTests` from the receipt, game linker inputs, and staged binaries. The temporary project was removed after testing. Reproduction evidence is under `%TEMP%/APModules-7387b602/results` and `%TEMP%/APModules-7387b602/network`.

## Previous verification snapshot

**Snapshot:** 2026-12-16, branch `DEV-1` at `40e0dcf`. The implementation is committed. The goal is paused. The cooked travel pacing changes are in the working tree and have separate test evidence.

## Verified results

| Area | Result | Evidence |
| --- | --- | --- |
| Win64 headless automation | **61/61 passed** on UE 5.7.4 with all five companions staged. Non-unity Development Editor build passed. Automation reported zero warnings, failures, or skipped tests. The build emitted a compiler preference warning and two UE header warnings. | `%TEMP%/APO/18db4a21c3f9452d998c6b567526a661/automation/index.json` and adjacent `build.log` |
| Portable storage and scheduling | **4/4 passed** in Debug and Release. Win64 AddressSanitizer and Linux/WSL GCC AddressSanitizer and UndefinedBehaviorSanitizer passed. The portable scheduling suite passed 100 consecutive ThreadSanitizer executions. | `%TEMP%/APTraceff62d578/{Debug,Release}.xml`, `%TEMP%/APASanaebd8d09/asan-model-trace.xml`, and WSL `/var/tmp/ActorPoolGcc.EoApHNOd/native` |
| Combined Win64 packaging | **Development and Shipping passed** with all five companions. The cooked run verified Blueprint examples, three travel cycles, and the archived Shipping malformed-handle probe. Both configurations excluded six editor and test modules from the receipts, linker inputs, and staged binaries. | `%TEMP%/APC/3b303a65b8fc4e06b7af0306a3231154` |
| Companion behavior | Rendered Niagara reuse, live PIE inspector selection and teardown, and Recast AI path restart after reuse passed in separate runs. | [Detailed verification](Verification.md#build-and-correctness-evidence) |
| Cooked rendered occupancy | All 16 Development cases completed with D3D12 offscreen rendering. The archived Shipping smoke rendered 512 active cubes, performed 1,920 exchanges, completed four scheduled collections, and trimmed to zero live actors. | [Rendered occupancy summary](Modules/ActorPoolBenchmarks/Results/Win64-Development-Rendered-Occupancy/summary.csv) and `%TEMP%/APC/3b303a65b8fc4e06b7af0306a3231154/rendered-Shipping-mesh-100-5489-warm` |
| Network replication | Earlier Awake tests passed on Generic, Iris, and Basic Replication Graph. On the latest `40e0dcf` rerun, Generic Dormant Idle with versioned motion passed in both listen and dedicated modes at 60 ms lag, ±20 ms packet-lag variance, and 5% loss. Iris listen passed. Iris dedicated exited with code 1. Basic Replication Graph listen passed. Its dedicated rerun had no terminal result at this check. | [Earlier backend matrix](Verification.md#network-verification), `%TEMP%/AN4/85c9c4cfc6`, `%TEMP%/AN4/23c6ffa272/Dedicated/server.log`, `%TEMP%/APNet40-out.log` |
| Uncommitted travel pacing | **Short cooked probe passed** with a 125 ms minimum interval between timed cycle starts. The durable result recorded 41 travel cycles, 42 world epochs, 41 garbage collections, and 2,624 acquired and released leases in 5.014 seconds. Development and Shipping packaging for the fixture passed. | `%TEMP%/APPo/driver-result.txt`, `%TEMP%/APPo/aea420fb5bbc408681a5375472a77f6d/packaged-world-soak.txt` |

## Open release checks

- **30-minute cooked travel soak.** The unpaced run stopped after 65,531 streamed unload checkpoints when Unreal's navigation code hit a narrowing assertion at 65,536. A subsequent paced attempt exited with code 1 without a durable completion result. The passing five-second probe verifies the latest pacing changes over a short run. The separate 30-minute transient-world soak passed earlier. Evidence for the cooked attempts is under `%TEMP%/APCookedSoak-Verified-1800` and `%TEMP%/APCookedSoak-PacedFinal-1800`.
- **Private memory growth during travel.** A 75-second control reproduced roughly 32 KiB of growth per travel with the ActorPool world subsystem disabled, compared with about 31 KiB per travel in the pooled case. Short allocation traces found growing Unreal Stats and other engine allocation categories. The exact cause of the long-run process-private growth remains unverified. Evidence is under `%TEMP%/APAB/AB3/comparison.json` and `%TEMP%/APAlloc-1797448302884/analysis-notes.md`.
- **Unreal Linux targets.** The installed UE 5.7.4 engine rejected Client and dedicated Server before compilation because the Linux target files were missing. The portable Linux/WSL sanitizer results cover the native fixtures. A licensed Unreal build with Client and Server targets and the required SDK is still needed. Probe logs are `%TEMP%/APLinuxProbe-UBT-{Client,Server}.log`.

Artifact paths beginning with `%TEMP%` refer to the Windows test machine. [Full verification notes and reproduction commands](Verification.md).
