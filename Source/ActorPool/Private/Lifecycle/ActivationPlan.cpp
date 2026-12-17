#include "Lifecycle/ActivationPlan.h"

#include "ActorPoolable.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Components/AudioComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "Engine/World.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Actor.h"
#include "GameFramework/MovementComponent.h"
#include "GameFramework/Pawn.h"
#include "Particles/ParticleSystemComponent.h"

namespace ActorPool::Lifecycle
{
	namespace
	{
		bool CanTouch(const AActor& Actor, TFunctionRef<bool()> IsCurrent)
		{
			return IsValid(&Actor) && !Actor.IsActorBeingDestroyed() && IsCurrent();
		}

		template <typename T>
		T* FindComponent(const TWeakObjectPtr<T>& Weak, const AActor& Actor)
		{
			T* Component = Weak.Get();
			return Component && Component->GetOwner() == &Actor && Component->IsRegistered() ? Component : nullptr;
		}

		bool CanPlaceSimpleShape(const AActor& Actor, const UPrimitiveComponent& Primitive, const FTransform& Transform)
		{
			const FVector Scale = Transform.GetScale3D().GetAbs();
			FCollisionShape Shape;
			if (const UBoxComponent* Box = Cast<UBoxComponent>(&Primitive))
			{
				Shape = FCollisionShape::MakeBox(Box->GetUnscaledBoxExtent() * Scale);
			}
			else if (const USphereComponent* Sphere = Cast<USphereComponent>(&Primitive))
			{
				Shape = FCollisionShape::MakeSphere(Sphere->GetUnscaledSphereRadius() * Scale.GetMin());
			}
			else if (const UCapsuleComponent* Capsule = Cast<UCapsuleComponent>(&Primitive))
			{
				const float ShapeScale = static_cast<float>(Scale.GetMin());
				Shape = FCollisionShape::MakeCapsule(Capsule->GetUnscaledCapsuleRadius() * ShapeScale,
					Capsule->GetUnscaledCapsuleHalfHeight() * ShapeScale);
			}
			else
			{
				return false;
			}

			const UWorld* World = Actor.GetWorld();
			const FCollisionQueryParams Query(SCENE_QUERY_STAT(ActorPoolPlacement), false, &Actor);
			const FCollisionResponseParams Response(Primitive.GetCollisionResponseToChannels());
			return World && !Shape.IsNearlyZero() && !World->OverlapBlockingTestByChannel(Transform.GetLocation(), Transform.GetRotation(), Primitive.GetCollisionObjectType(), Shape, Query, Response);
		}

		EActorPoolStepResult ResultAfter(const AActor& Actor, TFunctionRef<bool()> IsCurrent, EActorPoolStepResult Result)
		{
			return CanTouch(Actor, IsCurrent) ? Result : EActorPoolStepResult::Invalidated;
		}
	} // namespace

	EActorPoolStepResult FActivationPlan::Build(AActor& Actor, EActorPoolLifecycleTier InTier, bool bInAllowDynamicComponents,
		TSharedPtr<const IActorPoolAdapter> InAdapter)
	{
		if (!IsValid(&Actor) || Actor.IsActorBeingDestroyed() || !Actor.HasActorBegunPlay())
		{
			return EActorPoolStepResult::Invalidated;
		}

		Tier = InTier;
		bAllowDynamicComponents = bInAllowDynamicComponents;
		Adapter = MoveTemp(InAdapter);
		bHasInterface = Actor.Implements<UActorPoolable>();
		const bool bNeedsAdapter = Tier == EActorPoolLifecycleTier::StrictCustom;
		const bool bNeedsCustomLifecycle = Tier == EActorPoolLifecycleTier::ExplicitOnly || Tier == EActorPoolLifecycleTier::Managed;
		if ((bNeedsAdapter && !Adapter) || (bNeedsCustomLifecycle && !bHasInterface && !Adapter)
			|| (Adapter && !Adapter->Supports(Actor)) || (Tier == EActorPoolLifecycleTier::SafeBasic && Actor.IsA<APawn>()))
		{
			return EActorPoolStepResult::Unsupported;
		}

		if (!IsValid(&Actor) || Actor.IsActorBeingDestroyed())
		{
			return EActorPoolStepResult::Invalidated;
		}
		bActorHidden = Actor.IsHidden();
		bActorTick = Actor.IsActorTickEnabled();
		bActorCollision = Actor.GetActorEnableCollision();
		BaselineScale = Actor.GetActorScale3D();
		return CompileComponents(Actor, false);
	}

	EActorPoolStepResult FActivationPlan::CompileComponents(AActor& Actor, bool bRebuild)
	{
		if (Tier == EActorPoolLifecycleTier::ExplicitOnly || Tier == EActorPoolLifecycleTier::StrictCustom)
		{
			bPlanDirty = false;
			return EActorPoolStepResult::Ok;
		}

		const int32 CurrentComponentCount = Actor.GetComponents().Num();
		TArray<FTickBaseline> NextTicks;
		TArray<FSceneBaseline> NextScenes;
		TArray<FPrimitiveBaseline> NextPrimitives;
		TInlineComponentArray<UActorComponent*> Components;
		Actor.GetComponents(Components);
		for (UActorComponent* Component : Components)
		{
			if (!IsValid(Component) || !Component->IsRegistered())
			{
				continue;
			}

			UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Component);
			const bool bUnsupportedState = Component->IsA<UMovementComponent>() || Component->IsA<UAudioComponent>()
				|| Component->IsA<UParticleSystemComponent>() || Component->IsA<USkeletalMeshComponent>()
				|| (Primitive && Primitive->IsSimulatingPhysics());
			if (bUnsupportedState && !Adapter)
			{
				return EActorPoolStepResult::Unsupported;
			}

			if (Component->PrimaryComponentTick.bCanEverTick)
			{
				const FTickBaseline* Old = bRebuild ? TickPlan.FindByPredicate([Component](const FTickBaseline& Entry) {
					return Entry.Component.Get() == Component;
				})
													: nullptr;
				NextTicks.Add(Old ? *Old : FTickBaseline{ Component, Component->IsComponentTickEnabled() });
			}

			if (USceneComponent* Scene = Cast<USceneComponent>(Component))
			{
				const FSceneBaseline* Old = bRebuild ? ScenePlan.FindByPredicate([Scene](const FSceneBaseline& Entry) {
					return Entry.Component.Get() == Scene;
				})
													 : nullptr;
				NextScenes.Add(Old ? *Old : FSceneBaseline{ Scene, Scene->GetVisibleFlag(), Scene->bHiddenInGame != 0 });
			}

			if (Primitive)
			{
				const FPrimitiveBaseline* Old = bRebuild ? PrimitivePlan.FindByPredicate([Primitive](const FPrimitiveBaseline& Entry) {
					return Entry.Component.Get() == Primitive;
				})
														 : nullptr;
				NextPrimitives.Add(Old ? *Old : FPrimitiveBaseline{ Primitive, Primitive->BodyInstance.GetCollisionEnabled(false), Primitive->GetGenerateOverlapEvents() });
			}
		}

		TickPlan = MoveTemp(NextTicks);
		ScenePlan = MoveTemp(NextScenes);
		PrimitivePlan = MoveTemp(NextPrimitives);
		ComponentCount = CurrentComponentCount;
		bPlanDirty = false;
		return EActorPoolStepResult::Ok;
	}

	EActorPoolStepResult FActivationPlan::Created(AActor& Actor, TFunctionRef<bool()> IsCurrent) const
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		if (bHasInterface)
		{
			IActorPoolable::Execute_OnPoolCreated(&Actor);
		}
		return ResultAfter(Actor, IsCurrent, EActorPoolStepResult::Ok);
	}

	EActorPoolStepResult FActivationPlan::Prepare(AActor& Actor, FActorPoolBlueprintContext& Context,
		EActorPoolPlacementMode Placement, bool bPreserveBaselineScale, TFunctionRef<bool()> IsCurrent)
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}

		if (bPlanDirty)
		{
			const EActorPoolStepResult Result = bAllowDynamicComponents
				? Quiesce(Actor, Context, IsCurrent)
				: EActorPoolStepResult::Unsupported;
			if (Result != EActorPoolStepResult::Ok)
			{
				return Result;
			}
		}

		if (bPreserveBaselineScale)
		{
			Context.Transform.SetScale3D(BaselineScale);
		}
		if (Placement != EActorPoolPlacementMode::TeleportAlways)
		{
			const UPrimitiveComponent* RootPrimitive = PrimitivePlan.Num() == 1
				? FindComponent(PrimitivePlan[0].Component, Actor)
				: nullptr;
			const bool bCanCheckShape = !Context.Transform.ContainsNaN() && Context.Transform.IsRotationNormalized()
				&& RootPrimitive && RootPrimitive == Actor.GetRootComponent()
				&& Placement == EActorPoolPlacementMode::ValidateThenTeleport;
			EActorPoolStepResult Result = EActorPoolStepResult::PlacementFailed;
			if (Adapter)
			{
				Result = ResultAfter(Actor, IsCurrent, Adapter->Place(Actor, Placement, Context.Transform));
			}
			else if (bCanCheckShape && CanPlaceSimpleShape(Actor, *RootPrimitive, Context.Transform))
			{
				Result = EActorPoolStepResult::Ok;
			}
			if (Result != EActorPoolStepResult::Ok)
			{
				return Result == EActorPoolStepResult::Invalidated ? Result : EActorPoolStepResult::PlacementFailed;
			}
		}

		const auto HasValidOwnership = [&Actor, &Context]() {
			return (!Context.Owner || (IsValid(Context.Owner.Get()) && Context.Owner->GetWorld() == Actor.GetWorld()))
				&& (!Context.Instigator || (IsValid(Context.Instigator.Get()) && Context.Instigator->GetWorld() == Actor.GetWorld()));
		};
		if (Context.Transform.ContainsNaN() || !Context.Transform.IsRotationNormalized() || !HasValidOwnership())
		{
			return EActorPoolStepResult::PlacementFailed;
		}

		if (Adapter)
		{
			const EActorPoolStepResult Result = ResultAfter(Actor, IsCurrent, Adapter->BeforeAcquireMutation(Actor, Context));
			if (Result != EActorPoolStepResult::Ok)
			{
				return Result == EActorPoolStepResult::PlacementFailed ? EActorPoolStepResult::PlacementMutated : Result;
			}
			if (!HasValidOwnership())
			{
				return EActorPoolStepResult::PlacementMutated;
			}
		}

		Actor.SetOwner(Context.Owner.Get());
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		Actor.SetInstigator(Context.Instigator.Get());
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}

		if (Actor.GetRootComponent() && !Actor.GetActorTransform().Equals(Context.Transform))
		{
			const bool bPlaced = Actor.SetActorTransform(Context.Transform, false, nullptr, ETeleportType::TeleportPhysics);
			if (!CanTouch(Actor, IsCurrent))
			{
				return EActorPoolStepResult::Invalidated;
			}
			if (!bPlaced)
			{
				return EActorPoolStepResult::PlacementMutated;
			}
		}

		if (Adapter)
		{
			const EActorPoolStepResult Result = ResultAfter(Actor, IsCurrent, Adapter->Prepare(Actor, Context));
			if (Result != EActorPoolStepResult::Ok)
			{
				return Result == EActorPoolStepResult::PlacementFailed ? EActorPoolStepResult::PlacementMutated : Result;
			}
		}
		const bool bPrepared = !bHasInterface || IActorPoolable::Execute_PrepareForAcquire(&Actor, Context);
		return ResultAfter(Actor, IsCurrent, bPrepared ? EActorPoolStepResult::Ok : EActorPoolStepResult::Failed);
	}

	EActorPoolStepResult FActivationPlan::Enable(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		if (Adapter)
		{
			const EActorPoolStepResult Result = ResultAfter(Actor, IsCurrent, Adapter->Enable(Actor, Context));
			if (Result != EActorPoolStepResult::Ok)
			{
				return Result;
			}
		}
		return SetBasicState(Actor, true, IsCurrent);
	}

	EActorPoolStepResult FActivationPlan::Acquired(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		if (bHasInterface)
		{
			IActorPoolable::Execute_OnPoolAcquired(&Actor, Context);
		}
		return ResultAfter(Actor, IsCurrent, EActorPoolStepResult::Ok);
	}

	EActorPoolStepResult FActivationPlan::Quiesce(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent)
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		if (bPlanDirty && bAllowDynamicComponents)
		{
			const EActorPoolStepResult Recompiled = CompileComponents(Actor, true);
			if (Recompiled != EActorPoolStepResult::Ok)
			{
				return Recompiled;
			}
		}

		const EActorPoolStepResult Basic = SetBasicState(Actor, false, IsCurrent);
		if (Basic != EActorPoolStepResult::Ok || !Adapter)
		{
			return Basic;
		}
		const EActorPoolStepResult Result = ResultAfter(Actor, IsCurrent, Adapter->Quiesce(Actor, Context));
		return Result == EActorPoolStepResult::DeferredFence ? EActorPoolStepResult::Failed : Result;
	}

	EActorPoolStepResult FActivationPlan::Reset(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}

		if (bHasInterface)
		{
			const bool bReset = IActorPoolable::Execute_ResetForRelease(&Actor, Context);
			const EActorPoolStepResult Result = ResultAfter(Actor, IsCurrent, bReset ? EActorPoolStepResult::Ok : EActorPoolStepResult::Failed);
			if (Result != EActorPoolStepResult::Ok)
			{
				return Result;
			}
		}

		EActorPoolStepResult ResetResult = EActorPoolStepResult::Ok;
		if (Adapter)
		{
			ResetResult = ResultAfter(Actor, IsCurrent, Adapter->Reset(Actor, Context));
			if (ResetResult != EActorPoolStepResult::Ok && ResetResult != EActorPoolStepResult::DeferredFence)
			{
				return ResetResult;
			}
		}

		if (Actor.GetAttachParentActor())
		{
			Actor.DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
			if (!CanTouch(Actor, IsCurrent))
			{
				return EActorPoolStepResult::Invalidated;
			}
		}
		Actor.SetOwner(nullptr);
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		Actor.SetInstigator(nullptr);
		const EActorPoolStepResult Basic = SetBasicState(Actor, false, IsCurrent);
		if (Basic != EActorPoolStepResult::Ok)
		{
			return Basic;
		}
		if (ResetResult != EActorPoolStepResult::Ok || !Adapter)
		{
			return ResetResult;
		}
		const EActorPoolStepResult Result = ResultAfter(Actor, IsCurrent, Adapter->AfterReset(Actor, Context));
		return Result == EActorPoolStepResult::DeferredFence ? EActorPoolStepResult::Failed : Result;
	}

	EActorPoolStepResult FActivationPlan::Retire(AActor& Actor, const FActorPoolBlueprintContext& Context, TFunctionRef<bool()> IsCurrent) const
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		if (Adapter)
		{
			Adapter->Retire(Actor, Context);
			if (!CanTouch(Actor, IsCurrent))
			{
				return EActorPoolStepResult::Invalidated;
			}
		}
		if (bHasInterface)
		{
			IActorPoolable::Execute_OnPoolRetired(&Actor, Context.ReleaseReason);
		}
		return ResultAfter(Actor, IsCurrent, EActorPoolStepResult::Ok);
	}

	EActorPoolStepResult FActivationPlan::SetBasicState(AActor& Actor, bool bActive, TFunctionRef<bool()> IsCurrent) const
	{
		if (!CanTouch(Actor, IsCurrent))
		{
			return EActorPoolStepResult::Invalidated;
		}
		if (Tier == EActorPoolLifecycleTier::ExplicitOnly || Tier == EActorPoolLifecycleTier::StrictCustom)
		{
			return EActorPoolStepResult::Ok;
		}

		if (!bActive)
		{
			if (Actor.GetActorEnableCollision())
			{
				Actor.SetActorEnableCollision(false);
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
			}
			if (Actor.IsActorTickEnabled())
			{
				Actor.SetActorTickEnabled(false);
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
			}
			if (!Actor.IsHidden())
			{
				Actor.SetActorHiddenInGame(true);
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
			}
		}

		for (const FPrimitiveBaseline& Entry : PrimitivePlan)
		{
			UPrimitiveComponent* Component = FindComponent(Entry.Component, Actor);
			if (!Component)
			{
				return EActorPoolStepResult::Unsupported;
			}

			if (!Adapter && Component->IsSimulatingPhysics())
			{
				return EActorPoolStepResult::Unsupported;
			}

			const bool bOverlaps = bActive && Entry.bOverlaps;
			if (Component->GetGenerateOverlapEvents() != bOverlaps)
			{
				Component->SetGenerateOverlapEvents(bOverlaps);
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
				Component = FindComponent(Entry.Component, Actor);
				if (!Component)
				{
					return EActorPoolStepResult::Unsupported;
				}
			}

			const ECollisionEnabled::Type Collision = bActive ? Entry.Collision : ECollisionEnabled::NoCollision;
			if (Component->BodyInstance.GetCollisionEnabled(false) != Collision)
			{
				if (Collision == ECollisionEnabled::NoCollision && !Actor.GetActorEnableCollision())
				{
					// The component setter sees the owner's collision override and skips this change.
					Component->BodyInstance.SetCollisionEnabled(Collision);
				}
				else
				{
					Component->SetCollisionEnabled(Collision);
				}
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
			}
		}

		for (const FSceneBaseline& Entry : ScenePlan)
		{
			USceneComponent* Component = FindComponent(Entry.Component, Actor);
			if (!Component)
			{
				return EActorPoolStepResult::Unsupported;
			}
			const bool bHidden = !bActive || Entry.bHidden;
			if (Component->bHiddenInGame != bHidden)
			{
				Component->SetHiddenInGame(bHidden, false);
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
				Component = FindComponent(Entry.Component, Actor);
				if (!Component)
				{
					return EActorPoolStepResult::Unsupported;
				}
			}
			const bool bVisible = bActive && Entry.bVisible;
			if (Component->GetVisibleFlag() != bVisible)
			{
				Component->SetVisibility(bVisible, false);
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
			}
		}

		for (const FTickBaseline& Entry : TickPlan)
		{
			UActorComponent* Component = FindComponent(Entry.Component, Actor);
			if (!Component)
			{
				return EActorPoolStepResult::Unsupported;
			}
			const bool bTick = bActive && Entry.bEnabled;
			if (Component->IsComponentTickEnabled() != bTick)
			{
				Component->SetComponentTickEnabled(bTick);
				if (!CanTouch(Actor, IsCurrent))
				{
					return EActorPoolStepResult::Invalidated;
				}
			}
		}

		if (bActive && bActorHidden != Actor.IsHidden())
		{
			Actor.SetActorHiddenInGame(bActorHidden);
			if (!CanTouch(Actor, IsCurrent))
			{
				return EActorPoolStepResult::Invalidated;
			}
		}
		if (bActive && bActorTick != Actor.IsActorTickEnabled())
		{
			Actor.SetActorTickEnabled(bActorTick);
			if (!CanTouch(Actor, IsCurrent))
			{
				return EActorPoolStepResult::Invalidated;
			}
		}

		if (bActive && bActorCollision != Actor.GetActorEnableCollision())
		{
			Actor.SetActorEnableCollision(bActorCollision);
			if (!CanTouch(Actor, IsCurrent))
			{
				return EActorPoolStepResult::Invalidated;
			}
		}
		return !bPlanDirty && Actor.GetComponents().Num() == ComponentCount
			? EActorPoolStepResult::Ok
			: EActorPoolStepResult::Unsupported;
	}

	bool FActivationPlan::IsFenceComplete(const AActor& Actor) const
	{
		return Adapter && IsValid(&Actor) && !Actor.IsActorBeingDestroyed() && Adapter->IsFenceComplete(Actor);
	}
} // namespace ActorPool::Lifecycle
