#include "ActorPoolSubsystem.h"

#include "ActorPoolAdapter.h"
#include "ActorPoolCore/PoolStorage.h"
#include "ActorPoolCore/RecycleIndex.h"
#include "ActorPoolLeaseWork.h"
#include "ActorPoolProfile.h"
#include "ActorPoolSettings.h"
#include "ActorPoolScheduling/CommandInbox.h"
#include "ActorPoolScheduling/ExpiryQueue.h"
#include "ActorPoolScheduling/FairReadyQueue.h"
#include "CoreGlobals.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "HAL/PlatformTime.h"
#include "Lifecycle/ActivationPlan.h"
#include "Lifecycle/ActorFactory.h"
#include "Misc/ScopeExit.h"
#include "UObject/ObjectKey.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPool, Log, All);
CSV_DEFINE_CATEGORY(ActorPool, false);

namespace
{
	using namespace ActorPool::Core;
	using ActorPool::Lifecycle::FActivationPlan;
	using namespace ActorPool::Scheduling;

	uint64 LastWorldEpoch = 0;

	constexpr uint64 IssueWorldEpoch(uint64& LastEpoch)
	{
		if (LastEpoch == MAX_uint64)
		{
			return 0;
		}
		return ++LastEpoch;
	}

	static_assert([] {
		uint64 FreshEpoch = 0;
		uint64 NearExhaustion = MAX_uint64 - 2;
		return IssueWorldEpoch(FreshEpoch) == 1 && IssueWorldEpoch(NearExhaustion) == MAX_uint64 - 1
			&& IssueWorldEpoch(NearExhaustion) == MAX_uint64 && IssueWorldEpoch(NearExhaustion) == 0
			&& IssueWorldEpoch(NearExhaustion) == 0 && NearExhaustion == MAX_uint64;
	}());

	struct FPoolKey
	{
		FObjectKey Class;
		FName Profile;
		FName Scope;
		FObjectKey Level;

		friend bool operator==(const FPoolKey&, const FPoolKey&) = default;
		friend uint32 GetTypeHash(const FPoolKey& Key)
		{
			return HashCombineFast(HashCombineFast(GetTypeHash(Key.Class), GetTypeHash(Key.Profile)),
				HashCombineFast(GetTypeHash(Key.Scope), GetTypeHash(Key.Level)));
		}
	};

	struct FSlotLocation
	{
		uint32 Pool;
		FSlotIndex Slot;
	};

	struct FActorRecord
	{
		TWeakObjectPtr<AActor> Actor;
		FObjectKey Key;
		FActivationPlan Plan;
		FLease PreparingLease;
		FLease QuarantinedLease;
		double FreeSince = 0.0;
		bool bDeferredRelease = false;
		EActorPoolReleaseReason DeferredReason = EActorPoolReleaseReason::Completed;
		bool bInvalidated = false;
		bool bRetirementStarted = false;
		bool bDestroyQueued = false;
	};

	struct FRegisteredPool
	{
		FRegisteredPool(FActorPoolDefinition InDefinition, const FPoolKey& InKey, uint32 Capacity, FAdmissionBudget& Budget)
			: Definition(MoveTemp(InDefinition)), Key(InKey), Storage(Capacity, &Budget)
		{
			Storage.SetLiveLimit(Definition.Options.MaxCapacity);
			const auto& Options = Definition.Options;
			if (Options.bAllowForcedRecycle && (Options.Exhaustion == EActorPoolExhaustionPolicy::RecycleOldest || Options.Exhaustion == EActorPoolExhaustionPolicy::RecycleLowestPriority))
			{
				Recycle = MakeUnique<FRecycleIndex>(Options.Exhaustion == EActorPoolExhaustionPolicy::RecycleOldest
						? ERecycleOrder::Oldest
						: ERecycleOrder::LowestPriority);
			}
		}

		bool NeedsQuotaTrim() const
		{
			const FCounts Counts = Storage.GetCounts();
			return Counts.GetLive() - Counts.Retiring > Storage.GetLiveLimit();
		}

		FActorPoolDefinition Definition;
		FPoolKey Key;
		FSlotStorage Storage;
		TUniquePtr<FRecycleIndex> Recycle;
		FRecycleIndex FreeOrder{ ERecycleOrder::Oldest };
		TWeakObjectPtr<UActorPoolProfile> Profile;
		TWeakObjectPtr<ULevel> Level;
		int32 PrewarmTarget = 0;
		int32 TrimRemaining = 0;
		bool bExplicitTrim = false;
		bool bTrimWaiting = false;
		int32 NextFence = 0;
		bool bTargetFree = true;
		bool bHasPendingTickets = false;
		TSharedPtr<const IActorPoolAdapter> Provider;
		TMap<FSlotIndex, FActorRecord> Actors;
		TArray<FSlotIndex> PendingFences;
		TArray<FSlotIndex> PendingDestruction;
		FActorPoolStats Stats;
		bool bDraining = false;
		bool bForceDrain = false;
	};

	FLease ToNative(const FActorPoolHandle& Handle)
	{
		return { Handle.SlotIndex, Handle.Generation };
	}

	FActorPoolHandle MakeHandle(FActorPoolId Id, FLease Lease)
	{
		return { Id.WorldEpoch, Lease.Generation, Id.Value, Lease.Slot };
	}

	FActorPoolAcquireResult FailAcquire(EActorPoolAcquireError Error)
	{
		FActorPoolAcquireResult Result;
		Result.Error = Error;
		return Result;
	}
} // namespace

struct FActorPoolRegistry
{
	explicit FActorPoolRegistry(uint64 InEpoch, uint32 WorldLimit)
		: Epoch(InEpoch), Budget(WorldLimit), Expiry(WorldLimit), Ready(FMath::Max(1, GetDefault<UActorPoolSettings>()->MaxPools)), TrimWake(FMath::Max(1, GetDefault<UActorPoolSettings>()->MaxPools)), Prewarm(InEpoch, FMath::Max(1, GetDefault<UActorPoolSettings>()->MaxPrewarmTickets))
	{
		Invalidations.Reserve(WorldLimit);
	}

	FRegisteredPool* Find(FActorPoolId Id) const
	{
		const TUniquePtr<FRegisteredPool>* Pool = Pools.Find(Id.Value);
		return Id.WorldEpoch == Epoch && !bClosing && Pool ? Pool->Get() : nullptr;
	}

	FRegisteredPool* Find(const FActorPoolHandle& Handle) const
	{
		return Find(FActorPoolId{ Handle.WorldEpoch, Handle.PoolId });
	}

	void BeginFrame()
	{
		if (OperationFrame != GFrameCounter)
		{
			OperationFrame = GFrameCounter;
			CreatesThisFrame = 0;
			DestroysThisFrame = 0;
		}
	}

	void FlushInvalidations()
	{
		for (const FSlotLocation& Location : Invalidations)
		{
			if (TUniquePtr<FRegisteredPool>* Pool = Pools.Find(Location.Pool))
			{
				const FLease Lease = (*Pool)->Storage.GetActiveLease(Location.Slot);
				if (Lease.Generation)
				{
					Expiry.Remove({ Location.Pool, Location.Slot, Lease.Generation });
					if ((*Pool)->Recycle)
					{
						static_cast<void>((*Pool)->Recycle->Remove(Lease));
					}
				}
				static_cast<void>((*Pool)->FreeOrder.Remove({ Location.Slot, 1 }));
				if (const FActorRecord* Record = (*Pool)->Actors.Find(Location.Slot))
				{
					Reverse.Remove(Record->Key);
					if (Record->bDestroyQueued)
					{
						(*Pool)->PendingDestruction.RemoveSingleSwap(Location.Slot, EAllowShrinking::No);
					}
					if (Record->QuarantinedLease.Generation)
					{
						(*Pool)->PendingFences.RemoveSingleSwap(Location.Slot, EAllowShrinking::No);
					}
				}
				static_cast<void>((*Pool)->Storage.Retire(Location.Slot));
				static_cast<void>((*Pool)->Storage.ConfirmRemoved(Location.Slot));
				(*Pool)->Actors.Remove(Location.Slot);
			}
		}
		Invalidations.Reset();
	}

	const uint64 Epoch;
	FAdmissionBudget Budget;
	FExpiryQueue Expiry;
	FFairReadyQueue Ready;
	FExpiryQueue TrimWake;
	FPrewarmTickets Prewarm;
	TMap<uint32, TUniquePtr<FRegisteredPool>> Pools;
	TMap<FPoolKey, uint32> Keys;
	TMap<FObjectKey, FSlotLocation> Reverse;
	TMap<FName, TSharedRef<const IActorPoolAdapter>> Providers;
	TArray<FSlotLocation> Invalidations;
	uint32 LastPool = 0;
	FActorPoolLeaseWork LeaseWork;
	TSharedPtr<FCommandInbox, ESPMode::ThreadSafe> Inbox;
	uint32 ResidentSlots = 0;
	uint64 OperationFrame = MAX_uint64;
	int32 CreatesThisFrame = 0;
	int32 DestroysThisFrame = 0;
	EClock NextExpiryClock = EClock::Game;
	double LastSchedulerMs = 0.0;
	double LastSchedulerOverrunMs = 0.0;
	bool bMutating = false;
	bool bWorldReady = false;
	bool bClosing = false;
};

void FActorPoolRegistryDeleter::operator()(FActorPoolRegistry* Value) const
{
	delete Value;
}

UActorPoolSubsystem::UActorPoolSubsystem() = default;
UActorPoolSubsystem::~UActorPoolSubsystem() = default;

bool UActorPoolSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UActorPoolSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const uint64 Epoch = IssueWorldEpoch(LastWorldEpoch);
	if (Epoch == 0)
	{
		UE_LOG(LogActorPool, Error, TEXT("ActorPool world identity exhausted"));
		return;
	}
	const UActorPoolSettings& Settings = *GetDefault<UActorPoolSettings>();
	Registry.Reset(new FActorPoolRegistry(Epoch, FMath::Max(1, Settings.MaxWorldLiveActors)));
	if (Settings.InboxCapacity > 0)
	{
		Registry->Inbox = MakeShared<FCommandInbox, ESPMode::ThreadSafe>(Registry->Epoch, Settings.InboxCapacity);
	}
	WorldTeardownDelegate = FWorldDelegates::OnWorldBeginTearDown.AddUObject(this, &ThisClass::OnWorldTeardown);
}

void UActorPoolSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (Registry && !Registry->bClosing)
	{
		Registry->bWorldReady = true;
	}
}

void UActorPoolSubsystem::OnWorldTeardown(UWorld* World)
{
	if (Registry && World == GetWorld())
	{
		Registry->bClosing = true;
		Registry->Prewarm.Close(GFrameCounter);
		if (Registry->Inbox)
		{
			Registry->Inbox->Close(FPlatformTime::Seconds());
		}
		Registry->LeaseWork.ClearAll(World->GetTimerManager());
	}
}

void UActorPoolSubsystem::Deinitialize()
{
	FWorldDelegates::OnWorldBeginTearDown.Remove(WorldTeardownDelegate);
	if (Registry)
	{
		Registry->bClosing = true;
		Registry->Prewarm.Close(GFrameCounter);
		if (Registry->Inbox)
		{
			Registry->Inbox->Close(FPlatformTime::Seconds());
		}
		if (UWorld* World = GetWorld())
		{
			Registry->LeaseWork.ClearAll(World->GetTimerManager());
		}
		for (const auto& Entry : Registry->Reverse)
		{
			const TUniquePtr<FRegisteredPool>* Pool = Registry->Pools.Find(Entry.Value.Pool);
			const FActorRecord* Record = Pool ? (*Pool)->Actors.Find(Entry.Value.Slot) : nullptr;
			if (AActor* Actor = Record ? Record->Actor.Get() : nullptr)
			{
				Actor->OnEndPlay.RemoveDynamic(this, &ThisClass::OnTrackedActorEndPlay);
			}
		}
		if (!Registry->bMutating)
		{
			Registry.Reset();
		}
	}
	RetainedConfigurationObjects.Reset();
	Super::Deinitialize();
}

TStatId UActorPoolSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UActorPoolSubsystem, STATGROUP_Tickables);
}

bool UActorPoolSubsystem::RegisterAdapter(FName Name, TSharedRef<const IActorPoolAdapter> Adapter)
{
	if (!IsInGameThread() || !Registry || Registry->bClosing || Registry->bMutating || Name.IsNone() || Registry->Providers.Contains(Name))
	{
		return false;
	}
	Registry->Providers.Add(Name, MoveTemp(Adapter));
	return true;
}

bool UActorPoolSubsystem::UnregisterAdapter(FName Name)
{
	if (!IsInGameThread() || !Registry || Registry->bMutating)
	{
		return false;
	}
	const auto* Provider = Registry->Providers.Find(Name);
	if (!Provider)
	{
		return false;
	}
	for (const auto& Entry : Registry->Pools)
	{
		if (Entry.Value->Provider.Get() == &Provider->Get())
		{
			return false;
		}
	}
	return Registry->Providers.Remove(Name) != 0;
}

namespace
{
	FPoolKey MakeKey(const FActorPoolDefinition& Definition, const UWorld& World)
	{
		const ULevel* Level = Definition.Level ? Definition.Level : World.PersistentLevel.Get();
		return { FObjectKey(Definition.ActorClass.Get()), Definition.ProfileName, Definition.Scope, FObjectKey(Level) };
	}

	FActorPoolRegistrationResult FailRegistration(EActorPoolRegistrationError Error)
	{
		return { {}, Error };
	}

	bool ReserveSlots(FActorPoolRegistry& Registry, FRegisteredPool& Pool, uint32 Requested)
	{
		const uint32 Existing = Pool.Storage.GetCapacity();
		if (Requested <= Existing)
		{
			return true;
		}
		const uint32 PoolLimit = Pool.Definition.Options.MaxCapacity;
		const uint32 WorldLimit = FMath::Max(1, GetDefault<UActorPoolSettings>()->MaxSlots);
		if (Requested > PoolLimit || Requested > WorldLimit)
		{
			return false;
		}
		const uint32 Rounded = FMath::Min(PoolLimit, Align(Requested, SlotsPerPage));
		if (Registry.ResidentSlots > WorldLimit || Rounded - Existing > WorldLimit - Registry.ResidentSlots || !Pool.Storage.Reserve(Requested))
		{
			return false;
		}
		Registry.ResidentSlots += Pool.Storage.GetCapacity() - Existing;
		Pool.PendingFences.Reserve(Pool.Storage.GetCapacity());
		Pool.PendingDestruction.Reserve(Pool.Storage.GetCapacity());
		return Pool.FreeOrder.Reserve(Pool.Storage.GetCapacity()) && (!Pool.Recycle || Pool.Recycle->Reserve(Pool.Storage.GetCapacity()));
	}
} // namespace

FActorPoolRegistrationResult UActorPoolSubsystem::RegisterPool(const FActorPoolDefinition& Definition)
{
	using EError = EActorPoolRegistrationError;
	if (!IsInGameThread())
	{
		return FailRegistration(EError::WrongThread);
	}
	if (!Registry || !GetWorld())
	{
		return FailRegistration(EError::InvalidWorld);
	}
	if (Registry->bClosing)
	{
		return FailRegistration(EError::WorldShuttingDown);
	}
	if (Registry->bMutating)
	{
		return FailRegistration(EError::ReentrantOperation);
	}

	UClass* Class = Definition.ActorClass.Get();
	if (!IsValid(Class) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists))
	{
		return FailRegistration(EError::InvalidClass);
	}
	const FActorPoolOptions& Options = Definition.Options;
	ULevel* Level = Definition.Level ? Definition.Level : GetWorld()->PersistentLevel.Get();
	if (!IsValid(Level) || Level->GetWorld() != GetWorld() || !GetWorld()->GetLevels().Contains(Level) || !Options.HasValidLimits())
	{
		return FailRegistration(EError::InvalidConfiguration);
	}
	const AActor* Defaults = Class->GetDefaultObject<AActor>();
	const bool bReplicated = Options.NetworkMode == EActorPoolNetworkMode::ReplicatedAuthoritative;
	const auto* Provider = Registry->Providers.Find(Options.AdapterName);
	if (Options.NetworkMode == EActorPoolNetworkMode::PredictedCosmetic || (Options.NetworkMode != EActorPoolNetworkMode::Local && GetWorld()->GetNetMode() == NM_Client) || !Defaults || Defaults->GetIsReplicated() != bReplicated || (bReplicated && (!Provider || !(*Provider)->SupportsReplicatedLifetime(*Class))))
	{
		return FailRegistration(EError::UnsupportedMode);
	}

	const FPoolKey Key = MakeKey(Definition, *GetWorld());
	if (const uint32* Existing = Registry->Keys.Find(Key))
	{
		const FActorPoolId ExistingId{ Registry->Epoch, *Existing };
		const FRegisteredPool* Pool = Registry->Find(ExistingId);
		return Pool && !Pool->bDraining && Pool->Definition.Options == Options
			? FActorPoolRegistrationResult{ ExistingId, EError::None }
			: FailRegistration(EError::ConfigurationConflict);
	}

	const UActorPoolSettings& Settings = *GetDefault<UActorPoolSettings>();
	if (Registry->LastPool >= static_cast<uint32>(FMath::Max(1, Settings.MaxPools)))
	{
		return FailRegistration(EError::CapacityExhausted);
	}

	auto Pool = MakeUnique<FRegisteredPool>(Definition, Key, Options.MaxCapacity, Registry->Budget);
	Pool->Level = Level;
	if (!Options.AdapterName.IsNone())
	{
		if (!Provider)
		{
			return FailRegistration(EError::InvalidConfiguration);
		}
		Pool->Provider = *Provider;
	}
	const int32 Reserve = Options.ReserveSlots > 0 ? Options.ReserveSlots : Options.PrewarmCount;
	if (!ReserveSlots(*Registry, *Pool, Reserve))
	{
		return FailRegistration(EError::CapacityExhausted);
	}

	const uint32 Id = ++Registry->LastPool;
	Registry->Keys.Add(Key, Id);
	Registry->Pools.Add(Id, MoveTemp(Pool));
	RetainedConfigurationObjects.AddUnique(Class);
	const FActorPoolId ResultId{ Registry->Epoch, Id };
	if (Options.PrewarmCount > 0)
	{
		static_cast<void>(SchedulePrewarm(ResultId, Options.PrewarmCount));
	}
	return { ResultId, EError::None };
}

FActorPoolRegistrationResult UActorPoolSubsystem::RegisterPool(const UActorPoolProfile& Profile)
{
	if (!IsInGameThread())
	{
		return FailRegistration(EActorPoolRegistrationError::WrongThread);
	}
	if (!Profile.ActorClass.Get())
	{
		return FailRegistration(Profile.ActorClass.IsNull()
				? EActorPoolRegistrationError::InvalidClass
				: EActorPoolRegistrationError::ConfigPending);
	}
	FActorPoolDefinition Definition;
	Definition.ActorClass = Profile.ActorClass.Get();
	Definition.ProfileName = Profile.GetPoolIdentity();
	Definition.Options = Profile.Options;
	const FActorPoolRegistrationResult Result = RegisterPool(Definition);
	if (Result.Succeeded())
	{
		UActorPoolProfile* Retained = const_cast<UActorPoolProfile*>(&Profile);
		FRegisteredPool& Pool = *Registry->Find(Result.Id);
		if (!Pool.Profile.IsValid())
		{
			Pool.Profile = Retained;
			RetainedConfigurationObjects.AddUnique(Retained);
		}
	}
	return Result;
}

FActorPoolId UActorPoolSubsystem::FindPool(const FActorPoolDefinition& Definition) const
{
	if (!IsInGameThread() || !Registry || Registry->bClosing || !GetWorld())
	{
		return {};
	}
	const uint32* Id = Registry->Keys.Find(MakeKey(Definition, *GetWorld()));
	return Id ? FActorPoolId{ Registry->Epoch, *Id } : FActorPoolId{};
}

bool UActorPoolSubsystem::ReserveMetadata(FActorPoolId Id, int32 Count)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	return Pool && !Pool->bDraining && Count >= 0 && ReserveSlots(*Registry, *Pool, Count);
}

AActor* UActorPoolSubsystem::Resolve(const FActorPoolHandle& Handle) const
{
	const FRegisteredPool* Pool = IsInGameThread() && Registry ? Registry->Find(Handle) : nullptr;
	if (!Pool || !Pool->Storage.Resolve(ToNative(Handle)))
	{
		return nullptr;
	}
	const FActorRecord* Record = Pool->Actors.Find(Handle.SlotIndex);
	AActor* Actor = Record && !Record->bInvalidated ? Record->Actor.Get() : nullptr;
	return Actor && !Actor->IsActorBeingDestroyed() ? Actor : nullptr;
}

bool UActorPoolSubsystem::IsLeaseActive(const FActorPoolHandle& Lease) const
{
	return Resolve(Lease) != nullptr;
}

FActorPoolHandle UActorPoolSubsystem::GetHandleForActor(const AActor& Actor) const
{
	if (!IsInGameThread() || !Registry || Registry->bClosing)
	{
		return {};
	}
	const FSlotLocation* Location = Registry->Reverse.Find(FObjectKey(&Actor));
	if (!Location)
	{
		return {};
	}
	const FActorPoolId Id{ Registry->Epoch, Location->Pool };
	const FRegisteredPool* Pool = Registry->Find(Id);
	const FLease Lease = Pool ? Pool->Storage.GetActiveLease(Location->Slot) : FLease{};
	return Lease.Generation != 0 ? MakeHandle(Id, Lease) : FActorPoolHandle{};
}

EActorPoolAcquireError UActorPoolSubsystem::CreateFreeActor(FActorPoolId Id, EActorPoolCreationBudget Budget)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ActorPool_Create);
	using EError = EActorPoolAcquireError;
	FRegisteredPool* Pool = Registry->Find(Id);
	if (!Pool || Pool->bDraining)
	{
		return EError::PoolRetiring;
	}
	if (!Registry->bWorldReady || !GetWorld()->HasBegunPlay())
	{
		return EError::ConfigPending;
	}
	ULevel* Level = Pool->Level.Get();
	if (!Level || !GetWorld()->GetLevels().Contains(Level))
	{
		return EError::InvalidWorld;
	}
	Registry->BeginFrame();
	const int32 Limit = FMath::Max(1, GetDefault<UActorPoolSettings>()->MaxSpawnsPerFrame);
	if (Budget != EActorPoolCreationBudget::LoadingOverride && Registry->CreatesThisFrame >= Limit)
	{
		return EError::BudgetExhausted;
	}
	const FCounts Counts = Pool->Storage.GetCounts();
	if (Counts.GetAdmissionUsed() >= Pool->Storage.GetLiveLimit() || Registry->Budget.GetUsed() >= Registry->Budget.GetLimit() || (Counts.Vacant == 0 && !ReserveSlots(*Registry, *Pool, Pool->Storage.GetCapacity() + 1)))
	{
		return EError::CapacityExhausted;
	}
	FSlotIndex Slot;
	if (Pool->Storage.BeginCreate(Slot) != EResult::Ok)
	{
		return EError::CapacityExhausted;
	}

	++Registry->CreatesThisFrame;
	const FVector Anchor = GetDefault<UActorPoolSettings>()->CreationAnchor;
	AActor* Actor = ActorPool::Lifecycle::Spawn(*GetWorld(), *Pool->Definition.ActorClass.Get(), Level,
		FTransform(Anchor.ContainsNaN() ? FVector::ZeroVector : Anchor));
	if (!IsValid(Actor) || Actor->IsActorBeingDestroyed() || Registry->bClosing)
	{
		static_cast<void>(Pool->Storage.FinishCreate(Slot, false, false));
		return Registry->bClosing ? EError::WorldShuttingDown : EError::SpawnFailed;
	}

	FActorRecord& Record = Pool->Actors.Add(Slot);
	Record.Actor = Actor;
	Record.Key = FObjectKey(Actor);
	Registry->Reverse.Add(Record.Key, { Id.Value, Slot });
	Actor->OnEndPlay.AddDynamic(this, &ThisClass::OnTrackedActorEndPlay);
	++Pool->Stats.CreatedActors;
	const auto IsCurrent = [&] { return !Registry->bClosing && !Record.bInvalidated && Record.Actor.IsValid(); };
	const auto& Options = Pool->Definition.Options;
	FActorPoolBlueprintContext BootContext;
	BootContext.ReleaseReason = EActorPoolReleaseReason::Invalidated;
	const bool bReplicating = Options.NetworkMode == EActorPoolNetworkMode::ReplicatedAuthoritative;
	const bool bReusable = Actor->GetIsReplicated() == bReplicating && Record.Plan.Build(*Actor, Options.Lifecycle, Options.bAllowDynamicComponents, Pool->Provider) == EActorPoolStepResult::Ok && IsCurrent() && Record.Plan.Created(*Actor, IsCurrent) == EActorPoolStepResult::Ok && Record.Plan.Quiesce(*Actor, BootContext, IsCurrent) == EActorPoolStepResult::Ok && Record.Plan.Reset(*Actor, BootContext, IsCurrent) == EActorPoolStepResult::Ok && IsCurrent();
	static_cast<void>(Pool->Storage.FinishCreate(Slot, true, bReusable));
	Pool->Stats.PeakLive = FMath::Max(Pool->Stats.PeakLive, static_cast<int32>(Pool->Storage.GetCounts().GetLive()));
	if (!bReusable)
	{
		RetireActor(Id, Slot, EActorPoolReleaseReason::Invalidated);
		return EError::ResetFailed;
	}
	Record.FreeSince = FPlatformTime::Seconds();
	static_cast<void>(Pool->FreeOrder.Insert({ Slot, 1 }, 0));
	return EError::None;
}

void UActorPoolSubsystem::RetireActor(FActorPoolId Id, uint32 Slot, EActorPoolReleaseReason Reason)
{
	FRegisteredPool* Pool = Registry->Find(Id);
	FActorRecord* Record = Pool ? Pool->Actors.Find(Slot) : nullptr;
	AActor* Actor = Record && !Record->bInvalidated ? Record->Actor.Get() : nullptr;
	if (!Actor)
	{
		if (Record && !Record->bInvalidated)
		{
			Record->bInvalidated = true;
			Registry->Invalidations.Add({ Id.Value, Slot });
		}
		return;
	}
	if (!Record->bRetirementStarted)
	{
		Record->bRetirementStarted = true;
		PrepareRetirement(Id, Slot, Reason);
	}
	if (Registry->bClosing || Record->bInvalidated || !Record->Actor.IsValid())
	{
		return;
	}
	Registry->BeginFrame();
	const int32 Limit = FMath::Max(1, GetDefault<UActorPoolSettings>()->MaxDestroysPerFrame);
	if (Registry->DestroysThisFrame >= Limit)
	{
		if (!Record->bDestroyQueued)
		{
			Record->bDestroyQueued = true;
			Pool->PendingDestruction.Add(Slot);
			Registry->Ready.SetDemand(Id.Value, EWork::Retire, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
		}
		return;
	}
	++Registry->DestroysThisFrame;
	++Pool->Stats.RetiredActors;
	if (!Actor->Destroy() && !Record->bInvalidated)
	{
		UE_LOG(LogActorPool, Warning, TEXT("ActorPool retained a retiring slot after Destroy refused it"));
	}
}

void UActorPoolSubsystem::PrepareRetirement(FActorPoolId Id, uint32 Slot, EActorPoolReleaseReason Reason)
{
	FRegisteredPool* Pool = Registry->Find(Id);
	FActorRecord* Record = Pool->Actors.Find(Slot);
	AActor* Actor = Record->Actor.Get();
	static_cast<void>(Pool->FreeOrder.Remove({ Slot, 1 }));
	const FLease ActiveLease = Pool->Storage.GetActiveLease(Slot);
	static_cast<void>(Pool->Storage.Retire(Slot));
	if (ActiveLease.Generation)
	{
		Registry->Expiry.Remove({ Id.Value, Slot, ActiveLease.Generation });
		Registry->LeaseWork.Clear(GetWorld()->GetTimerManager(), MakeHandle(Id, ActiveLease));
		if (Pool->Recycle)
		{
			static_cast<void>(Pool->Recycle->Remove(ActiveLease));
		}
	}
	FActorPoolBlueprintContext Context;
	Context.ReleaseReason = Reason;
	const auto IsCurrent = [&] { return !Registry->bClosing && !Record->bInvalidated && Record->Actor.IsValid(); };
	if (ActiveLease.Generation)
	{
		Record->Plan.Quiesce(*Actor, Context, IsCurrent);
	}
	if (IsCurrent())
	{
		Record->Plan.Retire(*Actor, Context, IsCurrent);
	}
}

FActorPoolAcquireResult UActorPoolSubsystem::Acquire(FActorPoolId Id, const FActorPoolAcquireParams& Params)
{
	return AcquireInitialized(Id, Params, [](AActor&) { return true; });
}

FActorPoolAcquireResult UActorPoolSubsystem::AcquireInitialized(FActorPoolId Id, const FActorPoolAcquireParams& Params,
	TFunctionRef<bool(AActor&)> InitializeActor, const UClass* RequiredClass)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ActorPool_Acquire);
	using EError = EActorPoolAcquireError;
	if (!IsInGameThread())
	{
		return FailAcquire(EError::WrongThread);
	}
	if (!Registry || Registry->bClosing)
	{
		return FailAcquire(Registry ? EError::WorldShuttingDown : EError::InvalidWorld);
	}
	if (Registry->bMutating)
	{
		return FailAcquire(EError::ReentrantOperation);
	}
	FRegisteredPool* Pool = Registry->Find(Id);
	if (!Pool || Pool->bDraining)
	{
		return FailAcquire(Pool ? EError::PoolRetiring : EError::InvalidPool);
	}
	const auto Fail = [Pool](EError Error) {
		++Pool->Stats.Misses;
		switch (Error)
		{
			case EError::CapacityExhausted:
				++Pool->Stats.ExhaustionFailures;
				break;
			case EError::BudgetExhausted:
				++Pool->Stats.BudgetFailures;
				break;
			default:
				++Pool->Stats.OtherAcquireFailures;
				break;
		}
		return FailAcquire(Error);
	};
	++Pool->Stats.AcquireAttempts;
	if (RequiredClass && !Pool->Definition.ActorClass.Get()->IsChildOf(RequiredClass))
	{
		return Fail(EError::TypeMismatch);
	}
	const auto IsWorldActor = [World = GetWorld()](AActor* Actor) {
		return !Actor || (IsValid(Actor) && !Actor->IsActorBeingDestroyed() && Actor->GetWorld() == World);
	};
	if (!Params.Transform.IsValid() || !IsWorldActor(Params.Owner) || !IsWorldActor(Params.Instigator) || !FMath::IsFinite(Params.LifetimeSeconds) || (Params.LifetimeSeconds < 0 && Params.LifetimeSeconds != FActorPoolAcquireParams::UseProfileLifetime))
	{
		return Fail(EError::InvalidParameters);
	}
	if (Pool->Storage.IsGenerationExhausted())
	{
		return Fail(EError::GenerationExhausted);
	}

	TGuardValue Mutation(Registry->bMutating, true);
	ON_SCOPE_EXIT
	{
		Registry->FlushInvalidations();
	};
	const auto& Options = Pool->Definition.Options;
	bool bCold = false;
	bool bRecycled = false;
	if (Pool->Storage.PeekFree() == InvalidSlot && Options.Exhaustion == EActorPoolExhaustionPolicy::Expand && Options.bAllowSynchronousGrowth)
	{
		const EError Error = CreateFreeActor(Id);
		if (Error != EError::None)
		{
			return Fail(Error);
		}
		bCold = true;
	}
	if (Pool->Storage.PeekFree() == InvalidSlot && (Options.bAdaptiveGrowth || Options.Exhaustion == EActorPoolExhaustionPolicy::Expand))
	{
		Pool->PrewarmTarget = FMath::Max(Pool->PrewarmTarget,
			static_cast<int32>(FMath::Min<int64>(Pool->Storage.GetLiveLimit(), static_cast<int64>(Options.TargetFree) + Options.GrowthStep)));
		Pool->bTargetFree = true;
		Registry->Ready.SetDemand(Id.Value, EWork::Grow, 1, static_cast<EPriority>(Options.Priority));
	}

	if (Pool->Storage.PeekFree() == InvalidSlot && Pool->Recycle)
	{
		const FLease Victim = Pool->Recycle->Peek();
		if (Victim.Generation && ReleaseInternal(MakeHandle(Id, Victim), EActorPoolReleaseReason::Recycled) == EActorPoolReleaseResult::Released)
		{
			bRecycled = true;
			++Pool->Stats.ForcedRecycles;
		}
	}

	FLease Lease;
	const EResult Begin = Pool->Storage.BeginAcquire(Lease);
	if (Begin != EResult::Ok)
	{
		return Fail(Begin == EResult::GenerationExhausted ? EError::GenerationExhausted : EError::CapacityExhausted);
	}

	static_cast<void>(Pool->FreeOrder.Remove({ Lease.Slot, 1 }));
	FActorRecord* Record = Pool->Actors.Find(Lease.Slot);
	AActor* Actor = Record && !Record->bInvalidated ? Record->Actor.Get() : nullptr;
	if (!Actor || Actor->IsActorBeingDestroyed())
	{
		static_cast<void>(Pool->Storage.AbortAcquire(Lease, false));
		if (Record && !Record->bInvalidated)
		{
			Registry->Invalidations.Add({ Id.Value, Lease.Slot });
		}
		return Fail(EError::ActorInvalidated);
	}

	const FActorPoolHandle Handle = MakeHandle(Id, Lease);
	Record->bDeferredRelease = false;
	Record->PreparingLease = Lease;
	FActorPoolBlueprintContext Context;
	Context.Handle = FActorPoolBlueprintHandle::FromNative(Handle);
	Context.Transform = Params.Transform;
	Context.Owner = Params.Owner;
	Context.Instigator = Params.Instigator;
	const auto IsCurrent = [&] { return !Registry->bClosing && !Record->bInvalidated && Record->Actor.IsValid(); };
	const auto RetireFailed = [&](EError Error) {
		RetireActor(Id, Lease.Slot, EActorPoolReleaseReason::Invalidated);
		return Fail(Error);
	};
	const EActorPoolStepResult Prepared = Record->Plan.Prepare(*Actor, Context, Options.Placement, Options.bPreserveBaselineScale, IsCurrent);
	if (Prepared != EActorPoolStepResult::Ok || !IsCurrent())
	{
		if (Prepared == EActorPoolStepResult::PlacementFailed && IsCurrent())
		{
			static_cast<void>(Pool->Storage.AbortAcquire(Lease, true));
			static_cast<void>(Pool->FreeOrder.Insert({ Lease.Slot, 1 }, 0));
			Record->PreparingLease = {};
			return Fail(EError::PlacementFailed);
		}
		return RetireFailed(!IsCurrent() ? EError::ActorInvalidated : (Prepared == EActorPoolStepResult::PlacementMutated ? EError::PlacementFailed : EError::ResetFailed));
	}
	if ((!Record->bDeferredRelease && !InitializeActor(*Actor)) || !IsCurrent())
	{
		return RetireFailed(IsCurrent() ? EError::InitializationFailed : EError::ActorInvalidated);
	}
	if (Pool->Storage.CommitAcquire(Lease) != EResult::Ok)
	{
		return RetireFailed(EError::ActorInvalidated);
	}
	if (Record->bDeferredRelease)
	{
		Record->PreparingLease = {};
		ReleaseInternal(Handle, Record->DeferredReason);
		return Fail(EError::ActorInvalidated);
	}
	if (Record->Plan.Enable(*Actor, Context, IsCurrent) != EActorPoolStepResult::Ok || Record->Plan.Acquired(*Actor, Context, IsCurrent) != EActorPoolStepResult::Ok || Resolve(Handle) != Actor)
	{
		return RetireFailed(EError::ActorInvalidated);
	}
	Record->PreparingLease = {};
	if (Record->bDeferredRelease)
	{
		ReleaseInternal(Handle, Record->DeferredReason);
		return Fail(EError::ActorInvalidated);
	}
	const double Lifetime = Params.LifetimeSeconds < 0 ? Options.DefaultLifetimeSec : Params.LifetimeSeconds;
	if (Lifetime > 0)
	{
		const bool bRealTime = Options.Clock == EActorPoolClock::RealTime;
		const double Now = bRealTime ? FPlatformTime::Seconds() : GetWorld()->GetTimeSeconds();
		if (!Registry->Expiry.Set({ Id.Value, Lease.Slot, Lease.Generation }, bRealTime ? EClock::Real : EClock::Game, Now + Lifetime))
		{
			return RetireFailed(EError::BudgetExhausted);
		}
	}
	if (Pool->Recycle && !Pool->Provider)
	{
		if (!Pool->Recycle->Insert(Lease, Params.RecyclePriority))
		{
			return RetireFailed(EError::CapacityExhausted);
		}
	}
	if (Options.bAdaptiveGrowth && Pool->Storage.GetCounts().Free < static_cast<uint32>(Options.TargetFree))
	{
		Pool->PrewarmTarget = FMath::Max(Pool->PrewarmTarget,
			static_cast<int32>(FMath::Min<int64>(Pool->Storage.GetLiveLimit(), static_cast<int64>(Options.TargetFree) + Options.GrowthStep)));
		Pool->bTargetFree = true;
		Registry->Ready.SetDemand(Id.Value, EWork::Grow, 1, static_cast<EPriority>(Options.Priority));
	}
	++Pool->Stats.AcquireSuccesses;
	if (bCold)
	{
		++Pool->Stats.ColdAcquisitions;
	}
	else if (!bRecycled)
	{
		++Pool->Stats.WarmAcquisitions;
	}
	Pool->Stats.PeakActive = FMath::Max(Pool->Stats.PeakActive, static_cast<int32>(Pool->Storage.GetCounts().Active));
	return { Handle, Actor, EError::None };
}

EActorPoolReleaseResult UActorPoolSubsystem::Release(const FActorPoolHandle& Handle, EActorPoolReleaseReason Reason)
{
	using ERelease = EActorPoolReleaseResult;
	if (!IsInGameThread())
	{
		return ERelease::WrongThread;
	}
	if (!Registry || Registry->bClosing)
	{
		return ERelease::WorldShuttingDown;
	}
	if (Registry->bMutating)
	{
		return ERelease::ReentrantOperation;
	}
	TGuardValue Mutation(Registry->bMutating, true);
	ON_SCOPE_EXIT
	{
		Registry->FlushInvalidations();
	};
	return ReleaseInternal(Handle, Reason);
}

EActorPoolReleaseResult UActorPoolSubsystem::ReleaseInternal(const FActorPoolHandle& Handle, EActorPoolReleaseReason Reason)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ActorPool_Release);
	using ERelease = EActorPoolReleaseResult;
	if (!Handle.IsSet())
	{
		return ERelease::InvalidHandle;
	}
	if (Handle.WorldEpoch != Registry->Epoch)
	{
		return ERelease::WrongWorld;
	}
	FRegisteredPool* Pool = Registry->Find(Handle);
	if (!Pool)
	{
		return ERelease::InvalidHandle;
	}

	const FLease Lease = ToNative(Handle);
	switch (Pool->Storage.BeginRelease(Lease))
	{
		case EResult::Ok:
			break;
		case EResult::StaleGeneration:
			++Pool->Stats.RejectedReleases;
			++Pool->Stats.StaleReleases;
			return ERelease::StaleGeneration;
		case EResult::InvalidState:
			++Pool->Stats.RejectedReleases;
			return ERelease::NotActive;
		default:
			++Pool->Stats.RejectedReleases;
			return ERelease::InvalidHandle;
	}

	Registry->Expiry.Remove({ Handle.PoolId, Lease.Slot, Lease.Generation });
	Registry->LeaseWork.Clear(GetWorld()->GetTimerManager(), Handle);
	if (Pool->Recycle)
	{
		static_cast<void>(Pool->Recycle->Remove(Lease));
	}
	const FActorPoolId Id{ Handle.WorldEpoch, Handle.PoolId };
	static_cast<void>(Pool->FreeOrder.Remove({ Lease.Slot, 1 }));
	FActorRecord* Record = Pool->Actors.Find(Lease.Slot);
	AActor* Actor = Record && !Record->bInvalidated ? Record->Actor.Get() : nullptr;
	if (!Actor || Actor->IsActorBeingDestroyed())
	{
		static_cast<void>(Pool->Storage.FinishRelease(Lease, ESlotState::Retiring));
		if (Record && !Record->bInvalidated)
		{
			Registry->Invalidations.Add({ Handle.PoolId, Lease.Slot });
		}
		return ERelease::ActorInvalidated;
	}
	const auto IsCurrent = [&] { return !Registry->bClosing && !Record->bInvalidated && Record->Actor.IsValid(); };
	FActorPoolBlueprintContext Context;
	Context.Handle = FActorPoolBlueprintHandle::FromNative(Handle);
	Context.Transform = Actor->GetActorTransform();
	Context.Owner = Actor->GetOwner();
	Context.Instigator = Actor->GetInstigator();
	Context.ReleaseReason = Reason;
	const EActorPoolStepResult Quiesced = Record->Plan.Quiesce(*Actor, Context, IsCurrent);
	const EActorPoolStepResult Reset = Quiesced == EActorPoolStepResult::Ok
		? Record->Plan.Reset(*Actor, Context, IsCurrent)
		: Quiesced;
	if (!IsCurrent())
	{
		return ERelease::ActorInvalidated;
	}
	if (Reset == EActorPoolStepResult::DeferredFence)
	{
		Record->QuarantinedLease = Lease;
		Pool->PendingFences.Add(Lease.Slot);
		static_cast<void>(Pool->Storage.FinishRelease(Lease, ESlotState::Quarantined));
		Registry->Ready.SetDemand(Id.Value, EWork::Fence, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
		++Pool->Stats.ReleaseSuccesses;
		return ERelease::Quarantined;
	}
	if (Reset != EActorPoolStepResult::Ok || Pool->bDraining || Pool->NeedsQuotaTrim())
	{
		static_cast<void>(Pool->Storage.FinishRelease(Lease, ESlotState::Retiring));
		RetireActor(Id, Lease.Slot, Reason);
		if (Reset != EActorPoolStepResult::Ok)
		{
			++Pool->Stats.ResetFailures;
			return ERelease::ResetFailed;
		}
		++Pool->Stats.ReleaseSuccesses;
		return ERelease::Retired;
	}
	static_cast<void>(Pool->Storage.FinishRelease(Lease, ESlotState::Free));
	Record->FreeSince = FPlatformTime::Seconds();
	static_cast<void>(Pool->FreeOrder.Insert({ Lease.Slot, 1 }, 0));
	++Pool->Stats.ReleaseSuccesses;
	if (Pool->Definition.Options.bAdaptiveTrim && !Pool->bExplicitTrim)
	{
		Pool->TrimRemaining = FMath::Max(Pool->TrimRemaining, Pool->Definition.Options.ShrinkStep);
		if (!Pool->bTrimWaiting)
		{
			Registry->Ready.SetDemand(Id.Value, EWork::Trim, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
		}
	}
	return ERelease::Released;
}

bool UActorPoolSubsystem::RequestSelfRelease(const FActorPoolHandle& Handle, EActorPoolReleaseReason Reason)
{
	if (!IsInGameThread() || !Registry || !Registry->bMutating || Registry->bClosing)
	{
		return false;
	}
	FRegisteredPool* Pool = Registry->Find(Handle);
	FActorRecord* Record = Pool ? Pool->Actors.Find(Handle.SlotIndex) : nullptr;
	if (!Record || Record->bInvalidated || Record->PreparingLease != ToNative(Handle))
	{
		return false;
	}
	Record->bDeferredRelease = true;
	Record->DeferredReason = Reason;
	return true;
}

bool UActorPoolSubsystem::InvalidateComponentPlan(const FActorPoolHandle& Handle)
{
	if (!IsInGameThread() || !Registry || Registry->bMutating || !Resolve(Handle))
	{
		return false;
	}
	FRegisteredPool* Pool = Registry->Find(Handle);
	if (!Pool->Definition.Options.bAllowDynamicComponents)
	{
		return false;
	}
	Pool->Actors.FindChecked(Handle.SlotIndex).Plan.InvalidateComponents();
	return true;
}

FTimerHandle UActorPoolSubsystem::SetLeaseTimer(const FActorPoolHandle& Handle, float Seconds, bool bLoop,
	TFunction<void(AActor&)>&& Callback)
{
	return IsInGameThread() && Registry ? Registry->LeaseWork.SetTimer(*this, Handle, Seconds, bLoop, MoveTemp(Callback)) : FTimerHandle{};
}

bool UActorPoolSubsystem::SetRecyclePriority(const FActorPoolHandle& Handle, int32 Priority)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating && Resolve(Handle) ? Registry->Find(Handle) : nullptr;
	return Pool && Pool->Recycle && Pool->Recycle->SetPriority(ToNative(Handle), Priority);
}

bool UActorPoolSubsystem::SetLifetime(const FActorPoolHandle& Handle, double Duration, bool bRealTime)
{
	if (!IsInGameThread() || !Registry || Registry->bMutating || !FMath::IsFinite(Duration) || Duration < 0 || !Resolve(Handle))
	{
		return false;
	}
	const FTicket Ticket{ Handle.PoolId, Handle.SlotIndex, Handle.Generation };
	if (Duration == 0)
	{
		Registry->Expiry.Remove(Ticket);
		return true;
	}
	const double Now = bRealTime ? FPlatformTime::Seconds() : GetWorld()->GetTimeSeconds();
	return Registry->Expiry.Set(Ticket, bRealTime ? EClock::Real : EClock::Game, Now + Duration);
}

bool UActorPoolSubsystem::AcquireBatch(FActorPoolId Id, TConstArrayView<FActorPoolAcquireParams> Params,
	TArrayView<FActorPoolAcquireResult> OutResults)
{
	if (!IsInGameThread() || OutResults.Num() != Params.Num())
	{
		return false;
	}
	for (int32 Index = 0; Index < Params.Num(); ++Index)
	{
		OutResults[Index] = Acquire(Id, Params[Index]);
	}
	return true;
}

bool UActorPoolSubsystem::ReleaseBatch(TConstArrayView<FActorPoolHandle> Handles, EActorPoolReleaseReason Reason,
	TArrayView<EActorPoolReleaseResult> OutResults)
{
	if (!IsInGameThread() || OutResults.Num() != Handles.Num())
	{
		return false;
	}
	for (int32 Index = 0; Index < Handles.Num(); ++Index)
	{
		OutResults[Index] = Release(Handles[Index], Reason);
	}
	return true;
}

int32 UActorPoolSubsystem::PrewarmImmediate(FActorPoolId Id, int32 Target, bool bTargetFree, EActorPoolCreationBudget Budget)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	if (!Pool || Pool->bDraining || Target <= 0 || Budget > EActorPoolCreationBudget::LoadingOverride)
	{
		return 0;
	}
	Target = FMath::Min(Target, static_cast<int32>(Pool->Storage.GetLiveLimit()));
	TGuardValue Mutation(Registry->bMutating, true);
	int32 Created = 0;
	while (Created < Target)
	{
		const FCounts Counts = Pool->Storage.GetCounts();
		if ((bTargetFree ? Counts.Free : Counts.GetLive()) >= static_cast<uint32>(Target) || CreateFreeActor(Id, Budget) != EActorPoolAcquireError::None)
		{
			break;
		}
		++Created;
		Registry->FlushInvalidations();
	}
	Registry->FlushInvalidations();
	return Created;
}

bool UActorPoolSubsystem::SchedulePrewarm(FActorPoolId Id, int32 Target, bool bTargetFree)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	if (!Pool || Pool->bDraining || Target <= 0)
	{
		return false;
	}
	Pool->PrewarmTarget = FMath::Min(Target, static_cast<int32>(Pool->Storage.GetLiveLimit()));
	Pool->bTargetFree = bTargetFree;
	return Registry->Ready.SetDemand(Id.Value, EWork::Grow, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
}

FPrewarmTicket UActorPoolSubsystem::QueuePrewarm(FActorPoolId Id, int32 Target, EActorPoolPrewarmMode Mode)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	if (!Pool || Pool->bDraining || Target <= 0 || Target > static_cast<int32>(Pool->Storage.GetLiveLimit()) || Mode > EActorPoolPrewarmMode::TotalCapacity)
	{
		return {};
	}
	const FPrewarmTicket Ticket = Registry->Prewarm.Issue(Id.Value, Target, Mode == EActorPoolPrewarmMode::Available, GFrameCounter);
	if (Ticket.IsSet())
	{
		const FCounts Counts = Pool->Storage.GetCounts();
		Registry->Prewarm.Observe(Id.Value, Counts.Free, Counts.GetLive(), false, GFrameCounter);
		Pool->bHasPendingTickets = Registry->Prewarm.GetDemand(Id.Value).HasPending();
		if (Pool->bHasPendingTickets)
		{
			Registry->Ready.SetDemand(Id.Value, EWork::Grow, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
		}
	}
	return Ticket;
}

EPrewarmTicketResult UActorPoolSubsystem::PollPrewarm(FPrewarmTicket Ticket, FPrewarmResult& Out, bool bConsumeTerminal)
{
	return IsInGameThread() && Registry ? Registry->Prewarm.Poll(Ticket, Out, bConsumeTerminal) : EPrewarmTicketResult::InvalidTicket;
}

bool UActorPoolSubsystem::CancelPrewarm(FPrewarmTicket Ticket)
{
	return IsInGameThread() && Registry && !Registry->bMutating && !Registry->bClosing && Registry->Prewarm.Cancel(Ticket, GFrameCounter);
}

bool UActorPoolSubsystem::TrimIdle(FActorPoolId Id, int32 Count)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	if (!Pool || Pool->bDraining || Count <= 0)
	{
		return false;
	}
	Pool->TrimRemaining = FMath::Min(Count, Pool->Definition.Options.MaxCapacity);
	Pool->bExplicitTrim = true;
	return Registry->Ready.SetDemand(Id.Value, EWork::Trim, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
}

bool UActorPoolSubsystem::SetMaxCapacity(FActorPoolId Id, int32 Capacity)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	if (!Pool || Pool->bDraining || Capacity < Pool->Definition.Options.MinCapacity || Capacity > Pool->Definition.Options.MaxCapacity)
	{
		return false;
	}
	Pool->Storage.SetLiveLimit(Capacity);
	Pool->PrewarmTarget = FMath::Min(Pool->PrewarmTarget, Capacity);
	if (Pool->bHasPendingTickets)
	{
		Registry->Prewarm.FailAboveCapacity(Id.Value, Capacity, static_cast<uint8>(EActorPoolAcquireError::CapacityExhausted), GFrameCounter);
		Pool->bHasPendingTickets = Registry->Prewarm.GetDemand(Id.Value).HasPending();
	}
	if (Pool->NeedsQuotaTrim())
	{
		Registry->Ready.SetDemand(Id.Value, EWork::Trim, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
	}
	return true;
}

bool UActorPoolSubsystem::UnregisterPool(FActorPoolId Id, EActorPoolRemovalPolicy Policy)
{
	FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	if (!Pool)
	{
		return false;
	}
	if (Policy > EActorPoolRemovalPolicy::Force)
	{
		return false;
	}
	Registry->Prewarm.CancelPool(Id.Value, GFrameCounter);
	Pool->bHasPendingTickets = false;
	Pool->bDraining = true;
	Pool->bForceDrain |= Policy == EActorPoolRemovalPolicy::Force;
	Pool->PrewarmTarget = 0;
	Pool->TrimRemaining = 0;
	Registry->Ready.SetDemand(Id.Value, EWork::Grow, 0);
	Registry->Ready.SetDemand(Id.Value, EWork::Trim, 0);
	Registry->TrimWake.Remove({ Id.Value, 0, 1 });
	Pool->bTrimWaiting = false;
	return Registry->Ready.SetDemand(Id.Value, EWork::Drain, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
}

FActorPoolStats UActorPoolSubsystem::GetStats(FActorPoolId Id) const
{
	const FRegisteredPool* Pool = IsInGameThread() && Registry ? Registry->Find(Id) : nullptr;
	if (!Pool)
	{
		return {};
	}
	FActorPoolStats Stats = Pool->Stats;
	Stats.ActorClassName = Pool->Definition.ActorClass.Get()->GetFName();
	Stats.ProfileName = Pool->Definition.ProfileName;
	Stats.Scope = Pool->Definition.Scope;
	Stats.NetworkMode = Pool->Definition.Options.NetworkMode;
	Stats.MaxCapacity = Pool->Storage.GetLiveLimit();
	const FCounts Counts = Pool->Storage.GetCounts();
	Stats.Live = Counts.GetLive();
	Stats.Reserved = Counts.Creating;
	Stats.Free = Counts.Free;
	Stats.Active = Counts.Active;
	Stats.Preparing = Counts.Preparing;
	Stats.Releasing = Counts.Releasing;
	Stats.Quarantined = Counts.Quarantined;
	Stats.Retiring = Counts.Retiring;
	Stats.SlotCapacity = Pool->Storage.GetCapacity();
	Stats.ResidentPages = FMath::DivideAndRoundUp(Stats.SlotCapacity, static_cast<int32>(SlotsPerPage));
	Stats.EstimatedMetadataBytes = static_cast<int64>(Pool->Storage.GetAllocatedBytes() + Pool->FreeOrder.GetAllocatedBytes() + (Pool->Recycle ? Pool->Recycle->GetAllocatedBytes() : 0) + Pool->Actors.GetAllocatedSize() + Pool->PendingFences.GetAllocatedSize() + Pool->PendingDestruction.GetAllocatedSize());
	Stats.PendingCommands = Registry->Inbox ? static_cast<int32>(Registry->Inbox->PendingCount()) : 0;
	Stats.DeferredQueueRejected = Registry->Inbox ? Registry->Inbox->RejectedSubmissions() : 0;
	Stats.SchedulerTimeMs = Registry->LastSchedulerMs;
	Stats.SchedulerOverrunMs = Registry->LastSchedulerOverrunMs;
	Stats.OverdueExpiry = static_cast<int32>(Registry->Expiry.CountDue(Id.Value, GetWorld()->GetTimeSeconds(), FPlatformTime::Seconds()));
	const int32 WarmCount = Pool->bTargetFree ? Stats.Free : Stats.Live;
	Stats.PendingPrewarm = FMath::Max(0, Pool->PrewarmTarget - WarmCount);
	if (Pool->bHasPendingTickets)
	{
		const FPrewarmDemand Demand = Registry->Prewarm.GetDemand(Id.Value);
		Stats.PendingPrewarm = FMath::Max3(Stats.PendingPrewarm, static_cast<int32>(Demand.FreeTarget) - Stats.Free,
			static_cast<int32>(Demand.LiveTarget) - Stats.Live);
	}
	Stats.SnapshotTimeSeconds = FPlatformTime::Seconds();
	return Stats;
}

TArray<FActorPoolId> UActorPoolSubsystem::EnumeratePools() const
{
	TArray<FActorPoolId> Result;
	if (IsInGameThread() && Registry && !Registry->bClosing)
	{
		Result.Reserve(Registry->Pools.Num());
		for (const auto& Entry : Registry->Pools)
		{
			Result.Add({ Registry->Epoch, Entry.Key });
		}
	}
	return Result;
}

bool UActorPoolSubsystem::ValidatePool(FActorPoolId Id) const
{
	const FRegisteredPool* Pool = IsInGameThread() && Registry && !Registry->bMutating ? Registry->Find(Id) : nullptr;
	if (!Pool || !Pool->Storage.Validate() || Pool->Actors.Num() != static_cast<int32>(Pool->Storage.GetCounts().GetLive()))
	{
		return false;
	}
	for (const auto& Entry : Pool->Actors)
	{
		const FSlotLocation* Location = Registry->Reverse.Find(Entry.Value.Key);
		if (!Location || Location->Slot != Entry.Key || Location->Pool != Id.Value || Entry.Value.bInvalidated)
		{
			return false;
		}
	}
	return true;
}

TSharedPtr<FCommandInbox, ESPMode::ThreadSafe> UActorPoolSubsystem::GetDeferredEndpoint(uint64& OutWorldEpoch) const
{
	OutWorldEpoch = 0;
	if (!IsInGameThread() || !Registry || Registry->bClosing || !Registry->Inbox)
	{
		return {};
	}
	OutWorldEpoch = Registry->Epoch;
	return Registry->Inbox;
}

void UActorPoolSubsystem::PumpDeferredCommands(double Now, int32 Quota)
{
	const TSharedPtr<FCommandInbox, ESPMode::ThreadSafe> Inbox = Registry->Inbox;
	if (!Inbox)
	{
		return;
	}
	const double Timeout = FMath::Max(0.01, GetDefault<UActorPoolSettings>()->DeferredClaimTimeoutSeconds);
	const uint64 Epoch = Registry->Epoch;
	for (int32 Index = 0; Index < Quota && Registry && !Registry->bClosing; ++Index)
	{
		FCompletion Reclaimed;
		if (Inbox->ReclaimOne(Now, 8, Reclaimed) && Reclaimed.OwnedLease.Generation)
		{
			const FTicket& Lease = Reclaimed.OwnedLease;
			static_cast<void>(Release({ Epoch, Lease.Generation, Lease.Pool, Lease.Slot }, EActorPoolReleaseReason::Expired));
		}
		FCommandTicket Ticket;
		FCommand Command;
		bool bCanceled = false;
		if (!Registry || Registry->bClosing || !Inbox->Take(Now + Timeout, Ticket, Command, bCanceled))
		{
			break;
		}
		if (bCanceled)
		{
			continue;
		}
		FCompletion Completion;
		if (Command.Kind == ECommandKind::Acquire)
		{
			const auto& P = Command.Location;
			const auto& Q = Command.Rotation;
			const auto& S = Command.Scale;
			FActorPoolAcquireParams Params;
			Params.Transform = FTransform(FQuat(Q[0], Q[1], Q[2], Q[3]), FVector(P[0], P[1], P[2]), FVector(S[0], S[1], S[2]));
			Params.LifetimeSeconds = Command.Lifetime;
			Params.RecyclePriority = Command.Priority;
			const FActorPoolAcquireResult Result = Acquire({ Epoch, Command.Target.Pool }, Params);
			Completion.ResultCode = static_cast<uint8>(Result.Error);
			if (Result.Succeeded())
			{
				Completion.OwnedLease = { Result.Handle.PoolId, Result.Handle.SlotIndex, Result.Handle.Generation };
			}
		}
		else if (Command.Kind == ECommandKind::Release)
		{
			const auto& Lease = Command.Target;
			Completion.ResultCode = static_cast<uint8>(Release({ Epoch, Lease.Generation, Lease.Pool, Lease.Slot },
				EActorPoolReleaseReason::Completed));
		}
		else
		{
			Completion.ResultCode = static_cast<uint8>(EActorPoolAcquireError::InvalidParameters);
		}
		if (Inbox->Complete(Ticket, Completion, FPlatformTime::Seconds() + Timeout) != EInboxResult::Accepted && Completion.OwnedLease.Generation)
		{
			const FTicket& Lease = Completion.OwnedLease;
			static_cast<void>(Release({ Epoch, Lease.Generation, Lease.Pool, Lease.Slot }, EActorPoolReleaseReason::Invalidated));
		}
	}
}

bool UActorPoolSubsystem::IsTickable() const
{
	if (!Registry || !Registry->bWorldReady || Registry->bClosing || !Super::IsTickable())
	{
		return false;
	}
	FTicket WakingTrim;
	return Registry->Ready.Count() > 0 || Registry->Expiry.Count() > 0 || (Registry->Inbox && Registry->Inbox->HasWork()) || (Registry->TrimWake.Count() > 0 && Registry->TrimWake.PeekDue(EClock::Real, FPlatformTime::Seconds(), WakingTrim));
}

void UActorPoolSubsystem::Tick(float DeltaTime)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(ActorPool_Scheduler);
	if (!IsTickable() || Registry->bMutating)
	{
		return;
	}

	const UActorPoolSettings& Settings = *GetDefault<UActorPoolSettings>();
	const double Started = FPlatformTime::Seconds();
	PumpDeferredCommands(Started, FMath::Max(1, Settings.MaxDeferredPerFrame));
	if (!Registry || Registry->bClosing)
	{
		return;
	}
	TGuardValue Mutation(Registry->bMutating, true);
	Registry->BeginFrame();
	const double BudgetSeconds = FMath::Max(0.0, Settings.SchedulerBudgetMs) / 1000.0;
	ON_SCOPE_EXIT
	{
		Registry->LastSchedulerMs = (FPlatformTime::Seconds() - Started) * 1000.0;
		Registry->LastSchedulerOverrunMs = FMath::Max(0.0, Registry->LastSchedulerMs - BudgetSeconds * 1000.0);
		CSV_CUSTOM_STAT(ActorPool, SchedulerMs, static_cast<float>(Registry->LastSchedulerMs), ECsvCustomStatOp::Max);
		CSV_CUSTOM_STAT(ActorPool, SchedulerOverrunMs, static_cast<float>(Registry->LastSchedulerOverrunMs), ECsvCustomStatOp::Max);
	};
	const double GameNow = GetWorld()->GetTimeSeconds();
	for (int32 Index = 0; Index < FMath::Max(1, Settings.MaxExpiryPerFrame) && !Registry->bClosing; ++Index)
	{
		FTicket Ticket;
		const EClock Preferred = Registry->NextExpiryClock;
		Registry->NextExpiryClock = Preferred == EClock::Game ? EClock::Real : EClock::Game;
		const EClock Other = Preferred == EClock::Game ? EClock::Real : EClock::Game;
		const auto NowFor = [&](EClock Clock) { return Clock == EClock::Game ? GameNow : Started; };
		if (!Registry->Expiry.PopDue(Preferred, NowFor(Preferred), Ticket) && !Registry->Expiry.PopDue(Other, NowFor(Other), Ticket))
		{
			break;
		}
		const FActorPoolId Id{ Registry->Epoch, Ticket.Pool };
		FRegisteredPool* Pool = Registry->Find(Id);
		if (Pool && Pool->Storage.Resolve({ Ticket.Slot, Ticket.Generation }))
		{
			++Pool->Stats.ExpiredLeases;
			ReleaseInternal(MakeHandle(Id, { Ticket.Slot, Ticket.Generation }), EActorPoolReleaseReason::Expired);
		}
		Registry->FlushInvalidations();
	}

	FTicket WakingTrim;
	while (!Registry->bClosing && Registry->TrimWake.PopDue(EClock::Real, Started, WakingTrim))
	{
		if (FRegisteredPool* Pool = Registry->Find(FActorPoolId{ Registry->Epoch, WakingTrim.Pool }))
		{
			Pool->bTrimWaiting = false;
			Registry->Ready.SetDemand(WakingTrim.Pool, EWork::Trim, 1, static_cast<EPriority>(Pool->Definition.Options.Priority));
		}
	}

	// Bound visits even when every pending job is blocked by a cap or fence.
	size_t Remaining = Registry->Ready.Count() + FMath::Max(1, Settings.MaxSpawnsPerFrame) + FMath::Max(1, Settings.MaxDestroysPerFrame);
	size_t Blocked = 0;
	FReadyWork Work;
	while (Remaining > 0 && Blocked < Registry->Ready.Count() && !Registry->bClosing && FPlatformTime::Seconds() - Started < BudgetSeconds && Registry->Ready.Pop(Work))
	{
		--Remaining;
		const int32 OperationsBefore = Registry->CreatesThisFrame + Registry->DestroysThisFrame;
		const FActorPoolId Id{ Registry->Epoch, Work.Pool };
		FRegisteredPool* Pool = Registry->Find(Id);
		bool bComplete = !Pool;
		bool bRemove = false;
		if (Pool)
		{
			const FCounts Counts = Pool->Storage.GetCounts();
			const int32 DestroyLimit = FMath::Max(1, Settings.MaxDestroysPerFrame);
			switch (Work.Kind)
			{
				case EWork::Grow:
				{
					const auto UpdateDemand = [&](const FCounts& Current, bool bCreated) {
						const uint32 LegacyCount = Pool->bTargetFree ? Current.Free : Current.GetLive();
						if (LegacyCount >= static_cast<uint32>(Pool->PrewarmTarget))
						{
							Pool->PrewarmTarget = 0;
						}
						if (Pool->bHasPendingTickets)
						{
							Registry->Prewarm.Observe(Id.Value, Current.Free, Current.GetLive(), bCreated, GFrameCounter);
							Pool->bHasPendingTickets = Registry->Prewarm.GetDemand(Id.Value).HasPending();
						}
						return Pool->PrewarmTarget > 0 || Pool->bHasPendingTickets;
					};
					bComplete = Pool->bDraining || !UpdateDemand(Counts, false);
					if (!bComplete)
					{
						const EActorPoolAcquireError Result = CreateFreeActor(Id);
						if (Result == EActorPoolAcquireError::None)
						{
							bComplete = !UpdateDemand(Pool->Storage.GetCounts(), true);
						}
						else if (Result == EActorPoolAcquireError::SpawnFailed || Result == EActorPoolAcquireError::ResetFailed || Result == EActorPoolAcquireError::InvalidWorld)
						{
							Registry->Prewarm.FailPool(Id.Value, static_cast<uint8>(Result), GFrameCounter);
							Pool->bHasPendingTickets = false;
							Pool->PrewarmTarget = 0;
							bComplete = true;
						}
					}
					break;
				}
				case EWork::Trim:
				{
					const auto& Options = Pool->Definition.Options;
					const FSlotIndex Slot = Pool->FreeOrder.Peek().Slot;
					Pool->bTrimWaiting = false;
					Registry->TrimWake.Remove({ Id.Value, 0, 1 });
					const bool bQuotaTrim = Pool->NeedsQuotaTrim();
					const bool bRetentionTrim = Pool->TrimRemaining > 0 && Counts.GetLive() > static_cast<uint32>(Options.MinCapacity) && (Pool->bExplicitTrim || Counts.Free > static_cast<uint32>(Options.TargetFree));
					bComplete = Pool->bDraining || Slot == InvalidSlot || !(bQuotaTrim || bRetentionTrim);
					if (!bComplete && Registry->DestroysThisFrame < DestroyLimit)
					{
						const FActorRecord* Record = Pool->Actors.Find(Slot);
						if (Record && (bQuotaTrim || Started - Record->FreeSince >= Options.ShrinkDelaySec))
						{
							RetireActor(Id, Slot, EActorPoolReleaseReason::Trimmed);
							Pool->TrimRemaining = FMath::Max(0, Pool->TrimRemaining - 1);
							Registry->FlushInvalidations();
							bComplete = Pool->TrimRemaining == 0 && !Pool->NeedsQuotaTrim();
							const uint32 Previous = Pool->Storage.GetCapacity();
							Pool->Storage.ReclaimVacantTail(1, Pool->Definition.Options.ReserveSlots);
							Registry->ResidentSlots -= Previous - Pool->Storage.GetCapacity();
						}
						else if (Record)
						{
							Pool->bTrimWaiting = Registry->TrimWake.Set({ Id.Value, 0, 1 }, EClock::Real,
								Record->FreeSince + Options.ShrinkDelaySec);
							bComplete = Pool->bTrimWaiting;
						}
					}
					if (bComplete && !Pool->bTrimWaiting)
					{
						Pool->bExplicitTrim = false;
						Pool->TrimRemaining = 0;
					}
					break;
				}
				case EWork::Drain:
					if (Registry->DestroysThisFrame < DestroyLimit)
					{
						if (const FSlotIndex Free = Pool->Storage.PeekFree(); Free != InvalidSlot)
						{
							RetireActor(Id, Free, EActorPoolReleaseReason::Drained);
						}
						else if (Pool->bForceDrain && Counts.Active > 0)
						{
							const FLease Lease = Pool->Storage.GetActiveLease(Pool->Storage.GetActiveSlots().back());
							ReleaseInternal(MakeHandle(Id, Lease), EActorPoolReleaseReason::Forced);
						}
					}
					break;
				case EWork::Retire:
					if (!Pool->PendingDestruction.IsEmpty() && Registry->DestroysThisFrame < DestroyLimit)
					{
						const FSlotIndex Slot = Pool->PendingDestruction.Pop(EAllowShrinking::No);
						if (FActorRecord* Record = Pool->Actors.Find(Slot))
						{
							Record->bDestroyQueued = false;
							RetireActor(Id, Slot, EActorPoolReleaseReason::Drained);
						}
					}
					bComplete = Pool->PendingDestruction.IsEmpty();
					break;
				case EWork::Fence:
					if (!Pool->PendingFences.IsEmpty())
					{
						Pool->NextFence %= Pool->PendingFences.Num();
						const FSlotIndex Slot = Pool->PendingFences[Pool->NextFence];
						FActorRecord* Record = Pool->Actors.Find(Slot);
						AActor* Actor = Record && !Record->bInvalidated ? Record->Actor.Get() : nullptr;
						const bool bMustRetire = Pool->bDraining || Pool->NeedsQuotaTrim();
						if (Actor && (!bMustRetire || Registry->DestroysThisFrame < DestroyLimit) && Record->Plan.IsFenceComplete(*Actor) && !Record->bInvalidated && !Registry->bClosing)
						{
							static_cast<void>(Pool->Storage.FinishQuarantine(Record->QuarantinedLease, !bMustRetire));
							Record->QuarantinedLease = {};
							Pool->PendingFences.RemoveAtSwap(Pool->NextFence, 1, EAllowShrinking::No);
							Record->FreeSince = Started;
							if (bMustRetire)
							{
								RetireActor(Id, Slot, Pool->bDraining ? EActorPoolReleaseReason::Drained : EActorPoolReleaseReason::Trimmed);
							}
							else
							{
								static_cast<void>(Pool->FreeOrder.Insert({ Slot, 1 }, 0));
							}
						}
						else
						{
							++Pool->NextFence;
						}
					}
					bComplete = Pool->PendingFences.IsEmpty();
					break;
			}

			Registry->FlushInvalidations();
			if (Work.Kind == EWork::Drain && Pool->Storage.GetCounts().GetAdmissionUsed() == 0)
			{
				bComplete = true;
				bRemove = true;
			}
		}

		Registry->Ready.Complete(Work, bComplete);
		Blocked = bComplete || OperationsBefore != Registry->CreatesThisFrame + Registry->DestroysThisFrame ? 0 : Blocked + 1;
		if (bRemove)
		{
			Registry->Ready.SetDemand(Id.Value, EWork::Fence, 0);
			Registry->Ready.SetDemand(Id.Value, EWork::Retire, 0);
			Registry->ResidentSlots -= Pool->Storage.GetCapacity();
			Registry->Keys.Remove(Pool->Key);
			Registry->Pools.Remove(Id.Value);
			RetainedConfigurationObjects.Reset();
			for (const auto& Entry : Registry->Pools)
			{
				RetainedConfigurationObjects.AddUnique(Entry.Value->Definition.ActorClass.Get());
				if (UActorPoolProfile* Profile = Entry.Value->Profile.Get())
				{
					RetainedConfigurationObjects.AddUnique(Profile);
				}
			}
		}
	}
}

void UActorPoolSubsystem::OnTrackedActorEndPlay(AActor* Actor, EEndPlayReason::Type Reason)
{
	if (!Registry || Registry->bClosing)
	{
		return;
	}
	FSlotLocation Location{};
	if (!Registry->Reverse.RemoveAndCopyValue(FObjectKey(Actor), Location))
	{
		return;
	}
	TUniquePtr<FRegisteredPool>* Pool = Registry->Pools.Find(Location.Pool);
	if (!Pool)
	{
		return;
	}
	if (FActorRecord* Record = (*Pool)->Actors.Find(Location.Slot))
	{
		const FLease Lease = (*Pool)->Storage.GetActiveLease(Location.Slot);
		if (Lease.Generation)
		{
			Registry->LeaseWork.Clear(GetWorld()->GetTimerManager(), MakeHandle({ Registry->Epoch, Location.Pool }, Lease));
		}
		if ((*Pool)->Storage.GetState(Location.Slot) != ESlotState::Retiring)
		{
			++(*Pool)->Stats.ExternalDestructions;
		}
		Record->bInvalidated = true;
		Registry->Invalidations.Add(Location);
		if (!Registry->bMutating)
		{
			Registry->FlushInvalidations();
		}
	}
}
