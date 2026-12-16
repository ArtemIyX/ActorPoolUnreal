#pragma once

#include "ActorPoolAdapter.h"
#include "Components/PrimitiveComponent.h"
#include "Templates/Function.h"

class USceneComponent;

// Component borrows are re-resolved after engine setters because overlap callbacks can remove them.
namespace ActorPool::Lifecycle
{
	class FActivationPlan
	{
	public:
		EActorPoolStepResult Build(AActor& Actor, EActorPoolLifecycleTier InTier, bool bInAllowDynamicComponents,
			TSharedPtr<const IActorPoolAdapter> InAdapter = {});
		EActorPoolStepResult Created(AActor& Actor, TFunctionRef<bool()> IsCurrent) const;
		EActorPoolStepResult Prepare(AActor& Actor, FActorPoolBlueprintContext& Context, EActorPoolPlacementMode Placement,
			bool bPreserveBaselineScale, TFunctionRef<bool()> IsCurrent);
		EActorPoolStepResult Enable(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const;
		EActorPoolStepResult Acquired(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const;
		EActorPoolStepResult Quiesce(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent);
		EActorPoolStepResult Reset(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const;
		EActorPoolStepResult Retire(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const;

		bool IsFenceComplete(const AActor& Actor) const;
		void InvalidateComponents() { bPlanDirty = true; }

	private:
		struct FTickBaseline
		{
			TWeakObjectPtr<UActorComponent> Component;
			bool bEnabled;
		};

		struct FSceneBaseline
		{
			TWeakObjectPtr<USceneComponent> Component;
			bool bVisible;
			bool bHidden;
		};

		struct FPrimitiveBaseline
		{
			TWeakObjectPtr<UPrimitiveComponent> Component;
			ECollisionEnabled::Type Collision;
			bool bOverlaps;
		};

		EActorPoolStepResult CompileComponents(AActor& Actor, bool bRebuild);
		EActorPoolStepResult SetBasicState(AActor& Actor, bool bActive, TFunctionRef<bool()> IsCurrent) const;

		TSharedPtr<const IActorPoolAdapter> Adapter;
		TArray<FTickBaseline> TickPlan;
		TArray<FSceneBaseline> ScenePlan;
		TArray<FPrimitiveBaseline> PrimitivePlan;
		FVector BaselineScale = FVector::OneVector;
		int32 ComponentCount = 0;
		EActorPoolLifecycleTier Tier = EActorPoolLifecycleTier::SafeBasic;
		bool bActorHidden = false;
		bool bActorTick = false;
		bool bActorCollision = false;
		bool bHasInterface = false;
		bool bAllowDynamicComponents = false;
		bool bPlanDirty = false;
	};
}
