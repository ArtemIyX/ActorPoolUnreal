#pragma once

#include "ActorPoolScheduling/PrewarmTickets.h"
#include "ActorPoolStats.h"
#include "ActorPoolTypes.h"
#include "GameFramework/Actor.h"
#include "Engine/TimerHandle.h"
#include "Subsystems/WorldSubsystem.h"

#include "ActorPoolSubsystem.generated.h"

class IActorPoolAdapter;
class UActorPoolProfile;
namespace ActorPool::Scheduling
{
	class FCommandInbox;
}
struct FActorPoolRegistry;
struct FActorPoolRegistryDeleter
{
	void operator()(FActorPoolRegistry* Value) const;
};

UCLASS()
class ACTORPOOL_API UActorPoolSubsystem final : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	UActorPoolSubsystem();
	~UActorPoolSubsystem() override;

	void Initialize(FSubsystemCollectionBase& Collection) override;
	void Deinitialize() override;
	void OnWorldBeginPlay(UWorld& InWorld) override;
	void Tick(float DeltaTime) override;
	bool IsTickable() const override;
	bool IsTickableWhenPaused() const override { return true; }
	TStatId GetStatId() const override;

	[[nodiscard]] FActorPoolRegistrationResult RegisterPool(const FActorPoolDefinition& Definition);
	[[nodiscard]] FActorPoolRegistrationResult RegisterPool(const UActorPoolProfile& Profile);
	[[nodiscard]] FActorPoolId FindPool(const FActorPoolDefinition& Definition) const;
	[[nodiscard]] bool UnregisterPool(FActorPoolId Pool, EActorPoolRemovalPolicy Policy = EActorPoolRemovalPolicy::Drain);
	[[nodiscard]] bool RegisterAdapter(FName Name, TSharedRef<const IActorPoolAdapter> Adapter);
	[[nodiscard]] bool UnregisterAdapter(FName Name);

	[[nodiscard]] FActorPoolAcquireResult Acquire(FActorPoolId Pool, const FActorPoolAcquireParams& Params);
	[[nodiscard]] FActorPoolAcquireResult AcquireInitialized(FActorPoolId Pool, const FActorPoolAcquireParams& Params,
		TFunctionRef<bool(AActor&)> InitializeActor, const UClass* RequiredClass = nullptr);

	template <typename T>
	[[nodiscard]] TActorPoolAcquireResult<T> Acquire(FActorPoolId Pool, const FActorPoolAcquireParams& Params)
	{
		static_assert(TIsDerivedFrom<T, AActor>::IsDerived);
		const FActorPoolAcquireResult Result = AcquireInitialized(Pool, Params, [](AActor&) { return true; }, T::StaticClass());
		return {Result.Handle, static_cast<T*>(Result.Actor), Result.Error};
	}

	template <typename T, typename F>
	[[nodiscard]] FActorPoolAcquireResult AcquireInitialized(FActorPoolId Pool, const FActorPoolAcquireParams& Params, F&& InitializeActor)
	{
		static_assert(TIsDerivedFrom<T, AActor>::IsDerived);
		return AcquireInitialized(Pool, Params, [&InitializeActor](AActor& Actor)
		{
			T* Typed = Cast<T>(&Actor);
			return Typed && InitializeActor(*Typed);
		}, T::StaticClass());
	}

	[[nodiscard]] EActorPoolReleaseResult Release(const FActorPoolHandle& Lease, EActorPoolReleaseReason Reason);
	[[nodiscard]] AActor* Resolve(const FActorPoolHandle& Lease) const;
	[[nodiscard]] bool IsLeaseActive(const FActorPoolHandle& Lease) const;
	[[nodiscard]] FActorPoolHandle GetHandleForActor(const AActor& Actor) const;

	[[nodiscard]] bool ReserveMetadata(FActorPoolId Pool, int32 Count);
	[[nodiscard]] int32 PrewarmImmediate(FActorPoolId Pool, int32 Target, bool bTargetFree = true,
		EActorPoolCreationBudget Budget = EActorPoolCreationBudget::FrameQuota);
	[[nodiscard]] bool SchedulePrewarm(FActorPoolId Pool, int32 Target, bool bTargetFree = true);
	[[nodiscard]] ActorPool::Scheduling::FPrewarmTicket QueuePrewarm(FActorPoolId Pool, int32 Target, EActorPoolPrewarmMode Mode);
	[[nodiscard]] ActorPool::Scheduling::EPrewarmTicketResult PollPrewarm(ActorPool::Scheduling::FPrewarmTicket Ticket,
		ActorPool::Scheduling::FPrewarmResult& Out, bool bConsumeTerminal = false);
	[[nodiscard]] bool CancelPrewarm(ActorPool::Scheduling::FPrewarmTicket Ticket);
	[[nodiscard]] bool TrimIdle(FActorPoolId Pool, int32 Count);
	// Change the live quota inside the configured capacity range without revoking active leases.
	[[nodiscard]] bool SetMaxCapacity(FActorPoolId Pool, int32 Capacity);
	[[nodiscard]] bool RequestSelfRelease(const FActorPoolHandle& Lease, EActorPoolReleaseReason Reason);
	[[nodiscard]] bool InvalidateComponentPlan(const FActorPoolHandle& Lease);
	[[nodiscard]] FTimerHandle SetLeaseTimer(const FActorPoolHandle& Lease, float Seconds, bool bLoop,
		TFunction<void(AActor&)>&& Callback);
	[[nodiscard]] bool SetRecyclePriority(const FActorPoolHandle& Lease, int32 Priority);
	[[nodiscard]] bool SetLifetime(const FActorPoolHandle& Lease, double Duration, bool bRealTime);
	[[nodiscard]] bool AcquireBatch(FActorPoolId Pool, TConstArrayView<FActorPoolAcquireParams> Params,
		TArrayView<FActorPoolAcquireResult> OutResults);
	[[nodiscard]] bool ReleaseBatch(TConstArrayView<FActorPoolHandle> Handles, EActorPoolReleaseReason Reason,
		TArrayView<EActorPoolReleaseResult> OutResults);

	// Obtain on the game thread. The endpoint can then be used without retaining a world or subsystem.
	[[nodiscard]] TSharedPtr<ActorPool::Scheduling::FCommandInbox, ESPMode::ThreadSafe> GetDeferredEndpoint(uint64& OutWorldEpoch) const;
	[[nodiscard]] FActorPoolStats GetStats(FActorPoolId Pool) const;
	[[nodiscard]] TArray<FActorPoolId> EnumeratePools() const;
	[[nodiscard]] bool ValidatePool(FActorPoolId Pool) const;

protected:
	bool DoesSupportWorldType(EWorldType::Type WorldType) const override;

private:
	UFUNCTION()
	void OnTrackedActorEndPlay(AActor* Actor, EEndPlayReason::Type Reason);

	void OnWorldTeardown(UWorld* World);
	void PumpDeferredCommands(double Now, int32 Quota);
	EActorPoolAcquireError CreateFreeActor(FActorPoolId Pool, EActorPoolCreationBudget Budget = EActorPoolCreationBudget::FrameQuota);
	void RetireActor(FActorPoolId Pool, uint32 Slot, EActorPoolReleaseReason Reason);
	void PrepareRetirement(FActorPoolId Pool, uint32 Slot, EActorPoolReleaseReason Reason);
	EActorPoolReleaseResult ReleaseInternal(const FActorPoolHandle& Lease, EActorPoolReleaseReason Reason);

	TUniquePtr<FActorPoolRegistry, FActorPoolRegistryDeleter> Registry;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UObject>> RetainedConfigurationObjects;
	FDelegateHandle WorldTeardownDelegate;
};
