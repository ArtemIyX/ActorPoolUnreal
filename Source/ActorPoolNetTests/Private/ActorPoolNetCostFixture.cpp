#include "ActorPoolNetCostFixture.h"

#include "ActorPoolNetworkAdapter.h"
#include "ActorPoolSubsystem.h"
#include "Components/SceneComponent.h"
#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolNetCost, Log, All);

namespace
{
	enum class ECostMode : uint8
	{
		Native,
		Pooled,
		ServerOnly
	};

	constexpr int32 LifetimeCount = 16;
	constexpr int32 StepCount = 2 * LifetimeCount;
	constexpr double StepInterval = 0.125;
	constexpr double JoinSettleInterval = 0.75;
	constexpr double MaxConfirmationTime = 2.0;

	bool IsActiveStep(int32 Step)
	{
		return Step % 2 == 0;
	}

	FTransform StepTransform(int32 Step)
	{
		return FTransform(FVector(1000.0 + Step * 25.0, 0.0, 300.0));
	}

	bool UsesGenericReplication(const UWorld& World)
	{
		const UNetDriver* Driver = World.GetNetDriver();
		return Driver && !Driver->IsUsingIrisReplication() && !Driver->GetReplicationSystem() && !Driver->GetReplicationDriver();
	}
} // namespace

AActorPoolNetCostNative::AActorPoolNetCostNative()
{
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	bReplicates = true;
	bAlwaysRelevant = true;
	SetReplicatingMovement(false);
	SetActorEnableCollision(false);
}

AActorPoolNetCostPooled::AActorPoolNetCostPooled()
{
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	bAlwaysRelevant = true;
}

AActorPoolNetCostProxy::AActorPoolNetCostProxy()
{
	SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("Root")));
	SetActorEnableCollision(false);
}

void AActorPoolNetCostController::ClientObserveCostStep_Implementation(uint8 Mode, int32 Step)
{
	RequestedMode = Mode;
	RequestedStep = Step;
	if (RequestedMode == static_cast<uint8>(ECostMode::ServerOnly))
	{
		if (IsActiveStep(Step))
		{
			Proxy = GetWorld()->SpawnActor<AActorPoolNetCostProxy>(AActorPoolNetCostProxy::StaticClass(), StepTransform(Step));
		}
		else if (Proxy && Proxy->Destroy())
		{
			Proxy = nullptr;
		}
	}
}

void AActorPoolNetCostController::PlayerTick(float DeltaSeconds)
{
	Super::PlayerTick(DeltaSeconds);
	if (HasAuthority() || RequestedStep == ObservedStep || !UsesGenericReplication(*GetWorld()))
	{
		return;
	}

	int32 Active = 0;
	int32 Inactive = 0;
	int32 LocalProxyCount = 0;
	const FTransform Transform = StepTransform(RequestedStep);
	const ECostMode Mode = static_cast<ECostMode>(RequestedMode);
	for (TActorIterator<AActorPoolNetCostNative> It(GetWorld()); It; ++It)
	{
		if (Mode != ECostMode::Native || It->IsHidden() || !It->GetActorTransform().Equals(Transform))
		{
			return;
		}
		++Active;
	}
	for (TActorIterator<AActorPoolNetCostPooled> It(GetWorld()); It; ++It)
	{
		if (Mode != ECostMode::Pooled)
		{
			return;
		}
		const int64 Incarnation = It->GetPoolIncarnation();
		if (It->IsCurrentPoolPresentation(Incarnation) && !It->IsHidden())
		{
			if (Incarnation != RequestedStep / 2 + 1 || !It->GetActorTransform().Equals(Transform))
			{
				return;
			}
			++Active;
		}
		else if (It->IsHidden() && Incarnation == RequestedStep / 2 + 1)
		{
			++Inactive;
		}
		else
		{
			return;
		}
	}
	for (TActorIterator<AActorPoolNetCostProxy> It(GetWorld()); It; ++It)
	{
		if (Mode != ECostMode::ServerOnly || *It != Proxy.Get() || It->GetIsReplicated() || It->IsHidden()
			|| !It->GetActorTransform().Equals(Transform))
		{
			return;
		}
		++LocalProxyCount;
	}

	const bool bActive = IsActiveStep(RequestedStep);
	const bool bExpectedReplica = bActive && Mode != ECostMode::ServerOnly;
	const bool bExpectedRetained = !bActive && Mode == ECostMode::Pooled;
	const bool bExpectedProxy = bActive && Mode == ECostMode::ServerOnly;
	if (Active == int32(bExpectedReplica) && Inactive == int32(bExpectedRetained) && LocalProxyCount == int32(bExpectedProxy))
	{
		ObservedStep = RequestedStep;
		ServerConfirmCostStep(RequestedStep, Active, Inactive, LocalProxyCount);
	}
}

void AActorPoolNetCostController::ServerConfirmCostStep_Implementation(int32 Step, int32 Active, int32 Inactive, int32 LocalProxyCount)
{
	if (AActorPoolNetCostGameMode* Cost = GetWorld()->GetAuthGameMode<AActorPoolNetCostGameMode>())
	{
		Cost->ConfirmStep(*this, Step, Active, Inactive, LocalProxyCount);
	}
}

AActorPoolNetCostGameMode::AActorPoolNetCostGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	PlayerControllerClass = AActorPoolNetCostController::StaticClass();
	DefaultPawnClass = nullptr;
}

void AActorPoolNetCostGameMode::StartPlay()
{
	Super::StartPlay();
	FParse::Value(FCommandLine::Get(), TEXT("ActorPoolNetCostMode="), ModeName);
	FParse::Value(FCommandLine::Get(), TEXT("ActorPoolNetCostOut="), OutputPath);
	if (ModeName == TEXT("native"))
	{
		Mode = static_cast<uint8>(ECostMode::Native);
	}
	else if (ModeName == TEXT("pooled"))
	{
		Mode = static_cast<uint8>(ECostMode::Pooled);
	}
	else if (ModeName == TEXT("server-only"))
	{
		Mode = static_cast<uint8>(ECostMode::ServerOnly);
	}
	else
	{
		Finish(TEXT("Invalid network cost mode"));
		return;
	}
	if (OutputPath.IsEmpty() || GetNetMode() != NM_DedicatedServer || !UsesGenericReplication(*GetWorld()))
	{
		Finish(TEXT("Network cost requires a report path and Generic dedicated server mode"));
		return;
	}

	UActorPoolSubsystem* Pool = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Pool)
	{
		Finish(TEXT("ActorPool world subsystem unavailable"));
		return;
	}
	const ECostMode Selected = static_cast<ECostMode>(Mode);
	if (Selected != ECostMode::Native)
	{
		FActorPoolDefinition Definition;
		Definition.ActorClass = Selected == ECostMode::Pooled ? AActorPoolNetCostPooled::StaticClass() : AActorPoolNetCostProxy::StaticClass();
		Definition.ProfileName = TEXT("NetworkCost");
		Definition.Options.NetworkMode = Selected == ECostMode::Pooled ? EActorPoolNetworkMode::ReplicatedAuthoritative : EActorPoolNetworkMode::ServerOnly;
		if (Selected == ECostMode::Pooled)
		{
			if (!ActorPool::Net::RegisterAwakeAdapter(*Pool))
			{
				Finish(TEXT("Network cost adapter registration failed"));
				return;
			}
			Definition.Options.AdapterName = ActorPool::Net::GetAwakeAdapterName();
		}
		Definition.Options.MaxCapacity = 1;
		Definition.Options.ReserveSlots = 1;
		PoolId = Pool->RegisterPool(Definition).Id;
		if (!PoolId.IsSet() || Pool->PrewarmImmediate(PoolId, 1) != 1)
		{
			Finish(TEXT("Network cost prewarm failed"));
			return;
		}
	}
	OperationMicros.Reserve(StepCount);
	UE_LOG(LogActorPoolNetCost, Display, TEXT("ActorPool network cost ready"));
}

void AActorPoolNetCostGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);
	AActorPoolNetCostController* Client = Cast<AActorPoolNetCostController>(NewPlayer);
	if (LoginTime != 0.0 || !Client || !Client->GetNetConnection())
	{
		Finish(TEXT("Network cost requires exactly one remote observer"));
		return;
	}
	Observer = Client;
	Connection = Client->GetNetConnection();
	LoginTime = FPlatformTime::Seconds();
}

void AActorPoolNetCostGameMode::Logout(AController* Exiting)
{
	Super::Logout(Exiting);
	if (!bFinished)
	{
		Finish(TEXT("Network cost observer disconnected before completion"));
	}
}

void AActorPoolNetCostGameMode::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bFinished || LoginTime == 0.0)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (!Observer.IsValid() || !Connection.IsValid() || Observer->GetNetConnection() != Connection.Get())
	{
		Finish(TEXT("Network cost connection changed"));
		return;
	}
	if (Now - LoginTime < JoinSettleInterval || Now - StepStart < StepInterval)
	{
		return;
	}
	if (Published != Confirmed)
	{
		if (Now - StepStart > MaxConfirmationTime)
		{
			Finish(TEXT("Network cost observer did not confirm the step"));
		}
		return;
	}
	if (Published == StepCount)
	{
		Finish();
		return;
	}
	if (Published == 0)
	{
		Initial = FConnectionTotals::Read(*Connection);
		WindowStart = Now;
	}
	UActorPoolSubsystem* Pool = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Pool || !RunStep(*Pool, Published))
	{
		Finish(TEXT("Network cost acquire/release or spawn/destroy failed"));
		return;
	}
	StepStart = Now;
	Observer->ClientObserveCostStep(Mode, Published);
	++Published;
}

bool AActorPoolNetCostGameMode::RunStep(UActorPoolSubsystem& Pool, int32 Step)
{
	const uint64 Begin = FPlatformTime::Cycles64();
	bool bSucceeded = false;
	if (IsActiveStep(Step))
	{
		const FTransform Transform = StepTransform(Step);
		if (PoolId.IsSet())
		{
			FActorPoolAcquireParams Params;
			Params.Transform = Transform;
			const FActorPoolAcquireResult Result = Pool.Acquire(PoolId, Params);
			Actor = Result.Actor;
			Lease = Result.Handle;
			bSucceeded = Result.Succeeded() && Pool.Resolve(Lease) == Actor;
		}
		else
		{
			Actor = GetWorld()->SpawnActor<AActorPoolNetCostNative>(AActorPoolNetCostNative::StaticClass(), Transform);
			bSucceeded = Actor != nullptr;
		}
		bSucceeded = bSucceeded && Actor->GetActorTransform().Equals(Transform) && !Actor->IsHidden();
	}
	else if (Actor)
	{
		bSucceeded = PoolId.IsSet()
			? Pool.Release(Lease, EActorPoolReleaseReason::Completed) == EActorPoolReleaseResult::Released && !Pool.Resolve(Lease)
			: Actor->Destroy();
		Actor = nullptr;
	}

	OperationMicros.Add(FPlatformTime::ToSeconds64(FPlatformTime::Cycles64() - Begin) * 1.0e6);
	return bSucceeded;
}

void AActorPoolNetCostGameMode::ConfirmStep(AActorPoolNetCostController& Sender, int32 Step, int32 Active, int32 Inactive, int32 LocalProxyCount)
{
	if (bFinished)
	{
		return;
	}
	const ECostMode Selected = static_cast<ECostMode>(Mode);
	const bool bActive = IsActiveStep(Step);
	if (Observer.Get() != &Sender || Sender.GetNetConnection() != Connection.Get() || Confirmed != Step || Published != Step + 1
		|| Active != int32(bActive && Selected != ECostMode::ServerOnly) || Inactive != int32(!bActive && Selected == ECostMode::Pooled)
		|| LocalProxyCount != int32(bActive && Selected == ECostMode::ServerOnly))
	{
		Finish(TEXT("Network cost observer returned an unexpected acknowledgement"));
		return;
	}
	LongestConfirmationMs = FMath::Max(LongestConfirmationMs, (FPlatformTime::Seconds() - StepStart) * 1000.0);
	ActiveReplicas += Active;
	InactiveReplicas += Inactive;
	LocalProxies += LocalProxyCount;
	++Confirmed;
}

AActorPoolNetCostGameMode::FConnectionTotals AActorPoolNetCostGameMode::FConnectionTotals::Read(const UNetConnection& Source)
{
	return { Source.InTotalBytes, Source.OutTotalBytes, Source.InTotalPackets, Source.OutTotalPackets };
}

void AActorPoolNetCostGameMode::Finish(const TCHAR* Error)
{
	if (bFinished)
	{
		return;
	}
	bFinished = true;
	bool bSuccess = Error == nullptr;
	if (bSuccess)
	{
		const double Elapsed = FPlatformTime::Seconds() - WindowStart;
		const FConnectionTotals End = FConnectionTotals::Read(*Connection);
		FString Summary(TEXT("mode,lifetimes,confirmed_steps,elapsed_sec,server_in_bytes,server_out_bytes,server_in_packets,server_out_packets,active_replica_observations,inactive_replica_observations,local_proxy_observations,max_confirmation_ms\n"));
		Summary.Appendf(TEXT("%s,%d,%d,%.7f,%d,%d,%d,%d,%d,%d,%d,%.7f\n"), *ModeName, LifetimeCount, Confirmed, Elapsed,
			End.InBytes - Initial.InBytes, End.OutBytes - Initial.OutBytes, End.InPackets - Initial.InPackets,
			End.OutPackets - Initial.OutPackets, ActiveReplicas, InactiveReplicas, LocalProxies, LongestConfirmationMs);

		FString Timing(TEXT("step,active,server_lifecycle_us\n"));
		for (int32 Index = 0; Index < OperationMicros.Num(); ++Index)
		{
			Timing.Appendf(TEXT("%d,%d,%.7f\n"), Index, int32(IsActiveStep(Index)), OperationMicros[Index]);
		}
		bSuccess = End.InBytes > Initial.InBytes && End.OutBytes > Initial.OutBytes
			&& End.InPackets > Initial.InPackets && End.OutPackets > Initial.OutPackets
			&& FFileHelper::SaveStringToFile(Timing, *FPaths::ChangeExtension(OutputPath, TEXT("steps.csv")))
			&& FFileHelper::SaveStringToFile(Summary, *OutputPath);
	}
	if (bSuccess)
	{
		UE_LOG(LogActorPoolNetCost, Display, TEXT("ActorPool network cost completed for %s"), *ModeName);
	}
	else
	{
		UE_LOG(LogActorPoolNetCost, Error, TEXT("%s"), Error ? Error : TEXT("Could not save network cost evidence"));
	}
	FPlatformMisc::RequestExitWithStatus(!bSuccess, bSuccess ? 0 : 1, TEXT("ActorPool network cost"));
}
