#include "ActorPoolNetworkAdapter.h"

#include "ActorPoolAdapter.h"
#include "ActorPoolSubsystem.h"
#include "PooledReplicatedActor.h"

namespace ActorPool::Net
{
	class FAwakeAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override
		{
			return SupportsReplicatedLifetime(*Actor.GetClass()) && Actor.GetIsReplicated() && !Actor.IsReplicatingMovement() && !Actor.GetAttachParentActor();
		}

		bool SupportsReplicatedLifetime(const UClass& Class) const override
		{
			return Class.IsChildOf<APooledReplicatedActor>();
		}

		EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			auto* PooledActor = Cast<APooledReplicatedActor>(&Actor);
			return PooledActor && PooledActor->BeginPreparingPoolPayload()
				? EActorPoolStepResult::Ok
				: EActorPoolStepResult::Failed;
		}

		EActorPoolStepResult Enable(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			auto* PooledActor = Cast<APooledReplicatedActor>(&Actor);
			return PooledActor && PooledActor->PublishPreparedPoolActivation()
				? EActorPoolStepResult::Ok
				: EActorPoolStepResult::Failed;
		}

		EActorPoolStepResult Quiesce(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			auto* PooledActor = Cast<APooledReplicatedActor>(&Actor);
			return PooledActor && PooledActor->PublishPoolRelease()
				? EActorPoolStepResult::Ok
				: EActorPoolStepResult::Failed;
		}

		void Retire(AActor& Actor, const FActorPoolBlueprintContext& Context) const override
		{
			Quiesce(Actor, Context);
		}
	};

	FName GetAwakeAdapterName()
	{
		static const FName Name(TEXT("ActorPoolNet.Awake"));
		return Name;
	}

	bool RegisterAwakeAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.RegisterAdapter(GetAwakeAdapterName(), MakeShared<FAwakeAdapter>());
	}

	bool UnregisterAwakeAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.UnregisterAdapter(GetAwakeAdapterName());
	}
} // namespace ActorPool::Net
