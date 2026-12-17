#include "PooledReplicatedSubobjectActor.h"

#include "ActorPoolSubsystem.h"
#include "Components/SceneComponent.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"

bool FActorPoolSubobjectState::IsValidSnapshot() const
{
	return bActive ? Incarnation > 0 : Incarnation >= 0 && Value == 0;
}

bool FActorPoolSubobjectState::NetSerialize(FArchive& Ar, UPackageMap*, bool& bSuccess)
{
	FActorPoolSubobjectState Wire = Ar.IsSaving() ? *this : FActorPoolSubobjectState{};
	const bool bValidBeforeWrite = !Ar.IsSaving() || Wire.IsValidSnapshot();
	uint8 ActiveBit = Wire.bActive ? 1 : 0;
	Ar << Wire.Incarnation;
	Ar.SerializeBits(&ActiveBit, 1);
	Wire.bActive = ActiveBit != 0;
	if (Wire.bActive)
	{
		Ar << Wire.Value;
	}
	bSuccess = bValidBeforeWrite && !Ar.IsError() && Wire.IsValidSnapshot();
	if (Ar.IsLoading() && bSuccess)
	{
		*this = Wire;
	}
	return true;
}

bool FActorPoolSubobjectState::CanReplace(const FActorPoolSubobjectState& Current) const
{
	return IsValidSnapshot() && Incarnation > 0 && (Incarnation > Current.Incarnation || (Incarnation == Current.Incarnation && Current.bActive && !bActive));
}

bool FActorPoolSubobjectState::CanPresent(int64 ActiveIncarnation) const
{
	return bActive && Incarnation > 0 && Incarnation == ActiveIncarnation;
}

bool FActorPoolSubobjectState::TryGetValue(int64 ActiveIncarnation, int32& OutValue) const
{
	if (!CanPresent(ActiveIncarnation))
	{
		return false;
	}
	OutValue = Value;
	return true;
}

bool UActorPoolVersionedSubobject::IsSupportedForNetworking() const
{
	return true;
}

void UActorPoolVersionedSubobject::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UActorPoolVersionedSubobject, ReplicatedState);
}

void UActorPoolVersionedSubobject::OnRep_State()
{
	if (ReplicatedState.CanReplace(LatestReceived))
	{
		LatestReceived = ReplicatedState;
		if (APooledReplicatedSubobjectActor* Owner = GetTypedOuter<APooledReplicatedSubobjectActor>())
		{
			Owner->NotifySubobjectState(*this);
		}
	}
}

APooledReplicatedSubobjectActor::APooledReplicatedSubobjectActor()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	bReplicateUsingRegisteredSubObjectList = true;
}

bool APooledReplicatedSubobjectActor::HasSupportedAwakeBackend() const
{
	if (!HasAuthority() || !GetIsReplicated() || !IsUsingRegisteredSubObjectList() || NetDormancy != DORM_Awake || bEnableVersionedMotion
		|| IsReplicatingMovement() || GetAttachParentActor() || !GetWorld())
	{
		return false;
	}
	const UNetDriver* Driver = GetWorld()->GetNetDriver();
	if (Driver)
	{
		return Driver->IsServer() && !Driver->IsUsingIrisReplication() && !Driver->GetReplicationDriver();
	}
	return GetNetMode() == NM_Standalone;
}

void APooledReplicatedSubobjectActor::BeginPlay()
{
	Super::BeginPlay();
	if (HasSupportedAwakeBackend() && IsValid(this) && !IsActorBeingDestroyed())
	{
		Subobject = NewObject<UActorPoolVersionedSubobject>(this);
		AddReplicatedSubObject(Subobject);
	}
}

void APooledReplicatedSubobjectActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (HasAuthority() && Subobject && IsReplicatedSubObjectRegistered(Subobject))
	{
		RemoveReplicatedSubObject(Subobject);
	}
	Subobject = nullptr;
	Super::EndPlay(EndPlayReason);
}

const UObject* APooledReplicatedSubobjectActor::GetRegisteredPoolSubobject() const
{
	return HasAuthority() && IsValid(Subobject.Get()) && IsReplicatedSubObjectRegistered(Subobject) ? Subobject.Get() : nullptr;
}

bool APooledReplicatedSubobjectActor::PublishPoolSubobject(const FActorPoolHandle& Lease, int32 Value)
{
	if (!IsInGameThread() || !HasSupportedAwakeBackend() || !GetRegisteredPoolSubobject())
	{
		return false;
	}

	const UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || Service->Resolve(Lease) != this)
	{
		return false;
	}

	const FActorPoolSubobjectState Candidate{ GetPoolIncarnation(), Value, true };
	if (!Candidate.CanReplace(Subobject->ReplicatedState))
	{
		return false;
	}

	Subobject->ReplicatedState = Candidate;
	ForceNetUpdate();
	return true;
}

bool APooledReplicatedSubobjectActor::ResetForRelease_Implementation(const FActorPoolBlueprintContext&)
{
	if (!HasSupportedAwakeBackend() || !GetRegisteredPoolSubobject())
	{
		return false;
	}

	const FActorPoolSubobjectState Inactive{ GetPoolIncarnation(), 0, false };
	if (Inactive.CanReplace(Subobject->ReplicatedState))
	{
		Subobject->ReplicatedState = Inactive;
		ForceNetUpdate();
	}
	return true;
}

void APooledReplicatedSubobjectActor::OnSubobjectCreatedFromReplication(UObject* NewSubobject)
{
	Super::OnSubobjectCreatedFromReplication(NewSubobject);
	if (!HasAuthority() && !Subobject)
	{
		UActorPoolVersionedSubobject* Replica = Cast<UActorPoolVersionedSubobject>(NewSubobject);
		if (Replica && Replica->GetOuter() == this)
		{
			Subobject = Replica;
		}
	}
}

void APooledReplicatedSubobjectActor::OnSubobjectDestroyFromReplication(UObject* RemovedSubobject)
{
	if (!HasAuthority() && RemovedSubobject == Subobject.Get())
	{
		Subobject = nullptr;
	}
	Super::OnSubobjectDestroyFromReplication(RemovedSubobject);
}

bool APooledReplicatedSubobjectActor::CanPresentPoolLifetime_Implementation(const FActorPoolReplicatedState& Snapshot) const
{
	return IsValid(Subobject.Get()) && Subobject->LatestReceived.CanPresent(Snapshot.Incarnation)
		&& Super::CanPresentPoolLifetime_Implementation(Snapshot);
}

void APooledReplicatedSubobjectActor::NotifySubobjectState(const UActorPoolVersionedSubobject& Source)
{
	if (!HasAuthority() && Subobject.Get() == &Source)
	{
		RetryPoolPresentation();
	}
}

bool APooledReplicatedSubobjectActor::TryGetPresentedSubobjectValue(int64 Incarnation, int32& OutValue) const
{
	return IsInGameThread() && IsCurrentPoolPresentation(Incarnation) && IsValid(Subobject.Get())
		&& Subobject->LatestReceived.TryGetValue(Incarnation, OutValue);
}
