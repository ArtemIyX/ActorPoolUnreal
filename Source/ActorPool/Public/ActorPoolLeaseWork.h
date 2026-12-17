#pragma once

#include "ActorPoolHandle.h"
#include "Engine/TimerHandle.h"
#include "Templates/Function.h"

class AActor;
class FTimerManager;
class UActorPoolSubsystem;

class ACTORPOOL_API FActorPoolLeaseWork
{
public:
	// Callback runs on the game thread only after confirming the original lease still resolves.
	[[nodiscard]] FTimerHandle SetTimer(UActorPoolSubsystem& Service, const FActorPoolHandle& Lease, float TimeSeconds,
		bool bLoop, TFunction<void(AActor&)>&& Callback);

	void Clear(FTimerManager& Timers, const FActorPoolHandle& Lease);
	void ClearAll(FTimerManager& Timers);

private:
	static constexpr int32 MaxTimersPerLease = 8;
	using FTimerList = TArray<FTimerHandle, TInlineAllocator<MaxTimersPerLease>>;
	TMap<FActorPoolHandle, FTimerList> TimersByLease;
};
