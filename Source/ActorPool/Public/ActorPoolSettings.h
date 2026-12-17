#pragma once

#include "Engine/DeveloperSettings.h"
#include "ActorPoolSettings.generated.h"

UCLASS(Config = ActorPool, DefaultConfig, meta = (DisplayName = "Actor Pool"))
class ACTORPOOL_API UActorPoolSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category = "Capacity", meta = (ClampMin = "1"))
	int32 MaxWorldLiveActors = 4096;

	UPROPERTY(Config, EditAnywhere, Category = "Capacity", meta = (ClampMin = "1"))
	int32 MaxPools = 128;

	UPROPERTY(Config, EditAnywhere, Category = "Capacity", meta = (ClampMin = "1"))
	int32 MaxSlots = 16384;

	UPROPERTY(Config, EditAnywhere, Category = "Lifecycle")
	FVector CreationAnchor = FVector::ZeroVector;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "0"))
	double SchedulerBudgetMs = 1.0;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "1"))
	int32 MaxSpawnsPerFrame = 32;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "1"))
	int32 MaxDestroysPerFrame = 32;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "1"))
	int32 MaxExpiryPerFrame = 64;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "1"))
	int32 MaxPrewarmTickets = 128;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "0"))
	int32 InboxCapacity = 0;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "1"))
	int32 MaxDeferredPerFrame = 32;

	UPROPERTY(Config, EditAnywhere, Category = "Scheduling", meta = (ClampMin = "0.01"))
	double DeferredClaimTimeoutSeconds = 5.0;
};
