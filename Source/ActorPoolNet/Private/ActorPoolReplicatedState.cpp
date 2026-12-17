#include "ActorPoolReplicatedState.h"

#include "Serialization/Archive.h"

bool FActorPoolReplicatedState::NetSerialize(FArchive& Ar, UPackageMap*, bool& bSuccess)
{
	FActorPoolReplicatedState Snapshot = Ar.IsSaving() ? *this : FActorPoolReplicatedState{};
	uint8 Flags = Snapshot.bActive ? 1 : 0;
	Ar << Snapshot.Incarnation;
	Ar.SerializeBits(&Flags, 1);
	Snapshot.bActive = (Flags & 1) != 0;
	if (Snapshot.bActive)
	{
		Ar << Snapshot.InitialTransform;
		Ar << Snapshot.PayloadId;
	}

	bSuccess = !Ar.IsError() && Snapshot.IsValidSnapshot();
	if (Ar.IsLoading() && bSuccess)
	{
		*this = Snapshot;
	}
	return true;
}

bool FActorPoolReplicatedState::IsValidSnapshot() const
{
	return Incarnation >= 0 && (!bActive || (Incarnation > 0 && !InitialTransform.ContainsNaN() && InitialTransform.IsRotationNormalized()));
}

bool FActorPoolReplicatedState::CanReplace(const FActorPoolReplicatedState& Current) const
{
	return IsValidSnapshot() && (Incarnation > Current.Incarnation || (Incarnation == Current.Incarnation && Current.bActive && !bActive));
}

bool FActorPoolReplicatedMotion::NetSerialize(FArchive& Ar, UPackageMap*, bool& bSuccess)
{
	FActorPoolReplicatedMotion Snapshot = Ar.IsSaving() ? *this : FActorPoolReplicatedMotion{};
	Ar << Snapshot.Incarnation;
	Ar << Snapshot.Sequence;
	const bool bEmpty = Snapshot.Incarnation == 0 && Snapshot.Sequence == 0;
	if (!bEmpty)
	{
		Ar << Snapshot.Transform;
	}

	bSuccess = !Ar.IsError() && (bEmpty || Snapshot.IsValidSnapshot());
	if (Ar.IsLoading() && bSuccess)
	{
		*this = Snapshot;
	}
	return true;
}

bool FActorPoolReplicatedMotion::IsValidSnapshot() const
{
	return Incarnation > 0 && Sequence > 0 && !Transform.ContainsNaN() && Transform.IsRotationNormalized();
}

bool FActorPoolReplicatedMotion::CanReplace(const FActorPoolReplicatedMotion& Current) const
{
	return IsValidSnapshot() && (Incarnation > Current.Incarnation || (Incarnation == Current.Incarnation && Sequence > Current.Sequence));
}

bool FActorPoolReplicatedMotion::CanApplyTo(const FActorPoolReplicatedState& Lifetime, int64 LastAppliedSequence) const
{
	return IsValidSnapshot() && Lifetime.bActive && Incarnation == Lifetime.Incarnation && Sequence > LastAppliedSequence;
}
