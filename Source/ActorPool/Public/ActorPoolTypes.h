#pragma once

#include "ActorPoolHandle.h"
#include "CoreMinimal.h"
#include "Templates/SubclassOf.h"
#include "ActorPoolTypes.generated.h"

class AActor;
class APawn;
class ULevel;

UENUM(BlueprintType)
enum class EActorPoolAcquireError : uint8
{
	None,
	InvalidWorld,
	WrongThread,
	InvalidPool,
	ConfigPending,
	WorldShuttingDown,
	PoolRetiring,
	CapacityExhausted,
	BudgetExhausted,
	TypeMismatch,
	InvalidParameters,
	SpawnFailed,
	PlacementFailed,
	ActorInvalidated,
	ResetFailed,
	ReentrantOperation,
	UnsupportedMode,
	GenerationExhausted,
	InitializationFailed
};

UENUM(BlueprintType)
enum class EActorPoolReleaseResult : uint8
{
	Released,
	Retired,
	Quarantined,
	InvalidHandle,
	StaleGeneration,
	WrongWorld,
	NotActive,
	WrongThread,
	WorldShuttingDown,
	ReentrantOperation,
	ActorInvalidated,
	ResetFailed
};

UENUM(BlueprintType)
enum class EActorPoolReleaseReason : uint8
{
	Completed,
	Expired,
	Recycled,
	Drained,
	Forced,
	Invalidated,
	Trimmed,
	Shutdown
};

UENUM(BlueprintType)
enum class EActorPoolRegistrationError : uint8
{
	None,
	InvalidWorld,
	WrongThread,
	WorldShuttingDown,
	ConfigPending,
	InvalidClass,
	InvalidConfiguration,
	ConfigurationConflict,
	CapacityExhausted,
	UnsupportedMode,
	ReentrantOperation
};

UENUM(BlueprintType)
enum class EActorPoolRemovalPolicy : uint8
{
	Drain,
	Force
};

UENUM(BlueprintType)
enum class EActorPoolPlacementMode : uint8
{
	TeleportAlways,
	ValidateThenTeleport,
	AdjustOrReject
};

UENUM(BlueprintType)
enum class EActorPoolLifecycleTier : uint8
{
	ExplicitOnly,
	SafeBasic,
	Managed,
	StrictCustom
};

UENUM(BlueprintType)
enum class EActorPoolNetworkMode : uint8
{
	Local,
	ServerOnly,
	ReplicatedAuthoritative,
	PredictedCosmetic
};

UENUM(BlueprintType)
enum class EActorPoolExhaustionPolicy : uint8
{
	Reject,
	Expand,
	RecycleOldest,
	RecycleLowestPriority
};

UENUM(BlueprintType)
enum class EActorPoolClock : uint8
{
	GameTime,
	RealTime
};

UENUM(BlueprintType)
enum class EActorPoolSchedulingPriority : uint8
{
	Low,
	Normal,
	High
};

UENUM(BlueprintType)
enum class EActorPoolPrewarmMode : uint8
{
	Available,
	TotalCapacity
};

USTRUCT(BlueprintType)
struct ACTORPOOL_API FActorPoolOptions
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "0"))
	int32 MinCapacity = 0;

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "0"))
	int32 PrewarmCount = 0;

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "1"))
	int32 MaxCapacity = 256;

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "0"))
	int32 ReserveSlots = 0;

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "1"))
	int32 GrowthStep = 16;

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "0"))
	int32 TargetFree = 4;

	UPROPERTY(EditAnywhere, Category = "Capacity")
	EActorPoolExhaustionPolicy Exhaustion = EActorPoolExhaustionPolicy::Reject;

	UPROPERTY(EditAnywhere, Category = "Capacity")
	bool bAllowSynchronousGrowth = false;

	UPROPERTY(EditAnywhere, Category = "Capacity")
	bool bAdaptiveGrowth = false;

	UPROPERTY(EditAnywhere, Category = "Capacity")
	bool bAdaptiveTrim = false;

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "0"))
	double ShrinkDelaySec = 30.0;

	UPROPERTY(EditAnywhere, Category = "Capacity", meta = (ClampMin = "1"))
	int32 ShrinkStep = 8;

	UPROPERTY(EditAnywhere, Category = "Scheduling", meta = (ClampMin = "0"))
	double DefaultLifetimeSec = 0.0;

	UPROPERTY(EditAnywhere, Category = "Scheduling")
	EActorPoolClock Clock = EActorPoolClock::GameTime;

	UPROPERTY(EditAnywhere, Category = "Scheduling")
	EActorPoolSchedulingPriority Priority = EActorPoolSchedulingPriority::Normal;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	EActorPoolPlacementMode Placement = EActorPoolPlacementMode::TeleportAlways;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	EActorPoolLifecycleTier Lifecycle = EActorPoolLifecycleTier::SafeBasic;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	EActorPoolNetworkMode NetworkMode = EActorPoolNetworkMode::Local;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	bool bAllowForcedRecycle = false;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	bool bStrictReset = true;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	bool bAllowDynamicComponents = false;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	bool bPreserveBaselineScale = false;

	UPROPERTY(EditAnywhere, Category = "Lifecycle")
	FName AdapterName;

	[[nodiscard]] bool HasValidLimits() const;
	friend bool operator==(const FActorPoolOptions&, const FActorPoolOptions&) = default;
};

struct FActorPoolDefinition
{
	TSubclassOf<AActor> ActorClass;
	FName ProfileName;
	FName Scope;
	// Null selects the world's persistent level.
	ULevel* Level = nullptr;
	FActorPoolOptions Options;
};

struct FActorPoolRegistrationResult
{
	FActorPoolId Id;
	EActorPoolRegistrationError Error = EActorPoolRegistrationError::InvalidWorld;

	[[nodiscard]] bool Succeeded() const
	{
		return Error == EActorPoolRegistrationError::None && Id.IsSet();
	}
};

struct FActorPoolAcquireParams
{
	static constexpr double UseProfileLifetime = -1.0;

	FTransform Transform = FTransform::Identity;
	AActor* Owner = nullptr;
	APawn* Instigator = nullptr;
	double LifetimeSeconds = UseProfileLifetime;
	int32 RecyclePriority = 0;
};

struct FActorPoolAcquireResult
{
	FActorPoolHandle Handle;
	// Borrowed for synchronous game-thread use. Resolve the handle again after any delay.
	AActor* Actor = nullptr;
	EActorPoolAcquireError Error = EActorPoolAcquireError::InvalidPool;

	[[nodiscard]] bool Succeeded() const
	{
		return Error == EActorPoolAcquireError::None && Actor != nullptr && Handle.IsSet();
	}
};

template <typename T>
struct TActorPoolAcquireResult
{
	FActorPoolHandle Handle;
	T* Actor = nullptr;
	EActorPoolAcquireError Error = EActorPoolAcquireError::InvalidPool;

	[[nodiscard]] bool Succeeded() const
	{
		return Error == EActorPoolAcquireError::None && Actor != nullptr && Handle.IsSet();
	}
};

enum class EActorPoolCreationBudget : uint8
{
	FrameQuota,
	LoadingOverride
};

USTRUCT(BlueprintType)
struct ACTORPOOL_API FActorPoolBlueprintContext
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	FActorPoolBlueprintHandle Handle;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	FTransform Transform = FTransform::Identity;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	TObjectPtr<AActor> Owner;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	TObjectPtr<APawn> Instigator;

	UPROPERTY(BlueprintReadOnly, Category = "Actor Pool")
	EActorPoolReleaseReason ReleaseReason = EActorPoolReleaseReason::Completed;
};
