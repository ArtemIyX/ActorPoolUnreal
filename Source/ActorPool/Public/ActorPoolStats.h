#pragma once

#include "ActorPoolTypes.h"
#include "CoreMinimal.h"
#include "ActorPoolStats.generated.h"

USTRUCT(BlueprintType)
struct ACTORPOOL_API FActorPoolStats
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	FName ActorClassName;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	FName ProfileName;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	FName Scope;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	EActorPoolNetworkMode NetworkMode = EActorPoolNetworkMode::Local;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 MaxCapacity = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Live = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Reserved = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Free = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Active = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Preparing = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Releasing = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Retiring = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 Quarantined = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 PeakLive = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 PeakActive = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 SlotCapacity = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 ResidentPages = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Outstanding commands queued for this world."))
	int32 PendingCommands = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 PendingPrewarm = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int32 OverdueExpiry = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 AcquireAttempts = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 AcquireSuccesses = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Successful reuse of a previously free actor."))
	int64 WarmAcquisitions = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Successful acquire that created a physical actor."))
	int64 ColdAcquisitions = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 Misses = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 ExhaustionFailures = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 BudgetFailures = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 OtherAcquireFailures = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 ReleaseSuccesses = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 RejectedReleases = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 StaleReleases = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 ExternalDestructions = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 CreatedActors = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 RetiredActors = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 ResetFailures = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 ForcedRecycles = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Rejected inbox submissions in this world."))
	int64 DeferredQueueRejected = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	int64 ExpiredLeases = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Estimated allocation size of native metadata, in bytes."))
	int64 EstimatedMetadataBytes = 0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Scheduler elapsed time in the most recent tick, in milliseconds."))
	double SchedulerTimeMs = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Time beyond the configured soft budget in the most recent tick, in milliseconds."))
	double SchedulerOverrunMs = 0.0;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool", meta = (ToolTip = "Monotonic process time taken when the snapshot was published."))
	double SnapshotTimeSeconds = 0.0;
};
