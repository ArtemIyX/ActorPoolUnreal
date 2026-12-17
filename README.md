<div align="center">


<img src="Resources/SocialPreview.jpg" alt="ActorPool banner" width="1280">

<p>World-scoped actor pooling for Unreal Engine, with generation-safe leases for C++ and Blueprint.</p>

<p>
  <a href="#requirements"><img alt="Unreal Engine 5.7" src="https://img.shields.io/badge/Unreal_Engine-5.7-0E1128?logo=unrealengine&amp;logoColor=white"></a>
  <a href="#c-quick-start"><img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&amp;logoColor=white"></a>
  <a href="#blueprint-quick-start"><img alt="Blueprint support" src="https://img.shields.io/badge/Blueprint-Supported-2563EB"></a>
  <a href="ActorPool.uplugin"><img alt="Version 2.0.0 preview" src="https://img.shields.io/badge/Version-2.0.0_preview-7C3AED"></a>
  <a href="#testing"><img alt="Win64 automation tests" src="https://img.shields.io/badge/Tests-61%2F61_passed-238636"></a>
  <a href="LICENSE"><img alt="MIT License" src="https://img.shields.io/badge/License-MIT-green"></a>
</p>

<p>
  <a href="#installation">Installation</a> ·
  <a href="#c-quick-start">C++</a> ·
  <a href="#blueprint-quick-start">Blueprint</a> ·
  <a href="#plugin-modules">Modules</a> ·
  <a href="#testing">Testing</a>
</p>

</div>

## Overview

ActorPool reuses actor instances when gameplay repeatedly spawns and removes them. Each game or PIE world owns a `UActorPoolSubsystem`. A successful acquisition returns an actor pointer and a lease handle. The handle identifies one use of that actor. Release ends the lease, and a later acquisition of the same physical actor issues a new generation.

- Register pools using a native definition or a Blueprint profile asset with a soft actor class reference.
- Prewarm within a frame budget or during loading. Configure capacity, exhaustion, placement, lifetime, and idle retention per pool.
- Use typed acquisition, setup callbacks, batch operations, and generation-checked delayed work from C++.
- Use Blueprint nodes to preload, prewarm, acquire, resolve, release, and inspect a pool.
- Inspect occupancy, misses, retirements, and validation results in Development or with the optional PIE inspector.

## Requirements

| Requirement | Details |
| --- | --- |
| Unreal Engine | UE 5.7. The recorded Win64 verification used UE 5.7.4. |
| C++ | C++20 and the compiler toolchain required by your UE installation to build the plugin from source. |
| Status | `2.0.0-preview`. See [Testing](#testing) for verified configurations. |
| Platforms | Win64 Development Editor and cooked Win64 Development and Shipping were verified. Unreal Linux Client and Dedicated Server builds remain unverified. |

## Installation

1. Place the plugin in your Unreal project's `Plugins/ActorPool` directory. The descriptor should be at `Plugins/ActorPool/ActorPool.uplugin`.
2. Build your editor target. Open **Edit → Plugins**, enable **ActorPool**, and restart the editor if prompted.
3. For C++ callers, add the runtime module to your consuming module's `.Build.cs` file. Use a public dependency if your module exposes ActorPool headers through its own public headers.

```csharp
CppStandard = CppStandardVersion.Cpp20;
PrivateDependencyModuleNames.Add("ActorPool");
```

Enabling ActorPool includes its integration modules and the Niagara engine plugin. Editor builds also enable Data Validation. Add the relevant [module](#plugin-modules) to your consuming module's dependencies when using its C++ API.

## C++ quick start

Register a pool during world setup and cache its ID for that world. This self-contained example warms one `ATargetPoint`, borrows it at a transform, and releases it in the same call. Call it on the game thread in a game or PIE world.

```cpp
#include "ActorPoolSubsystem.h"
#include "Engine/TargetPoint.h"
#include "Engine/World.h"

void RunPoolExample(UWorld& World)
{
    UActorPoolSubsystem* Pool = World.GetSubsystem<UActorPoolSubsystem>();
    if (!Pool)
    {
        return;
    }

    FActorPoolDefinition Definition;
    Definition.ActorClass = ATargetPoint::StaticClass();
    Definition.ProfileName = TEXT("ExampleTargetPoints");
    Definition.Options.MaxCapacity = 8;

    const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
    if (!Registration.Succeeded() || Pool->PrewarmImmediate(Registration.Id, 1) != 1)
    {
        return;
    }

    FActorPoolAcquireParams Params;
    Params.Transform.SetLocation(FVector(100.0, 0.0, 0.0));
    const auto Lease = Pool->Acquire<ATargetPoint>(Registration.Id, Params);
    if (!Lease.Succeeded())
    {
        return;
    }

    // Use Lease.Actor during the active lease.
    const EActorPoolReleaseResult Released =
        Pool->Release(Lease.Handle, EActorPoolReleaseReason::Completed);
    ensure(Released == EActorPoolReleaseResult::Released);
}
```

Use `AcquireInitialized<T>` for per-use setup before activation. Return `false` from the initializer if setup fails. For delayed game-thread work, capture the lease handle. Call `Resolve(Handle)` immediately before touching the actor and branch if resolution fails. Keeping a pointer or copying a handle does not extend the lease.

During loading, native callers can pass `EActorPoolCreationBudget::LoadingOverride` to `PrewarmImmediate`. Pool and world limits still apply. During gameplay, use `SchedulePrewarm` for budgeted work or `QueuePrewarm` and `PollPrewarm` when you need a per-request result.

## Blueprint quick start

1. Enable **Show Plugin Content** in the Content Browser. Open **ActorPool Content → Examples** to inspect `BP_PooledTrigger`, `DA_PooledTrigger_Local`, and `DA_PooledTrigger_ServerOnly`.
2. Create an **Actor Pool Profile** data asset for your actor class. Configure capacity, lifecycle, and network mode. Reference the profile from project content that is included in your cook.
3. Call **Preload Pool Profile** for the selected profile. After successful completion, call **Prewarm Pool** to schedule capacity. Successful scheduling means the request was accepted. Check **Get Pool Stats** to observe available capacity.
4. Call **Acquire Pooled Actor** with the actor class, transform, and profile. Branch on the acquire result before using either output. Save the handle alongside any per-use gameplay state.
5. For latent work, call **Resolve Pooled Actor** with the saved handle immediately before use. To end the lease, call **Release Pooled Actor**, then clear your saved handle and actor reference.

The class input controls the actor output type. See the [included examples](Content/Examples/) for the Local and ServerOnly profiles.

## Lifecycle and configuration

Choose a lifecycle tier based on the state your actors need to reset.

| Tier | Use |
| --- | --- |
| `SafeBasic` | Default for audited simple actors. ActorPool captures and restores supported visibility, collision, overlap, and tick state. |
| `ExplicitOnly` | Actor hooks or a selected adapter own specialized activation and cleanup. |
| `Managed` | Combine the basic activation plan with an explicit lifecycle contract and a registered adapter where required. |
| `StrictCustom` | Use a named native adapter for specialized behavior and eligibility checks. |

**Prepare for Acquire** runs while interactions are gated. Use it to set per-use state. **On Pool Acquired** runs after activation. **Reset for Release** runs with the old lease invalid. Clear gameplay state and references, cancel lease-owned work, and unbind per-use delegates there. A failed reset prevents immediate reuse. Physical creation and retirement have separate notifications.

Put per-use work in lifecycle hooks. Construction scripts and `BeginPlay` can run during physical spawn. Audit timers, delegates, attachments, physics, movement, animation, and effects before adopting pooling for an existing actor class.

| Setting | Practical effect |
| --- | --- |
| **Prewarm Count, Target Free, Max Capacity** | Set initial capacity, desired free stock, and the per-pool cap. |
| **Exhaustion** | `Reject` is the default. `Expand` and forced recycling policies require deliberate configuration. Branch on failed acquisition. |
| **Placement** | `TeleportAlways` is the default. Validated placement requires a supported collision shape or adapter. |
| **Lifetime and clock** | Configure expiration using game time or real time. Expiration is processed under a scheduler budget. |
| **Network Mode** | `Local` creates a world-local pool. `ServerOnly` supports nonreplicated actors on the authority. Use `ActorPoolNet` for its qualified replicated actor patterns. |

World-wide caps and scheduling quotas live in the Actor Pool project settings. Default world limits include 4,096 live actors and 16,384 metadata slots. Default spawn and destroy budgets are 32 each per frame. Profile limits and world limits both apply. In Development builds, use `ActorPool.List` and `ActorPool.Validate <PoolId>` in the relevant world's console.

## Plugin modules

All modules ship in one ActorPool plugin under `Source`. C++ dependencies can target each runtime integration individually. Adapter registration and benchmark execution remain opt-in. The inspector loads in the editor, and the five uncooked test modules are excluded from packaged games.

When upgrading from a version that distributed integrations as separate plugins, remove the old sibling plugin copies and their project plugin references before building. Keep the existing C++ module dependencies and enable `ActorPool` in the project.

| Module | Type | What it provides |
| --- | --- | --- |
| [ActorPool](Source/ActorPool/) | Runtime | Core world subsystem, leases, profiles, scheduling, and Blueprint interface. |
| [ActorPoolNet](Source/ActorPoolNet/) | Runtime | Authoritative replicated actor lifetimes, versioned poses, and opt-in dormant profiles for Generic replication. |
| [ActorPoolEditor](Source/ActorPoolEditor/) | Editor | PIE pool inspection, maintenance actions, profile validation, and CSV export. |
| [ActorPoolAI](Source/ActorPoolAI/) | Runtime | Pooled pawn and controller pairs with possession and path-following cleanup for supported archetypes. |
| [ActorPoolNiagara](Source/ActorPoolNiagara/) | Runtime | Niagara simulation reset and reuse for supported CPU effect actors. |
| [ActorPoolBenchmarks](Source/ActorPoolBenchmarks/) | RuntimeNoCommandlet | Cooked lifecycle and occupancy workloads with raw measurements for native and pooled actors. |

Open **Actor Pool Inspector** from the editor's Window menu to monitor pools during PIE. Register the appropriate AI, networking, or Niagara adapter through its module API before registering profiles that use it. Launch a standalone game with `-ActorPoolBenchmark` to enable the benchmark workload.

## Testing

The unified plugin was verified on Unreal Engine 5.7.4 for Win64 using an isolated temporary project.

| Check | Result |
| --- | --- |
| Development Editor build (non-unity) | Passed |
| Headless automation | 61/61 passed |
| Development and Shipping builds and packaging | Passed |
| Cooked editor and test module exclusion | Passed |
| Development packaged game startup | Passed |
| Generic listen-server replication and registered subobject tests | Passed |

To run automation locally, build a Development Editor target with ActorPool enabled, then run `ActorPool` in the Session Frontend Automation tab or from the command line.

```powershell
& '<UE root>/Engine/Binaries/Win64/UnrealEditor-Cmd.exe' '<project.uproject>' `
    -Unattended -NoP4 -NullRHI -NoSound `
    '-ExecCmds=Automation RunTests ActorPool' '-TestExit=Automation Test Queue Empty'
```

## License

[MIT](LICENSE)
