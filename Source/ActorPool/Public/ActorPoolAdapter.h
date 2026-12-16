#pragma once

#include "ActorPoolTypes.h"

class AActor;
class UClass;

enum class EActorPoolStepResult : uint8
{
	Ok,
	Unsupported,
	Failed,
	DeferredFence,
	Invalidated,
	PlacementFailed,
	PlacementMutated
};

// The service retains the provider until all compiled plans using it are retired.
class ACTORPOOL_API IActorPoolAdapter
{
public:
	virtual ~IActorPoolAdapter() = default;

	virtual bool Supports(const AActor& Actor) const = 0;
	virtual bool SupportsReplicatedLifetime(const UClass& Class) const { return false; }

	// Placement receives the intended transform while the actor is quiescent.
	virtual EActorPoolStepResult Place(const AActor& Actor, EActorPoolPlacementMode Mode, FTransform& Transform) const
	{
		return EActorPoolStepResult::Unsupported;
	}

	// A validated acquire is about to set owner, instigator, and placement.
	virtual EActorPoolStepResult BeforeAcquireMutation(AActor& Actor, const FActorPoolBlueprintContext& Context) const
	{
		return EActorPoolStepResult::Ok;
	}

	virtual EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext& Context) const
	{
		return EActorPoolStepResult::Ok;
	}

	virtual EActorPoolStepResult Enable(AActor& Actor, const FActorPoolBlueprintContext& Context) const
	{
		return EActorPoolStepResult::Ok;
	}

	virtual EActorPoolStepResult Quiesce(AActor& Actor, const FActorPoolBlueprintContext& Context) const
	{
		return EActorPoolStepResult::Ok;
	}

	// DeferredFence is valid for Reset only. The actor remains unavailable until polled ready.
	virtual EActorPoolStepResult Reset(AActor& Actor, const FActorPoolBlueprintContext& Context) const
	{
		return EActorPoolStepResult::Ok;
	}

	// The synchronous reset has completed all core ownership and baseline changes.
	virtual EActorPoolStepResult AfterReset(AActor& Actor, const FActorPoolBlueprintContext& Context) const
	{
		return EActorPoolStepResult::Ok;
	}

	virtual bool IsFenceComplete(const AActor& Actor) const { return false; }
	virtual void Retire(AActor& Actor, const FActorPoolBlueprintContext& Context) const {}
};
