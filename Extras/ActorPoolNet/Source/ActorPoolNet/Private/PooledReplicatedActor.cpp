#include "PooledReplicatedActor.h"

#include "ActorPoolSubsystem.h"
#include "Engine/Player.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Net/UnrealNetwork.h"
#include "Templates/UnrealTemplate.h"

APooledReplicatedActor::APooledReplicatedActor()
{
	bReplicates = true;
	NetDormancy = DORM_Awake;
	SetActorEnableCollision(false);
	SetReplicatingMovement(false);
}

void APooledReplicatedActor::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	// A separately replicated visibility bit could enable presentation before the snapshot arrives.
	ResetReplicatedLifetimeProperty(StaticClass(), AActor::StaticClass(), GetHiddenPropertyName(),
		COND_Never, OutLifetimeProps);
	DOREPLIFETIME(APooledReplicatedActor, PoolLifetime);
}

bool APooledReplicatedActor::CanChangePoolLifetime() const
{
	return IsInGameThread() && HasAuthority() && GetWorld() && GetNetMode() != NM_Client &&
		GetIsReplicated() && !IsActorBeingDestroyed() && !bEndingPoolPresentation;
}

bool APooledReplicatedActor::CanPublishPoolActivation() const
{
	return CanChangePoolLifetime() && !PoolLifetime.bActive && NetDormancy == DORM_Awake &&
		PoolLifetime.Incarnation < TNumericLimits<int64>::Max() && !IsReplicatingMovement() && !GetAttachParentActor();
}

bool APooledReplicatedActor::BeginPreparingPoolPayload()
{
	if (bPreparingPayload || !CanPublishPoolActivation())
	{
		return false;
	}
	PreparedPayloadId = 0;
	bPreparingPayload = true;
	return true;
}

bool APooledReplicatedActor::SetPreparedPoolPayload(int32 PayloadId)
{
	if (!bPreparingPayload || !CanPublishPoolActivation())
	{
		return false;
	}
	PreparedPayloadId = PayloadId;
	return true;
}

bool APooledReplicatedActor::PublishPreparedPoolActivation()
{
	if (!bPreparingPayload || !CanPublishPoolActivation())
	{
		return false;
	}

	FActorPoolReplicatedState Candidate;
	Candidate.Incarnation = PoolLifetime.Incarnation + 1;
	Candidate.bActive = true;
	Candidate.InitialTransform = GetActorTransform();
	Candidate.PayloadId = PreparedPayloadId;
	if (!Candidate.IsValidSnapshot())
	{
		return false;
	}

	SetNetDormancy(DORM_Awake);
	PoolLifetime = Candidate;
	bPreparingPayload = false;
	PreparedPayloadId = 0;
	ForceNetUpdate();
	return true;
}

bool APooledReplicatedActor::PublishPoolRelease()
{
	if (!CanChangePoolLifetime())
	{
		return false;
	}
	bPreparingPayload = false;
	PreparedPayloadId = 0;
	SetNetDormancy(DORM_Awake);
	if (!PoolLifetime.bActive)
	{
		return true;
	}
	PoolLifetime.bActive = false;
	PoolLifetime.InitialTransform = FTransform::Identity;
	PoolLifetime.PayloadId = 0;
	ForceNetUpdate();
	return true;
}

bool APooledReplicatedActor::IsCurrentPoolAction(int64 Incarnation, const APlayerController& Requester)
{
	if (!CanChangePoolLifetime() || !PoolLifetime.bActive || Incarnation != PoolLifetime.Incarnation ||
		Requester.GetWorld() != GetWorld())
	{
		return false;
	}

	const UActorPoolSubsystem* Subsystem = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Subsystem || !Subsystem->GetHandleForActor(*this).IsSet())
	{
		return false;
	}
	const UPlayer* OwningPlayer = GetNetOwningPlayer();
	return OwningPlayer && OwningPlayer == Requester.Player.Get();
}

int64 APooledReplicatedActor::GetPoolIncarnation() const
{
	return HasAuthority() ? PoolLifetime.Incarnation : LatestReceived.Incarnation;
}

bool APooledReplicatedActor::IsCurrentPoolPresentation(int64 Incarnation) const
{
	return !HasAuthority() && !bEndingPoolPresentation && Incarnation > 0 &&
		PresentedIncarnation == Incarnation && LatestReceived.bActive && LatestReceived.Incarnation == Incarnation;
}

void APooledReplicatedActor::PostNetInit()
{
	if (!HasAuthority())
	{
		SetActorHiddenInGame(true);
		SetActorEnableCollision(false);
	}
	Super::PostNetInit();
}

void APooledReplicatedActor::BeginPlay()
{
	Super::BeginPlay();
	if (!HasAuthority() && IsValid(this) && !IsActorBeingDestroyed())
	{
		SetActorEnableCollision(false);
		OnRep_PoolLifetime();
		RetryPoolPresentation();
	}
}

void APooledReplicatedActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	bEndingPoolPresentation = true;
	if (!HasAuthority())
	{
		QuiescePoolPresentation();
	}
	Super::EndPlay(EndPlayReason);
}

void APooledReplicatedActor::OnRep_PoolLifetime()
{
	if (HasAuthority() || bEndingPoolPresentation || !PoolLifetime.CanReplace(LatestReceived))
	{
		return;
	}
	LatestReceived = PoolLifetime;
	RetryPoolPresentation();
}

void APooledReplicatedActor::RetryPoolPresentation()
{
	if (!IsInGameThread() || HasAuthority() || bEndingPoolPresentation || bUpdatingPoolPresentation ||
		!HasActorBegunPlay() || IsActorBeingDestroyed())
	{
		return;
	}

	TGuardValue<bool> UpdateGuard(bUpdatingPoolPresentation, true);
	const FActorPoolReplicatedState Snapshot = LatestReceived;
	if (PresentedIncarnation != 0 && (!Snapshot.bActive || Snapshot.Incarnation != PresentedIncarnation))
	{
		QuiescePoolPresentation();
	}

	if (!IsValid(this) || IsActorBeingDestroyed() || bEndingPoolPresentation || !Snapshot.bActive ||
		PresentedIncarnation != 0 || !CanPresentPoolLifetime(Snapshot))
	{
		return;
	}

	if (!IsValid(this) || IsActorBeingDestroyed() || bEndingPoolPresentation ||
		LatestReceived.Incarnation != Snapshot.Incarnation || !LatestReceived.bActive)
	{
		return;
	}
	if (GetRootComponent() && !SetActorTransform(Snapshot.InitialTransform, false, nullptr, ETeleportType::TeleportPhysics))
	{
		return;
	}
	if (!IsValid(this) || IsActorBeingDestroyed() || bEndingPoolPresentation ||
		LatestReceived.Incarnation != Snapshot.Incarnation || !LatestReceived.bActive)
	{
		return;
	}

	PresentedIncarnation = Snapshot.Incarnation;
	SetActorHiddenInGame(false);
	if (IsValid(this) && !IsActorBeingDestroyed() && IsCurrentPoolPresentation(Snapshot.Incarnation))
	{
		OnPresentPoolLifetime(Snapshot);
	}
}

void APooledReplicatedActor::QuiescePoolPresentation()
{
	const int64 PriorIncarnation = PresentedIncarnation;
	PresentedIncarnation = 0;
	SetActorHiddenInGame(true);
	if (PriorIncarnation != 0 && IsValid(this))
	{
		OnQuiescePoolLifetime(PriorIncarnation);
	}
}

bool APooledReplicatedActor::CanPresentPoolLifetime_Implementation(const FActorPoolReplicatedState&) const
{
	return true;
}
