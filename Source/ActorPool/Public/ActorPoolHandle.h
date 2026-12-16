#pragma once

#include <bit>

#include "CoreMinimal.h"
#include "ActorPoolHandle.generated.h"

struct FActorPoolId
{
	uint64 WorldEpoch = 0;
	uint32 Value = 0;

	[[nodiscard]] bool IsSet() const { return WorldEpoch != 0 && Value != 0; }
	friend bool operator==(const FActorPoolId&, const FActorPoolId&) = default;
};

struct FActorPoolHandle
{
	uint64 WorldEpoch = 0;
	uint64 Generation = 0;
	uint32 PoolId = 0;
	uint32 SlotIndex = MAX_uint32;

	[[nodiscard]] bool IsSet() const
	{
		return WorldEpoch != 0 && Generation != 0 && PoolId != 0 && SlotIndex != MAX_uint32;
	}

	friend bool operator==(const FActorPoolHandle&, const FActorPoolHandle&) = default;

	friend uint32 GetTypeHash(const FActorPoolHandle& Handle)
	{
		return HashCombineFast(
			HashCombineFast(::GetTypeHash(Handle.WorldEpoch), ::GetTypeHash(Handle.Generation)),
			HashCombineFast(::GetTypeHash(Handle.PoolId), ::GetTypeHash(Handle.SlotIndex)));
	}
};

USTRUCT(BlueprintType, meta = (DisableSplitPin))
struct ACTORPOOL_API FActorPoolBlueprintHandle
{
	GENERATED_BODY()

	[[nodiscard]] static FActorPoolBlueprintHandle FromNative(const FActorPoolHandle& Handle)
	{
		FActorPoolBlueprintHandle Result;
		Result.WorldEpoch = std::bit_cast<int64>(Handle.WorldEpoch);
		Result.Generation = std::bit_cast<int64>(Handle.Generation);
		Result.PoolId = std::bit_cast<int32>(Handle.PoolId);
		Result.SlotIndex = std::bit_cast<int32>(Handle.SlotIndex);
		return Result;
	}

	[[nodiscard]] FActorPoolHandle ToNative() const
	{
		return {
			std::bit_cast<uint64>(WorldEpoch),
			std::bit_cast<uint64>(Generation),
			std::bit_cast<uint32>(PoolId),
			std::bit_cast<uint32>(SlotIndex)
		};
	}

private:
	UPROPERTY(Transient, NotReplicated)
	int64 WorldEpoch = 0;

	UPROPERTY(Transient, NotReplicated)
	int64 Generation = 0;

	UPROPERTY(Transient, NotReplicated)
	int32 PoolId = 0;

	UPROPERTY(Transient, NotReplicated)
	int32 SlotIndex = INDEX_NONE;
};
