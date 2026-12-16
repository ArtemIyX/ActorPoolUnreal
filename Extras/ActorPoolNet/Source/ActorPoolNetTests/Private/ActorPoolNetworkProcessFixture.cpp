#include "ActorPoolNetworkProcessFixture.h"

#include "ActorPoolNetTestActor.h"
#include "ActorPoolNetworkAdapter.h"
#include "ActorPoolSubsystem.h"
#include "Components/SceneComponent.h"
#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "Engine/NetworkObjectList.h"
#include "Engine/ReplicationDriver.h"
#include "Engine/TargetPoint.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolNetProcess, Log, All);

namespace
{
	constexpr double FirstX = 1100.0;
	constexpr double MotionX = 1110.0;
	constexpr double NextMotionX = 1120.0;
	constexpr double SecondX = 1200.0;
	constexpr double ThirdX = 1300.0;
	constexpr double TransferX = 1400.0;
	constexpr double TrimX = 1500.0;
	constexpr double OriginalInstigatorX = -120.0;
	constexpr double TransferredInstigatorX = -240.0;

	FString GetPeerName()
	{
		FString Peer;
		FParse::Value(FCommandLine::Get(), TEXT("ActorPoolPeer="), Peer);
		return Peer;
	}

	bool VerifyLocalPool(UActorPoolSubsystem& Service)
	{
		FActorPoolDefinition Definition;
		Definition.ActorClass = ATargetPoint::StaticClass();
		Definition.ProfileName = TEXT("NetworkProcessLocalFixture");
		Definition.Options.NetworkMode = EActorPoolNetworkMode::Local;
		Definition.Options.MaxCapacity = 1;
		const FActorPoolRegistrationResult Registration = Service.RegisterPool(Definition);
		if (!Registration.Succeeded() || Service.PrewarmImmediate(Registration.Id, 1) != 1)
		{
			return false;
		}
		const FActorPoolAcquireResult Result = Service.Acquire(Registration.Id, {});
		return Result.Succeeded() && Result.Actor->GetWorld() == Service.GetWorld() && !Result.Actor->GetIsReplicated() && Service.Release(Result.Handle, EActorPoolReleaseReason::Completed) == EActorPoolReleaseResult::Released;
	}

	bool VerifyClientPoolModes(UWorld& World)
	{
		UActorPoolSubsystem* Service = World.GetSubsystem<UActorPoolSubsystem>();
		if (World.GetNetMode() != NM_Client || !Service || !VerifyLocalPool(*Service))
		{
			UE_LOG(LogActorPoolNetProcess, Error, TEXT("ActorPoolNetProcess FAIL: Remote Local profile did not complete a lease"));
			return false;
		}
		FActorPoolDefinition Definition;
		Definition.ActorClass = ATargetPoint::StaticClass();
		Definition.ProfileName = TEXT("NetworkProcessLocalFixture");
		Definition.Options.NetworkMode = EActorPoolNetworkMode::ServerOnly;
		Definition.Options.MaxCapacity = 1;
		const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
		if (Registration.Error != EActorPoolRegistrationError::UnsupportedMode || Registration.Id.IsSet())
		{
			UE_LOG(LogActorPoolNetProcess, Error, TEXT("ActorPoolNetProcess FAIL: Remote ServerOnly profile was not rejected by mode"));
			return false;
		}
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess POOL_MODES Client LocalAccepted ServerOnlyRejected"));
		return true;
	}

	bool VerifyFixtureBackend(const UNetDriver& Driver, bool bServer)
	{
		FString Expected(TEXT("Generic"));
		FParse::Value(FCommandLine::Get(), TEXT("ActorPoolExpectedBackend="), Expected);
		if (!bServer && Expected == TEXT("ReplicationGraph"))
		{
			// Replication Graph selects server replication. Its clients use the generic wire driver.
			Expected = TEXT("Generic");
		}

		FString Actual(TEXT("Generic"));
		if (Driver.IsUsingIrisReplication())
		{
			Actual = Driver.GetReplicationSystem() ? TEXT("Iris") : TEXT("UninitializedIris");
		}
		else if (const UReplicationDriver* ReplicationDriver = Driver.GetReplicationDriver())
		{
			const FString DriverClass = ReplicationDriver->GetClass()->GetPathName();
			Actual = DriverClass == TEXT("/Script/ReplicationGraph.BasicReplicationGraph")
				? FString(TEXT("ReplicationGraph"))
				: DriverClass;
		}

		if (Actual != Expected || Driver.IsServer() != bServer)
		{
			UE_LOG(LogActorPoolNetProcess, Error, TEXT("ActorPoolNetProcess BACKEND_MISMATCH %s expected=%s actual=%s"),
				bServer ? TEXT("Server") : TEXT("Client"), *Expected, *Actual);
			return false;
		}
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess BACKEND %s %s"),
			bServer ? TEXT("Server") : TEXT("Client"), *Actual);
		return true;
	}
} // namespace

AActorPoolServerOnlyTestActor::AActorPoolServerOnlyTestActor()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

AActorPoolMotionTestActor::AActorPoolMotionTestActor()
{
	bEnableVersionedMotion = true;
}

AActorPoolProcessInstigator::AActorPoolProcessInstigator()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	bReplicates = true;
	bAlwaysRelevant = true;
}

void AActorPoolProcessController::PlayerTick(float DeltaSeconds)
{
	Super::PlayerTick(DeltaSeconds);
	if (HasAuthority() || !IsLocalController())
	{
		return;
	}

	if (!bCheckedBackend)
	{
		const UNetDriver* Driver = GetWorld()->GetNetDriver();
		if (!Driver || !GetWorld()->HasBegunPlay())
		{
			return;
		}
		bCheckedBackend = true;
		bClientFixtureReady = VerifyFixtureBackend(*Driver, false) && VerifyClientPoolModes(*GetWorld());
	}
	if (!bClientFixtureReady)
	{
		return;
	}

	bSawServerOnlyReplica |= static_cast<bool>(TActorIterator<AActorPoolServerOnlyTestActor>(GetWorld()));
	bool bFoundReplica = false;
	bool bFoundTrimReplica = false;
	int64 NewTrimIncarnation = 0;
	int64 SurvivingIncarnation = 0;
	for (TActorIterator<AActorPoolNetTestActor> It(GetWorld()); It; ++It)
	{
		AActorPoolNetTestActor& ReplicatedActor = **It;
		const int64 Incarnation = ReplicatedActor.GetPoolIncarnation();
		const bool bPresenting = ReplicatedActor.IsCurrentPoolPresentation(Incarnation);
		const double PresentedX = ReplicatedActor.GetActorLocation().X;
		if (TrimReplica.Get() == &ReplicatedActor || (bPresenting && FMath::IsNearlyEqual(PresentedX, TrimX)))
		{
			TrimReplica = &ReplicatedActor;
			bFoundTrimReplica = true;
			if (bPresenting && ObservedTrimIncarnation == 0)
			{
				NewTrimIncarnation = Incarnation;
			}
			continue;
		}

		bFoundReplica = true;
		if (bPresenting && FMath::IsNearlyEqual(PresentedX, TransferX) && PreviousReplica.Get() == &ReplicatedActor)
		{
			SurvivingIncarnation = Incarnation;
		}
		const bool bSameReplica = PreviousReplica.Get() == &ReplicatedActor;
		if (bSameReplica && !bPresenting && ReplicatedActor.IsHidden() && Incarnation > LastDormantIncarnation && ReplicatedActor.NetDormancy == DORM_DormantAll && !ReplicatedActor.GetOwner() && !ReplicatedActor.GetInstigator())
		{
			LastDormantIncarnation = Incarnation;
			ServerObservePoolDormancy(Incarnation, bSawServerOnlyReplica);
		}
		if (Incarnation > 0 && !bPresenting && ReplicatedActor.IsHidden() && !ReplicatedActor.GetInstigator() && LastObservedIncarnation == 0 && !bReportedInactiveJoin && GetPeerName() == TEXT("Inactive"))
		{
			bReportedInactiveJoin = true;
			ServerObserveInactivePoolSnapshot(Incarnation, bSawServerOnlyReplica);
		}
		if (Incarnation == LastObservedIncarnation && bSameReplica && bPresenting && PresentedX != LastObservedMotionX && (FMath::IsNearlyEqual(PresentedX, MotionX) || FMath::IsNearlyEqual(PresentedX, NextMotionX)))
		{
			LastObservedMotionX = PresentedX;
			ServerObservePoolMotion(Incarnation, PresentedX);
		}
		if (Incarnation > LastObservedIncarnation && bPresenting)
		{
			const bool bTransfer = FMath::IsNearlyEqual(PresentedX, TransferX);
			const APawn* PresentedInstigator = ReplicatedActor.GetInstigator();
			const bool bLocallyOwned = ReplicatedActor.GetOwner() == this;
			const double ExpectedInstigatorX = bTransfer ? TransferredInstigatorX : OriginalInstigatorX;
			if (!PresentedInstigator || !FMath::IsNearlyEqual(PresentedInstigator->GetActorLocation().X, ExpectedInstigatorX) || (bTransfer && bLocallyOwned != (GetPeerName() == TEXT("Late"))))
			{
				continue;
			}

			const int64 PreviousIncarnation = LastObservedIncarnation;
			LastObservedIncarnation = Incarnation;
			PreviousReplica = &ReplicatedActor;
			bReportedRemoval = false;
			ServerObservePoolSnapshot(Incarnation, PreviousIncarnation, PresentedX,
				PresentedInstigator->GetActorLocation().X, bLocallyOwned, bSawServerOnlyReplica, bSameReplica);
		}
	}
	if (NewTrimIncarnation > 0)
	{
		ObservedTrimIncarnation = NewTrimIncarnation;
		ServerObserveTrimProbe(ObservedTrimIncarnation, SurvivingIncarnation, false, bSawServerOnlyReplica);
	}
	if (!bFoundTrimReplica && ObservedTrimIncarnation > 0 && !bReportedTrimRemoval)
	{
		bReportedTrimRemoval = true;
		ServerObserveTrimProbe(ObservedTrimIncarnation, SurvivingIncarnation, true, bSawServerOnlyReplica);
	}
	if (!bFoundReplica && LastObservedIncarnation > 0 && !bReportedRemoval)
	{
		bReportedRemoval = true;
		ServerObservePoolReplicaGone(LastObservedIncarnation, bSawServerOnlyReplica);
	}
}

void AActorPoolProcessController::ServerObservePoolSnapshot_Implementation(int64 Incarnation,
	int64 PreviousIncarnation, double PresentedX, double InstigatorX, bool bLocallyOwned, bool bServerOnlyReplicaObserved, bool bSameReplica)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObservePoolSnapshot(*this, Incarnation, PreviousIncarnation, PresentedX, InstigatorX, bLocallyOwned, bServerOnlyReplicaObserved, bSameReplica);
	}
}

void AActorPoolProcessController::ServerObservePoolDormancy_Implementation(int64 Incarnation, bool bServerOnlyReplicaObserved)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObserveDormancy(*this, Incarnation, bServerOnlyReplicaObserved);
	}
}

void AActorPoolProcessController::ServerObservePoolMotion_Implementation(int64 Incarnation, double PresentedX)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObserveMotion(*this, Incarnation, PresentedX);
	}
}

void AActorPoolProcessController::ServerObserveTrimProbe_Implementation(int64 TrimIncarnation, int64 SurvivingIncarnation,
	bool bGone, bool bServerOnlyReplicaObserved)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObserveTrimProbe(*this, TrimIncarnation, SurvivingIncarnation, bGone, bServerOnlyReplicaObserved);
	}
}

void AActorPoolProcessController::ServerObserveInactivePoolSnapshot_Implementation(int64 Incarnation, bool bServerOnlyReplicaObserved)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObserveInactiveJoin(*this, Incarnation, bServerOnlyReplicaObserved);
	}
}

void AActorPoolProcessController::ServerObservePoolReplicaGone_Implementation(int64 LastIncarnation, bool bServerOnlyReplicaObserved)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObservePoolReplicaGone(*this, LastIncarnation, bServerOnlyReplicaObserved);
	}
}

void AActorPoolProcessController::ClientDisconnectForPoolFixture_Implementation()
{
	ConsoleCommand(TEXT("disconnect"), true);
}

AActorPoolNetworkTestGameMode::AActorPoolNetworkTestGameMode()
{
	PlayerControllerClass = AActorPoolProcessController::StaticClass();
	DefaultPawnClass = nullptr;
}

void AActorPoolNetworkTestGameMode::StartPlay()
{
	Super::StartPlay();
	bTestRelevancy = FParse::Param(FCommandLine::Get(), TEXT("ActorPoolTestRelevancy"));
	bDormantIdle = FParse::Param(FCommandLine::Get(), TEXT("ActorPoolTestDormant"));
	bTestMotion = FParse::Param(FCommandLine::Get(), TEXT("ActorPoolTestVersionedMotion"));
	const UNetDriver* Driver = GetWorld()->GetNetDriver();
	if (!Driver || !VerifyFixtureBackend(*Driver, true))
	{
		Fail(TEXT("The authoritative driver does not use the requested replication backend"));
		return;
	}
	UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess READY"));
}

void AActorPoolNetworkTestGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);
	auto* Controller = Cast<AActorPoolProcessController>(NewPlayer);
	if (!Controller || !Controller->GetNetConnection() || bFinished)
	{
		return;
	}
	if (!FirstController)
	{
		FirstController = Controller;
		StartFirstLease(*Controller);
	}
	else if (bSecondObserved && !LateController)
	{
		LateController = Controller;
	}
	else if (bAwaitingInactiveJoin && !InactiveController)
	{
		InactiveController = Controller;
	}
	else
	{
		Fail(TEXT("Unexpected remote connection ordering"));
	}
}

void AActorPoolNetworkTestGameMode::Logout(AController* Exiting)
{
	Super::Logout(Exiting);
	if (bFinished || Exiting != LateController.Get())
	{
		return;
	}
	if (!bAwaitingOwnerDisconnect)
	{
		Fail(TEXT("The owning remote disconnected before its checkpoint"));
		return;
	}

	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || !IsValid(Actor) || Service->Resolve(Lease) != Actor.Get())
	{
		Fail(TEXT("The owning controller disconnected and invalidated the server lease"));
		return;
	}
	UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess OWNER_DISCONNECTED"));

	if (!Service->UnregisterPool(Pool, EActorPoolRemovalPolicy::Drain) || Service->Release(Lease, EActorPoolReleaseReason::Drained) != EActorPoolReleaseResult::Retired || Service->Resolve(Lease) || IsValid(Actor))
	{
		Fail(TEXT("Drain did not retire the authoritative actor after release"));
		return;
	}
	bAwaitingOwnerDisconnect = false;
	bAwaitingDrainRemoval = true;
}

bool AActorPoolNetworkTestGameMode::StartServerOnlyLease(UActorPoolSubsystem& Service)
{
	FActorPoolDefinition Definition;
	Definition.ActorClass = AActorPoolServerOnlyTestActor::StaticClass();
	Definition.ProfileName = TEXT("NetworkProcessServerOnlyFixture");
	Definition.Options.MaxCapacity = 1;
	Definition.Options.NetworkMode = EActorPoolNetworkMode::ServerOnly;
	const FActorPoolRegistrationResult Registration = Service.RegisterPool(Definition);
	if (!Registration.Succeeded() || Service.PrewarmImmediate(Registration.Id, 1) != 1)
	{
		return false;
	}
	const FActorPoolAcquireResult Result = Service.Acquire(Registration.Id, {});
	if (!Result.Succeeded() || Result.Actor->GetIsReplicated())
	{
		return false;
	}
	ServerOnlyLease = Result.Handle;
	return true;
}

void AActorPoolNetworkTestGameMode::StartTrimProbe()
{
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || Service->Resolve(Lease) != Actor.Get() || Service->PrewarmImmediate(Pool, 1) != 1)
	{
		Fail(TEXT("Could not prewarm a free slot beside the active replicated actor"));
		return;
	}
	FActorPoolAcquireParams Params;
	Params.Transform.SetLocation(FVector(TrimX, 0.0, 0.0));
	const FActorPoolAcquireResult Result = Service->Acquire(Pool, Params);
	TrimTarget = Result.Succeeded() ? Cast<AActorPoolNetTestActor>(Result.Actor) : nullptr;
	if (!TrimTarget || TrimTarget == Actor || Service->GetStats(Pool).Active != 2)
	{
		Fail(TEXT("The trim probe did not create an independent active physical actor in the same pool"));
		return;
	}
	TrimLease = Result.Handle;
	TrimTargetIncarnation = TrimTarget->GetPoolIncarnation();
}

void AActorPoolNetworkTestGameMode::ObserveTrimProbe(AActorPoolProcessController& ConnectionOwner,
	int64 TrimIncarnation, int64 SurvivingIncarnation, bool bGone, bool bServerOnlyReplicaObserved)
{
	if (bFinished)
	{
		return;
	}
	const bool bFirstPeer = &ConnectionOwner == FirstController.Get();
	const bool bLatePeer = &ConnectionOwner == LateController.Get();
	if (!bFirstPeer && !bLatePeer)
	{
		return;
	}
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (bServerOnlyReplicaObserved || !Service || TrimIncarnation != TrimTargetIncarnation || SurvivingIncarnation != TransferIncarnation || Service->Resolve(Lease) != Actor.Get())
	{
		Fail(TEXT("Network trim checkpoint lost the separate active replica or changed its incarnation"));
		return;
	}

	if (!bGone)
	{
		bFirstObservedTrimTarget |= bFirstPeer;
		bLateObservedTrimTarget |= bLatePeer;
		if (!bTrimRequested && bFirstObservedTrimTarget && bLateObservedTrimTarget)
		{
			if (Service->Release(TrimLease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released)
			{
				Fail(TEXT("Trim probe release did not leave a free actor"));
				return;
			}
			const FActorPoolStats Stats = Service->GetStats(Pool);
			if (Stats.Live != 2 || Stats.Active != 1 || Stats.Free != 1 || !Service->TrimIdle(Pool, 1))
			{
				Fail(TEXT("Explicit trim did not start with one free and one active actor"));
				return;
			}
			bTrimRequested = true;
			UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess FREE_TRIM_REQUESTED"));
		}
		return;
	}

	const FActorPoolStats Stats = Service->GetStats(Pool);
	if (!bTrimRequested || IsValid(TrimTarget) || Stats.Live != 1 || Stats.Active != 1 || Stats.Free != 0 || !Service->ValidatePool(Pool))
	{
		Fail(TEXT("Trimmed actor remained live or trim changed the active lease or pool accounting"));
		return;
	}
	bFirstObservedTrimRemoval |= bFirstPeer;
	bLateObservedTrimRemoval |= bLatePeer;
	if (bFirstObservedTrimRemoval && bLateObservedTrimRemoval)
	{
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess FREE_REPLICA_TRIMMED"));
		DisconnectOwner();
	}
}

void AActorPoolNetworkTestGameMode::DisconnectOwner()
{
	bAwaitingOwnerDisconnect = true;
	LateController->ClientDisconnectForPoolFixture();
}

void AActorPoolNetworkTestGameMode::StartFirstLease(AActorPoolProcessController& Controller)
{
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || !(bDormantIdle ? ActorPool::Net::RegisterDormantAdapter(*Service) : ActorPool::Net::RegisterAwakeAdapter(*Service)))
	{
		Fail(TEXT("No authoritative subsystem or adapter registration failed"));
		return;
	}

	FActorPoolDefinition Definition;
	Definition.ActorClass = bTestMotion ? AActorPoolMotionTestActor::StaticClass() : AActorPoolNetTestActor::StaticClass();
	Definition.ProfileName = TEXT("NetworkProcessFixture");
	Definition.Options.MaxCapacity = 2;
	Definition.Options.ShrinkDelaySec = 0.0;
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Definition.Options.NetworkMode = EActorPoolNetworkMode::ReplicatedAuthoritative;
	Definition.Options.AdapterName = bDormantIdle ? ActorPool::Net::GetDormantAdapterName() : ActorPool::Net::GetAwakeAdapterName();
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!Registration.Succeeded() || Service->PrewarmImmediate(Registration.Id, 1) != 1)
	{
		Fail(TEXT("Replicated pool registration or prewarm failed"));
		return;
	}

	const ENetMode Mode = GetWorld()->GetNetMode();
	if ((Mode != NM_ListenServer && Mode != NM_DedicatedServer) || !VerifyLocalPool(*Service) || !StartServerOnlyLease(*Service))
	{
		Fail(TEXT("The authoritative world did not admit both Local and ServerOnly leases"));
		return;
	}
	UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess POOL_MODES %s LocalAccepted ServerOnlyAccepted"),
		Mode == NM_DedicatedServer ? TEXT("Dedicated") : TEXT("Listen"));

	FirstInstigator = GetWorld()->SpawnActor<AActorPoolProcessInstigator>(FVector(OriginalInstigatorX, 0.0, 0.0), FRotator::ZeroRotator);
	if (!FirstInstigator)
	{
		Fail(TEXT("Could not create original replicated instigator"));
		return;
	}
	FirstInstigator->SetOwner(&Controller);

	Pool = Registration.Id;
	FActorPoolAcquireParams Params;
	Params.Owner = &Controller;
	Params.Instigator = FirstInstigator.Get();
	Params.Transform.SetLocation(FVector(FirstX, 0.0, 0.0));
	const FActorPoolAcquireResult Result = Service->Acquire(Pool, Params);
	if (!Result.Succeeded())
	{
		Fail(TEXT("Initial acquire failed"));
		return;
	}
	Lease = Result.Handle;
	Actor = Cast<AActorPoolNetTestActor>(Result.Actor);
	if (!Actor || Actor->GetPoolIncarnation() <= 0)
	{
		Fail(TEXT("Initial acquire did not publish an incarnation"));
		return;
	}
	FirstIncarnation = Actor->GetPoolIncarnation();
}

void AActorPoolNetworkTestGameMode::PublishFixtureMotion(double X)
{
	if (!Actor->SetVersionedPoolTransform(FirstIncarnation, FTransform(FVector(X, 0.0, 0.0))))
	{
		Fail(TEXT("Could not publish the active incarnation's motion"));
	}
}

void AActorPoolNetworkTestGameMode::ObserveMotion(AActorPoolProcessController& ConnectionOwner, int64 Incarnation,
	double PresentedX)
{
	if (bFinished || !bTestMotion || &ConnectionOwner != FirstController.Get())
	{
		return;
	}
	if (Incarnation != FirstIncarnation || !IsValid(Actor) || !Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner) || ObservedMotionCount >= 2 || !FMath::IsNearlyEqual(PresentedX, ObservedMotionCount == 0 ? MotionX : NextMotionX))
	{
		Fail(TEXT("Remote motion did not follow the expected current sequence and incarnation"));
		return;
	}
	++ObservedMotionCount;
	if (ObservedMotionCount == 1)
	{
		PublishFixtureMotion(NextMotionX);
		return;
	}
	UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess MOTION_OBSERVED"));
	StartSecondLease(ConnectionOwner);
}

void AActorPoolNetworkTestGameMode::StartSecondLease(AActorPoolProcessController& Controller)
{
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || Service->Release(Lease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released)
	{
		Fail(TEXT("Initial release failed"));
		return;
	}

	if (bDormantIdle && Actor->NetDormancy != DORM_DormantAll)
	{
		Fail(TEXT("Rapid reuse did not begin from an actor requesting dormancy"));
		return;
	}
	FActorPoolAcquireParams Params;
	Params.Owner = &Controller;
	Params.Instigator = FirstInstigator.Get();
	Params.Transform.SetLocation(FVector(SecondX, 0.0, 0.0));
	const FActorPoolAcquireResult Next = Service->Acquire(Pool, Params);
	if (!Next.Succeeded() || Next.Actor != Actor.Get())
	{
		Fail(TEXT("Second lease failed to reuse the physical actor"));
		return;
	}
	Lease = Next.Handle;
	SecondIncarnation = Actor->GetPoolIncarnation();
	if (SecondIncarnation <= FirstIncarnation || (bTestMotion && (Actor->SetVersionedPoolTransform(FirstIncarnation, FTransform(FVector(MotionX, 0.0, 0.0))) || !FMath::IsNearlyEqual(Actor->GetActorLocation().X, SecondX))))
	{
		Fail(TEXT("Network incarnation failed to advance or accepted a stale motion publication"));
		return;
	}
	if (bTestMotion)
	{
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess STALE_MOTION_REJECTED"));
	}
}

void AActorPoolNetworkTestGameMode::ObservePoolSnapshot(AActorPoolProcessController& ConnectionOwner,
	int64 Incarnation, int64 PreviousIncarnation, double PresentedX, double InstigatorX, bool bLocallyOwned,
	bool bServerOnlyReplicaObserved, bool bSameReplica)
{
	if (bFinished || !IsValid(Actor))
	{
		return;
	}
	if (bServerOnlyReplicaObserved)
	{
		Fail(TEXT("A remote client observed the ServerOnly comparison actor"));
		return;
	}

	if (TransferIncarnation > 0 && Incarnation == TransferIncarnation)
	{
		const bool bPreviousOwner = &ConnectionOwner == FirstController.Get();
		const bool bNewOwner = &ConnectionOwner == LateController.Get();
		if (!bPreviousOwner && !bNewOwner)
		{
			return;
		}
		const int64 PriorIncarnation = ThirdIncarnation > 0 ? ThirdIncarnation : SecondIncarnation;
		if (PreviousIncarnation < SecondIncarnation || PreviousIncarnation > PriorIncarnation || !FMath::IsNearlyEqual(PresentedX, TransferX) || !FMath::IsNearlyEqual(InstigatorX, TransferredInstigatorX) || bLocallyOwned != bNewOwner || (bDormantIdle && !bSameReplica) || Actor->IsCurrentPoolAction(PriorIncarnation, ConnectionOwner) || Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner) != bNewOwner)
		{
			Fail(TEXT("Owner/instigator transfer did not converge or permitted a stale owner action"));
			return;
		}
		bTransferObservedByPreviousOwner |= bPreviousOwner;
		bTransferObservedByNewOwner |= bNewOwner;
		if (bTransferObservedByPreviousOwner && bTransferObservedByNewOwner)
		{
			if (bDormantIdle)
			{
				UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess WAKE_OBSERVED"));
			}
			UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess TRANSFER_OBSERVED"));
			StartTrimProbe();
		}
		return;
	}

	if (&ConnectionOwner == FirstController.Get() && !bFirstObserved)
	{
		if (Incarnation != FirstIncarnation || PreviousIncarnation != 0 || !FMath::IsNearlyEqual(PresentedX, FirstX) || !Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
		{
			Fail(TEXT("Initial remote presentation or owner validation mismatch"));
			return;
		}
		bFirstObserved = true;
		if (bTestMotion)
		{
			PublishFixtureMotion(MotionX);
		}
		else
		{
			StartSecondLease(ConnectionOwner);
		}
		return;
	}

	if (&ConnectionOwner == FirstController.Get() && !bSecondObserved)
	{
		if (Incarnation != SecondIncarnation || PreviousIncarnation != FirstIncarnation || !FMath::IsNearlyEqual(PresentedX, SecondX) || Actor->IsCurrentPoolAction(PreviousIncarnation, ConnectionOwner) || !Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
		{
			Fail(TEXT("Remote reuse convergence or stale request validation mismatch"));
			return;
		}
		if (bDormantIdle && (!bSameReplica || Actor->NetDormancy != DORM_Awake))
		{
			Fail(TEXT("Rapid reuse did not wake the actor and update the existing client replica"));
			return;
		}
		bSecondObserved = true;
		if (bDormantIdle)
		{
			UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess IMMEDIATE_WAKE_OBSERVED"));
		}
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess REUSE_OBSERVED"));
		return;
	}

	if (&ConnectionOwner == LateController.Get() && !bLateObserved)
	{
		if (Incarnation != SecondIncarnation || PreviousIncarnation != 0 || !FMath::IsNearlyEqual(PresentedX, SecondX) || Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
		{
			Fail(TEXT("Late join convergence or non-owner action validation mismatch"));
			return;
		}
		bLateObserved = true;
		if (bTestRelevancy)
		{
			Actor->SetExcludedViewer(FirstController.Get());
		}
		else
		{
			BeginInactiveJoin();
		}
		return;
	}

	if (&ConnectionOwner == FirstController.Get() && ThirdIncarnation > 0)
	{
		if (Incarnation != ThirdIncarnation || PreviousIncarnation != SecondIncarnation || !FMath::IsNearlyEqual(PresentedX, ThirdX) || Actor->IsCurrentPoolAction(PreviousIncarnation, ConnectionOwner) || !Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
		{
			Fail(TEXT("Relevancy re-entry did not reconstruct the newest incarnation"));
			return;
		}
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess RELEVANCY_OBSERVED"));
		BeginInactiveJoin();
	}
}

void AActorPoolNetworkTestGameMode::BeginInactiveJoin()
{
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || Service->Release(Lease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released || !IsValid(Actor) || Actor->GetOwner() || Actor->GetInstigator() || Service->Resolve(Lease))
	{
		Fail(TEXT("Release did not clear the first owner and instigator"));
		return;
	}

	if (bDormantIdle)
	{
		if (Actor->NetDormancy != DORM_DormantAll)
		{
			Fail(TEXT("Reset did not request dormant idle state"));
			return;
		}
		bWaitingForDormancy = true;
		return;
	}
	bAwaitingInactiveJoin = true;
	UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess INACTIVE_READY"));
}

void AActorPoolNetworkTestGameMode::ObserveDormancy(AActorPoolProcessController& ConnectionOwner,
	int64 Incarnation, bool bServerOnlyReplicaObserved)
{
	if (bFinished || !bWaitingForDormancy)
	{
		return;
	}
	const bool bFirstPeer = &ConnectionOwner == FirstController.Get();
	const bool bLatePeer = &ConnectionOwner == LateController.Get();
	if (!bFirstPeer && !bLatePeer)
	{
		return;
	}
	const UNetDriver* Driver = GetWorld()->GetNetDriver();
	const TSharedPtr<FNetworkObjectInfo> Info = Driver ? Driver->GetNetworkObjectList().Find(Actor.Get()) : nullptr;
	UNetConnection* Connection = ConnectionOwner.GetNetConnection();
	if (bServerOnlyReplicaObserved || !IsValid(Actor) || Incarnation != Actor->GetPoolIncarnation() || !Info || !Connection || !Info->DormantConnections.Contains(Connection))
	{
		Fail(TEXT("Peer or server channel did not converge to inactive dormancy"));
		return;
	}
	bFirstObservedDormant |= bFirstPeer;
	bLateObservedDormant |= bLatePeer;
	if (bFirstObservedDormant && bLateObservedDormant)
	{
		bWaitingForDormancy = false;
		bAwaitingInactiveJoin = true;
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess DORMANT_OBSERVED"));
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess INACTIVE_READY"));
	}
}

void AActorPoolNetworkTestGameMode::ObserveInactiveJoin(AActorPoolProcessController& ConnectionOwner,
	int64 Incarnation, bool bServerOnlyReplicaObserved)
{
	if (bFinished || !bAwaitingInactiveJoin || &ConnectionOwner != InactiveController.Get())
	{
		return;
	}
	if (bServerOnlyReplicaObserved || !IsValid(Actor) || Incarnation != Actor->GetPoolIncarnation())
	{
		Fail(TEXT("Inactive join observed the wrong lifetime or an unintended ServerOnly replica"));
		return;
	}
	bAwaitingInactiveJoin = false;
	UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess INACTIVE_JOIN_OBSERVED"));

	LateInstigator = GetWorld()->SpawnActor<AActorPoolProcessInstigator>(FVector(TransferredInstigatorX, 0.0, 0.0), FRotator::ZeroRotator);
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || !LateInstigator || !LateController)
	{
		Fail(TEXT("Could not prepare the new owner and instigator"));
		return;
	}
	LateInstigator->SetOwner(LateController.Get());
	FActorPoolAcquireParams Params;
	Params.Owner = LateController.Get();
	Params.Instigator = LateInstigator.Get();
	Params.Transform.SetLocation(FVector(TransferX, 0.0, 0.0));
	const FActorPoolAcquireResult Result = Service->Acquire(Pool, Params);
	if (!Result.Succeeded() || Result.Actor != Actor.Get() || Actor->GetOwner() != LateController.Get() || Actor->GetInstigator() != LateInstigator.Get() || Actor->GetPoolIncarnation() <= Incarnation)
	{
		Fail(TEXT("Reuse did not apply the new authoritative owner and instigator"));
		return;
	}
	Lease = Result.Handle;
	if (bDormantIdle && Actor->NetDormancy != DORM_Awake)
	{
		Fail(TEXT("Reuse after dormant observer acknowledgment did not wake"));
		return;
	}
	TransferIncarnation = Actor->GetPoolIncarnation();
}

void AActorPoolNetworkTestGameMode::ObservePoolReplicaGone(AActorPoolProcessController& ConnectionOwner,
	int64 LastIncarnation, bool bServerOnlyReplicaObserved)
{
	if (bFinished)
	{
		return;
	}
	if (bServerOnlyReplicaObserved)
	{
		Fail(TEXT("A remote client observed the ServerOnly comparison actor"));
		return;
	}
	if (bAwaitingDrainRemoval && &ConnectionOwner == FirstController.Get())
	{
		UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
		const AActor* ServerOnlyActor = Service ? Service->Resolve(ServerOnlyLease) : nullptr;
		if (LastIncarnation != TransferIncarnation || !ServerOnlyActor || ServerOnlyActor->GetIsReplicated())
		{
			Fail(TEXT("Drain or ServerOnly comparison lease did not survive the cleanup checkpoint"));
			return;
		}
		bFinished = true;
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess SERVER_ONLY_ABSENT"));
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess DRAIN_OBSERVED"));
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess PASS"));
		return;
	}
	if (!bTestRelevancy || !bLateObserved || &ConnectionOwner != FirstController.Get() || !IsValid(Actor))
	{
		return;
	}
	if (LastIncarnation != SecondIncarnation || ThirdIncarnation != 0)
	{
		Fail(TEXT("Invalid remote disappearance checkpoint"));
		return;
	}
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || Service->Release(Lease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released)
	{
		Fail(TEXT("Release during relevancy gap failed"));
		return;
	}
	FActorPoolAcquireParams Params;
	Params.Owner = &ConnectionOwner;
	Params.Instigator = FirstInstigator.Get();
	Params.Transform.SetLocation(FVector(ThirdX, 0.0, 0.0));
	const FActorPoolAcquireResult Next = Service->Acquire(Pool, Params);
	if (!Next.Succeeded() || Next.Actor != Actor.Get())
	{
		Fail(TEXT("Third lease did not reuse the physical server actor"));
		return;
	}
	Lease = Next.Handle;
	ThirdIncarnation = Actor->GetPoolIncarnation();
	if (ThirdIncarnation <= SecondIncarnation)
	{
		Fail(TEXT("Invalid incarnation during relevancy gap"));
		return;
	}
	Actor->SetExcludedViewer(nullptr);
}

void AActorPoolNetworkTestGameMode::Fail(const TCHAR* Reason)
{
	bFinished = true;
	UE_LOG(LogActorPoolNetProcess, Error, TEXT("ActorPoolNetProcess FAIL: %s"), Reason);
}
