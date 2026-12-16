#pragma once

#include "CoreMinimal.h"
#include "ActorPoolReplicatedState.generated.h"

USTRUCT(BlueprintType)
struct ACTORPOOLNET_API FActorPoolReplicatedState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool|Networking")
	int64 Incarnation = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool|Networking")
	bool bActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool|Networking")
	FTransform InitialTransform = FTransform::Identity;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool|Networking")
	int32 PayloadId = 0;

	bool NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bSuccess);
	bool IsValidSnapshot() const;

	// An incarnation can transition to inactive only once. Skipped lifetimes are expected.
	bool CanReplace(const FActorPoolReplicatedState& Current) const;
};

USTRUCT()
struct ACTORPOOLNET_API FActorPoolReplicatedMotion
{
	GENERATED_BODY()

	UPROPERTY()
	int64 Incarnation = 0;

	UPROPERTY()
	int64 Sequence = 0;

	UPROPERTY()
	FTransform Transform = FTransform::Identity;

	bool NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bSuccess);
	bool IsValidSnapshot() const;
	bool CanReplace(const FActorPoolReplicatedMotion& Current) const;
	bool CanApplyTo(const FActorPoolReplicatedState& Lifetime, int64 LastAppliedSequence) const;
};

template <>
struct TStructOpsTypeTraits<FActorPoolReplicatedMotion> : public TStructOpsTypeTraitsBase2<FActorPoolReplicatedMotion>
{
	enum
	{
		WithNetSerializer = true
	};
};

template <>
struct TStructOpsTypeTraits<FActorPoolReplicatedState> : public TStructOpsTypeTraitsBase2<FActorPoolReplicatedState>
{
	enum
	{
		WithNetSerializer = true
	};
};
