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

template<>
struct TStructOpsTypeTraits<FActorPoolReplicatedState> : public TStructOpsTypeTraitsBase2<FActorPoolReplicatedState>
{
	enum
	{
		WithNetSerializer = true
	};
};
