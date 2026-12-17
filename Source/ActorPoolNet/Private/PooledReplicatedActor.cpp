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
	DOREPLIFETIME(APooledReplicatedActor, PoolMotion);
}

bool APooledReplicatedActor::CanChangePoolLifetime() const
{
	return IsInGameThread() && HasAuthority() && GetWorld() && GetNetMode() != NM_Client && GetIsReplicated() && !IsActorBeingDestroyed() && !bEndingPoolPresentation;
}

bool APooledReplicatedActor::CanPublishPoolActivation() const
{
	return CanChangePoolLifetime() && !PoolLifetime.bActive && NetDormancy == DORM_Awake && PoolLifetime.Incarnation < TNumericLimits<int64>::Max() && !IsReplicatingMovement() && !GetAttachParentActor();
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

bool APooledReplicatedActor::HasActivePoolIncarnation(int64 Incarnation) const
{
	if (!CanChangePoolLifetime() || !PoolLifetime.bActive || Incarnation != PoolLifetime.Incarnation)
	{
		return false;
	}
	const UActorPoolSubsystem* Subsystem = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	return Subsystem && Subsystem->GetHandleForActor(*this).IsSet();
}

bool APooledReplicatedActor::IsCurrentPoolAction(int64 Incarnation, const APlayerController& Requester)
{
	if (!HasActivePoolIncarnation(Incarnation) || Requester.GetWorld() != GetWorld())
	{
		return false;
	}
	const UPlayer* OwningPlayer = GetNetOwningPlayer();
	return OwningPlayer && OwningPlayer == Requester.Player.Get();
}

bool APooledReplicatedActor::SetVersionedPoolTransform(int64 Incarnation, const FTransform& Transform)
{
	if (!bEnableVersionedMotion || bUpdatingAuthorityMotion || !HasActivePoolIncarnation(Incarnation) || NetDormancy != DORM_Awake || IsReplicatingMovement() || GetAttachParentActor() || !GetRootComponent())
	{
		return false;
	}
	const int64 PriorSequence = PoolMotion.Incarnation == Incarnation ? PoolMotion.Sequence : 0;
	if (PriorSequence == TNumericLimits<int64>::Max())
	{
		return false;
	}
	FActorPoolReplicatedMotion Candidate;
	Candidate.Incarnation = Incarnation;
	Candidate.Sequence = PriorSequence + 1;
	Candidate.Transform = Transform;
	if (!Candidate.IsValidSnapshot())
	{
		return false;
	}

	TGuardValue<bool> UpdateGuard(bUpdatingAuthorityMotion, true);
	if (!SetActorTransform(Transform, false, nullptr, ETeleportType::TeleportPhysics) || !HasActivePoolIncarnation(Incarnation))
	{
		return false;
	}
	Candidate.Transform = GetActorTransform();
	if (!Candidate.IsValidSnapshot())
	{
		return false;
	}
	PoolMotion = Candidate;
	ForceNetUpdate();
	return true;
}

int64 APooledReplicatedActor::GetPoolIncarnation() const
{
	return HasAuthority() ? PoolLifetime.Incarnation : LatestReceived.Incarnation;
}

bool APooledReplicatedActor::IsCurrentPoolPresentation(int64 Incarnation) const
{
	return !HasAuthority() && !bEndingPoolPresentation && Incarnation > 0 && PresentedIncarnation == Incarnation && LatestReceived.bActive && LatestReceived.Incarnation == Incarnation;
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
		OnRep_PoolMotion();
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

void APooledReplicatedActor::OnRep_PoolMotion()
{
	if (HasAuthority() || bEndingPoolPresentation || !bEnableVersionedMotion || PoolMotion.Incarnation < LatestReceived.Incarnation || !PoolMotion.CanReplace(LatestReceivedMotion))
	{
		return;
	}
	LatestReceivedMotion = PoolMotion;
	RetryPoolPresentation();
}

void APooledReplicatedActor::ApplyCurrentPoolMotion(const FActorPoolReplicatedState& Snapshot)
{
	const FActorPoolReplicatedMotion Motion = LatestReceivedMotion;
	if (Motion.CanApplyTo(Snapshot, PresentedMotionSequence) && GetRootComponent() && SetActorTransform(Motion.Transform, false, nullptr, ETeleportType::TeleportPhysics) && IsCurrentPoolPresentation(Snapshot.Incarnation))
	{
		PresentedMotionSequence = Motion.Sequence;
	}
}

void APooledReplicatedActor::RetryPoolPresentation()
{
	if (!IsInGameThread() || HasAuthority() || bEndingPoolPresentation || bUpdatingPoolPresentation || !HasActorBegunPlay() || IsActorBeingDestroyed())
	{
		return;
	}

	TGuardValue<bool> UpdateGuard(bUpdatingPoolPresentation, true);
	const FActorPoolReplicatedState Snapshot = LatestReceived;
	if (PresentedIncarnation != 0 && (!Snapshot.bActive || Snapshot.Incarnation != PresentedIncarnation))
	{
		QuiescePoolPresentation();
	}

	if (IsCurrentPoolPresentation(Snapshot.Incarnation))
	{
		ApplyCurrentPoolMotion(Snapshot);
		return;
	}

	if (!IsValid(this) || IsActorBeingDestroyed() || bEndingPoolPresentation || !Snapshot.bActive || !CanPresentPoolLifetime(Snapshot))
	{
		return;
	}

	if (!IsValid(this) || IsActorBeingDestroyed() || bEndingPoolPresentation || LatestReceived.Incarnation != Snapshot.Incarnation || !LatestReceived.bActive)
	{
		return;
	}
	const FActorPoolReplicatedMotion Motion = LatestReceivedMotion;
	const bool bHasMotion = Motion.CanApplyTo(Snapshot, 0);
	const FTransform& Pose = bHasMotion ? Motion.Transform : Snapshot.InitialTransform;
	if (GetRootComponent() && !SetActorTransform(Pose, false, nullptr, ETeleportType::TeleportPhysics))
	{
		return;
	}
	if (!IsValid(this) || IsActorBeingDestroyed() || bEndingPoolPresentation || LatestReceived.Incarnation != Snapshot.Incarnation || !LatestReceived.bActive)
	{
		return;
	}

	PresentedIncarnation = Snapshot.Incarnation;
	PresentedMotionSequence = bHasMotion ? Motion.Sequence : 0;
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
	PresentedMotionSequence = 0;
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
