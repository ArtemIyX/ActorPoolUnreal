#include "ActorPoolSubobjectProcessFixture.h"

#include "ActorPoolNetworkAdapter.h"
#include "ActorPoolSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "PooledReplicatedSubobjectActor.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolSubobjectProcess, Log, All);

namespace
{
	constexpr int32 InitialValue = 73;
	constexpr int32 ResetValue = 0;
} // namespace

void AActorPoolSubobjectProcessController::PlayerTick(float DeltaSeconds)
{
	Super::PlayerTick(DeltaSeconds);
	if (HasAuthority() || !IsLocalController())
	{
		return;
	}

	for (TActorIterator<APooledReplicatedSubobjectActor> It(GetWorld()); It; ++It)
	{
		APooledReplicatedSubobjectActor& Actor = **It;
		const int64 Incarnation = Actor.GetPoolIncarnation();
		const bool bSameReplica = SeenActor.Get() == &Actor;
		int32 Value = 0;
		const bool bHasPayload = Actor.TryGetPresentedSubobjectValue(Incarnation, Value);
		if (Presented > 0 && Incarnation > Presented && Waiting < Incarnation && !bHasPayload && Actor.IsHidden())
		{
			Waiting = Incarnation;
			ServerObserveSubobject(EActorPoolSubobjectObservation::AwaitingChild, Incarnation, 0, bSameReplica);
		}
		if (Incarnation > Presented && bHasPayload)
		{
			SeenActor = &Actor;
			Presented = Incarnation;
			ServerObserveSubobject(EActorPoolSubobjectObservation::Presented, Incarnation, Value, bSameReplica);
		}
		return;
	}
	if (Presented > 0 && !bReportedRemoval)
	{
		bReportedRemoval = true;
		ServerObserveSubobject(EActorPoolSubobjectObservation::Removed, Presented, 0, false);
	}
}

void AActorPoolSubobjectProcessController::ServerObserveSubobject_Implementation(
	EActorPoolSubobjectObservation Observation, int64 Incarnation, int32 Value, bool bSameReplica)
{
	if (AActorPoolSubobjectProcessGameMode* Game = GetWorld()->GetAuthGameMode<AActorPoolSubobjectProcessGameMode>())
	{
		Game->Observe(*this, Observation, Incarnation, Value, bSameReplica);
	}
}

AActorPoolSubobjectProcessGameMode::AActorPoolSubobjectProcessGameMode()
{
	PlayerControllerClass = AActorPoolSubobjectProcessController::StaticClass();
}

void AActorPoolSubobjectProcessGameMode::StartPlay()
{
	Super::StartPlay();
	UE_LOG(LogActorPoolSubobjectProcess, Display, TEXT("ActorPoolSubobjectProcess READY"));
}

void AActorPoolSubobjectProcessGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);
	AActorPoolSubobjectProcessController* Peer = Cast<AActorPoolSubobjectProcessController>(NewPlayer);
	if (!Peer || !Peer->GetNetConnection() || Stage == EStage::Done)
	{
		return;
	}
	if (!InitialPeer && Stage == EStage::Starting)
	{
		InitialPeer = Peer;
		StartFirstLease();
	}
	else if (!LatePeer && Stage == EStage::LateJoin)
	{
		LatePeer = Peer;
	}
	else
	{
		Fail(TEXT("Unexpected remote join"));
	}
}

void AActorPoolSubobjectProcessGameMode::StartFirstLease()
{
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || !ActorPool::Net::RegisterAwakeAdapter(*Service))
	{
		Fail(TEXT("Cannot register awake network adapter"));
		return;
	}

	FActorPoolDefinition Definition;
	Definition.ActorClass = APooledReplicatedSubobjectActor::StaticClass();
	Definition.ProfileName = TEXT("VersionedSubobjectFixture");
	Definition.Options.MaxCapacity = 1;
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Definition.Options.NetworkMode = EActorPoolNetworkMode::ReplicatedAuthoritative;
	Definition.Options.AdapterName = ActorPool::Net::GetAwakeAdapterName();
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!Registration.Succeeded() || Service->PrewarmImmediate(Registration.Id, 1) != 1)
	{
		Fail(TEXT("Cannot prewarm registered actor and child"));
		return;
	}

	Pool = Registration.Id;
	const auto First = Service->Acquire<APooledReplicatedSubobjectActor>(Pool, {});
	if (!First.Succeeded())
	{
		Fail(TEXT("Initial acquire failed"));
		return;
	}

	Actor = First.Actor;
	FirstLease = First.Handle;
	CurrentLease = First.Handle;
	RegisteredChild = Actor->GetRegisteredPoolSubobject();
	Incarnation = Actor->GetPoolIncarnation();
	if (!RegisteredChild || !Actor->PublishPoolSubobject(CurrentLease, InitialValue))
	{
		Fail(TEXT("Initial registered subobject payload failed"));
		return;
	}
	Stage = EStage::FirstPresentation;
}

void AActorPoolSubobjectProcessGameMode::Observe(AActorPoolSubobjectProcessController& Peer, EActorPoolSubobjectObservation Observation,
	int64 ObservedIncarnation, int32 Value, bool bSameReplica)
{
	if (Stage == EStage::Done)
	{
		return;
	}
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || ObservedIncarnation != Incarnation)
	{
		Fail(TEXT("Unexpected subobject incarnation"));
		return;
	}

	if (Stage == EStage::FirstPresentation && &Peer == InitialPeer && Observation == EActorPoolSubobjectObservation::Presented && Value == InitialValue)
	{
		if (Service->Release(CurrentLease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released)
		{
			Fail(TEXT("First scoped release failed"));
			return;
		}
		const auto Next = Service->Acquire<APooledReplicatedSubobjectActor>(Pool, {});
		if (!Next.Succeeded() || Next.Actor != Actor || Actor->GetRegisteredPoolSubobject() != RegisteredChild || Actor->GetPoolIncarnation() <= Incarnation)
		{
			Fail(TEXT("Reuse must keep both physical actor and registered child"));
			return;
		}

		CurrentLease = Next.Handle;
		Incarnation = Actor->GetPoolIncarnation();
		Stage = EStage::ChildBarrier;
		return;
	}
	if (Stage == EStage::ChildBarrier && &Peer == InitialPeer && Observation == EActorPoolSubobjectObservation::AwaitingChild && bSameReplica)
	{
		UE_LOG(LogActorPoolSubobjectProcess, Display, TEXT("ActorPoolSubobjectProcess PARENT_FIRST_GATE"));
		if (Actor->PublishPoolSubobject(FirstLease, InitialValue) || !Actor->PublishPoolSubobject(CurrentLease, ResetValue))
		{
			Fail(TEXT("Expected stale lease rejection and current child publication"));
			return;
		}
		Stage = EStage::SecondPresentation;
		return;
	}
	if (Stage == EStage::SecondPresentation && &Peer == InitialPeer && Observation == EActorPoolSubobjectObservation::Presented && bSameReplica && Value == ResetValue)
	{
		Stage = EStage::LateJoin;
		UE_LOG(LogActorPoolSubobjectProcess, Display, TEXT("ActorPoolSubobjectProcess REUSE_OBSERVED"));
		return;
	}
	if (Stage == EStage::LateJoin && &Peer == LatePeer && Observation == EActorPoolSubobjectObservation::Presented && !bSameReplica && Value == ResetValue)
	{
		UE_LOG(LogActorPoolSubobjectProcess, Display, TEXT("ActorPoolSubobjectProcess LATE_JOIN_MATCH"));
		Stage = EStage::Drain;
		if (!Service->UnregisterPool(Pool) || Service->Release(CurrentLease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Retired)
		{
			Fail(TEXT("Final drain did not retire the registered actor"));
		}
		return;
	}
	if (Stage == EStage::Drain && Observation == EActorPoolSubobjectObservation::Removed && (&Peer == InitialPeer || &Peer == LatePeer))
	{
		bInitialRemoved |= &Peer == InitialPeer;
		bLateRemoved |= &Peer == LatePeer;
		if (bInitialRemoved && bLateRemoved)
		{
			Stage = EStage::Done;
			UE_LOG(LogActorPoolSubobjectProcess, Display, TEXT("ActorPoolSubobjectProcess PASS"));
		}
		return;
	}
	Fail(TEXT("Unexpected remote subobject state"));
}

void AActorPoolSubobjectProcessGameMode::Fail(const TCHAR* Reason)
{
	Stage = EStage::Done;
	UE_LOG(LogActorPoolSubobjectProcess, Error, TEXT("ActorPoolSubobjectProcess FAIL: %s"), Reason);
}
