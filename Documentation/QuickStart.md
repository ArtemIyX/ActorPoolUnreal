# Quick start

## C++

Enable the plugin in a UE 5.7 project and add `ActorPool` to the consuming module's dependencies. Build that module as C++20. Resolve the service from your current world, then register during loading and prewarm once actors can enter play.

```cpp
#include "ActorPoolSubsystem.h"
#include "Engine/World.h"
#include "Engine/TargetPoint.h"

void RunPoolExample(UWorld& World)
{
	UActorPoolSubsystem* Pool = World.GetSubsystem<UActorPoolSubsystem>();
	if (!Pool)
	{
		return;
	}

	FActorPoolDefinition Definition;
	Definition.ActorClass = ATargetPoint::StaticClass();
	Definition.ProfileName = TEXT("Example");
	Definition.Options.MaxCapacity = 8;

	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
	if (!Registration.Succeeded() || Pool->PrewarmImmediate(Registration.Id, 1) != 1)
	{
		return;
	}

	FActorPoolAcquireParams Params;
	Params.Transform.SetLocation(FVector(100.0, 0.0, 0.0));

	const FActorPoolAcquireResult Result = Pool->Acquire(Registration.Id, Params);
	if (Result.Succeeded())
	{
		// The actor is borrowed. Store Result.Handle for work that crosses frames.
		const EActorPoolReleaseResult Release = Pool->Release(Result.Handle, EActorPoolReleaseReason::Completed);
		ensure(Release == EActorPoolReleaseResult::Released);
	}
}
```

Cache `Registration.Id` per world for repeated acquire calls. Use `Acquire<T>` for a typed borrow. For per-use setup before interaction, call `AcquireInitialized<T>` and return `false` from the initializer if setup fails. When a job crosses frames, capture its handle and call `Resolve(Handle)` on the game thread immediately before applying the result.

Immediate prewarm respects the frame's spawn quota by default. A native loading-phase caller can pass `EActorPoolCreationBudget::LoadingOverride` to fill capacity in one call. World, pool, and metadata caps still apply. Use `QueuePrewarm` and `PollPrewarm` for budgeted work with an individual result.

In Development, run `ActorPool.List` or `ActorPool.Validate <PoolId>` in the target world's console. CSV capture can enable the `ActorPool` category for scheduler time and overrun samples.

The default exhaustion policy is `Reject`. Use `SchedulePrewarm` for gameplay-time capacity growth. Handle acquisition failures explicitly, for example by skipping a cosmetic effect or retrying under a bounded game-specific policy.

## Blueprint

1. Create an Actor Pool Profile data asset and set a non-replicated actor class, a unique profile name for that class, and capacity limits.
2. Call **Preload Pool Profile** with a valid world context. Proceed from its completion callback after successful registration. The completion can run inline when the class is already loaded.
3. Call **Prewarm Pool** with the same profile and choose available actors or total capacity as the target. A scheduled request fills over subsequent world ticks.
4. Call **Acquire Pooled Actor** with the profile and desired transform. Supply the actor class to get a typed actor output. Check the result before using either output and store the returned handle.
5. For latent work, call **Resolve Pooled Actor** immediately before use and branch on validity. Finish with **Release Pooled Actor** using the stored handle.

Use **Get Pool Stats** to inspect occupancy and misses. During gameplay, budget actor creation and consider how much idle memory your profile retains. [Lifecycle and eligibility](Lifecycle.md)
