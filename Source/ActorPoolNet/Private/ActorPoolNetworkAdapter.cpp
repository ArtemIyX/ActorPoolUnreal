#include "ActorPoolNetworkAdapter.h"

#include "ActorPoolAdapter.h"
#include "ActorPoolSubsystem.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "PooledReplicatedActor.h"

namespace ActorPool::Net
{
	namespace
	{
		bool UsesGenericServerReplication(const UWorld* World)
		{
			const UNetDriver* Driver = World ? World->GetNetDriver() : nullptr;
			return Driver && Driver->IsServer() && !Driver->IsUsingIrisReplication() && !Driver->GetReplicationDriver();
		}

		bool IsDormancyEligible(const AActor& Actor)
		{
			return Actor.bAlwaysRelevant && !Actor.bOnlyRelevantToOwner && !Actor.bNetUseOwnerRelevancy;
		}
	} // namespace

	class FPoolNetworkAdapter final : public IActorPoolAdapter
	{
	public:
		explicit FPoolNetworkAdapter(bool bInDormantIdle)
			: bDormantIdle(bInDormantIdle)
		{
		}

		bool Supports(const AActor& Actor) const override
		{
			return SupportsReplicatedLifetime(*Actor.GetClass()) && Actor.GetIsReplicated() && !Actor.IsReplicatingMovement() && !Actor.GetAttachParentActor() && (!bDormantIdle || (UsesGenericServerReplication(Actor.GetWorld()) && IsDormancyEligible(Actor)));
		}

		bool SupportsReplicatedLifetime(const UClass& Class) const override
		{
			if (!Class.IsChildOf<APooledReplicatedActor>())
			{
				return false;
			}
			const AActor* Defaults = bDormantIdle ? Class.GetDefaultObject<AActor>() : nullptr;
			return !bDormantIdle || (Defaults && IsDormancyEligible(*Defaults));
		}

		EActorPoolStepResult BeforeAcquireMutation(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			if (bDormantIdle)
			{
				if (!UsesGenericServerReplication(Actor.GetWorld()) || !IsDormancyEligible(Actor))
				{
					return EActorPoolStepResult::Unsupported;
				}
				// Wake the actor before the service writes owner, instigator, and transform.
				Actor.SetNetDormancy(DORM_Awake);
			}
			return EActorPoolStepResult::Ok;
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

		EActorPoolStepResult AfterReset(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			if (bDormantIdle)
			{
				if (!UsesGenericServerReplication(Actor.GetWorld()) || !IsDormancyEligible(Actor) || Actor.GetOwner() || Actor.GetInstigator())
				{
					return EActorPoolStepResult::Unsupported;
				}
				// Generic actor channels finish their acknowledgment work before entering dormancy.
				Actor.ForceNetUpdate();
				Actor.SetNetDormancy(DORM_DormantAll);
			}
			return EActorPoolStepResult::Ok;
		}

		void Retire(AActor& Actor, const FActorPoolBlueprintContext& Context) const override
		{
			Quiesce(Actor, Context);
		}

	private:
		bool bDormantIdle;
	};

	FName GetAwakeAdapterName()
	{
		static const FName Name(TEXT("ActorPoolNet.Awake"));
		return Name;
	}

	bool RegisterAwakeAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.RegisterAdapter(GetAwakeAdapterName(), MakeShared<FPoolNetworkAdapter>(false));
	}

	bool UnregisterAwakeAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.UnregisterAdapter(GetAwakeAdapterName());
	}

	FName GetDormantAdapterName()
	{
		static const FName Name(TEXT("ActorPoolNet.DormantIdle"));
		return Name;
	}

	bool RegisterDormantAdapter(UActorPoolSubsystem& Subsystem)
	{
		return UsesGenericServerReplication(Subsystem.GetWorld()) && Subsystem.RegisterAdapter(GetDormantAdapterName(), MakeShared<FPoolNetworkAdapter>(true));
	}

	bool UnregisterDormantAdapter(UActorPoolSubsystem& Subsystem)
	{
		return Subsystem.UnregisterAdapter(GetDormantAdapterName());
	}
} // namespace ActorPool::Net
