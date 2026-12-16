#include "ActorPoolLeaseWork.h"

#include "ActorPoolSubsystem.h"
#include "Engine/World.h"
#include "TimerManager.h"

FTimerHandle FActorPoolLeaseWork::SetTimer(UActorPoolSubsystem& Service, const FActorPoolHandle& Lease, float TimeSeconds,
	bool bLoop, TFunction<void(AActor&)>&& Callback)
{
	FTimerHandle Timer;
	if (!IsInGameThread() || !Callback || !FMath::IsFinite(TimeSeconds) || TimeSeconds <= 0.0f || !Service.IsLeaseActive(Lease))
	{
		return Timer;
	}

	UWorld* World = Service.GetWorld();
	if (!World || World->bIsTearingDown)
	{
		return Timer;
	}

	FTimerManager& Timers = World->GetTimerManager();
	FTimerList& Entries = TimersByLease.FindOrAdd(Lease);
	Entries.RemoveAllSwap([&Timers](const FTimerHandle& Entry) { return !Timers.TimerExists(Entry); });
	if (Entries.Num() >= MaxTimersPerLease)
	{
		return Timer;
	}

	const TWeakObjectPtr<UActorPoolSubsystem> WeakService(&Service);
	Timers.SetTimer(Timer, [WeakService, Lease, Callback = MoveTemp(Callback)]()
	{
		if (const UActorPoolSubsystem* CurrentService = WeakService.Get())
		{
			if (AActor* Actor = CurrentService->Resolve(Lease))
			{
				Callback(*Actor);
			}
		}
	}, TimeSeconds, bLoop);

	if (Timer.IsValid())
	{
		Entries.Add(Timer);
	}
	return Timer;
}

void FActorPoolLeaseWork::Clear(FTimerManager& Timers, const FActorPoolHandle& Lease)
{
	FTimerList Entries;
	if (TimersByLease.RemoveAndCopyValue(Lease, Entries))
	{
		for (FTimerHandle& Timer : Entries)
		{
			Timers.ClearTimer(Timer);
		}
	}
}

void FActorPoolLeaseWork::ClearAll(FTimerManager& Timers)
{
	TMap<FActorPoolHandle, FTimerList> Pending = MoveTemp(TimersByLease);
	for (auto& Pair : Pending)
	{
		for (FTimerHandle& Timer : Pair.Value)
		{
			Timers.ClearTimer(Timer);
		}
	}
}
