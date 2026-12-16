#include "ActorPoolNetworkProcessFixture.h"

#include "ActorPoolNetTestActor.h"
#include "ActorPoolNetworkAdapter.h"
#include "ActorPoolSubsystem.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolNetProcess, Log, All);

namespace
{
	constexpr double FirstX = 1100.0;
	constexpr double SecondX = 1200.0;
	constexpr double ThirdX = 1300.0;
}

void AActorPoolProcessController::PlayerTick(float DeltaSeconds)
{
	Super::PlayerTick(DeltaSeconds);
	if (HasAuthority() || !IsLocalController())
	{
		return;
	}

	bool bFoundReplica = false;
	for (TActorIterator<AActorPoolNetTestActor> It(GetWorld()); It; ++It)
	{
		bFoundReplica = true;
		const AActorPoolNetTestActor& ReplicatedActor = **It;
		const int64 Incarnation = ReplicatedActor.GetPoolIncarnation();
		if (Incarnation > LastObservedIncarnation && ReplicatedActor.IsCurrentPoolPresentation(Incarnation))
		{
			const int64 PreviousIncarnation = LastObservedIncarnation;
			LastObservedIncarnation = Incarnation;
			ServerObservePoolSnapshot(Incarnation, PreviousIncarnation, ReplicatedActor.GetActorLocation().X);
		}
	}
	if (!bFoundReplica && LastObservedIncarnation > 0 && !bReportedRemoval)
	{
		bReportedRemoval = true;
		ServerObservePoolReplicaGone(LastObservedIncarnation);
	}
}

void AActorPoolProcessController::ServerObservePoolSnapshot_Implementation(int64 Incarnation,
	int64 PreviousIncarnation, double PresentedX)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObservePoolSnapshot(*this, Incarnation, PreviousIncarnation, PresentedX);
	}
}

void AActorPoolProcessController::ServerObservePoolReplicaGone_Implementation(int64 LastIncarnation)
{
	if (auto* Fixture = GetWorld()->GetAuthGameMode<AActorPoolNetworkTestGameMode>())
	{
		Fixture->ObservePoolReplicaGone(*this, LastIncarnation);
	}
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
	else
	{
		Fail(TEXT("Unexpected remote connection ordering"));
	}
}

void AActorPoolNetworkTestGameMode::StartFirstLease(AActorPoolProcessController& Controller)
{
	UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
	if (!Service || !ActorPool::Net::RegisterAwakeAdapter(*Service))
	{
		Fail(TEXT("No authoritative subsystem or adapter registration failed"));
		return;
	}

	FActorPoolDefinition Definition;
	Definition.ActorClass = AActorPoolNetTestActor::StaticClass();
	Definition.ProfileName = TEXT("NetworkProcessFixture");
	Definition.Options.MaxCapacity = 1;
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Definition.Options.NetworkMode = EActorPoolNetworkMode::ReplicatedAuthoritative;
	Definition.Options.AdapterName = ActorPool::Net::GetAwakeAdapterName();
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!Registration.Succeeded() || Service->PrewarmImmediate(Registration.Id, 1) != 1)
	{
		Fail(TEXT("Replicated pool registration or prewarm failed"));
		return;
	}

	Pool = Registration.Id;
	FActorPoolAcquireParams Params;
	Params.Owner = &Controller;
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

void AActorPoolNetworkTestGameMode::ObservePoolSnapshot(AActorPoolProcessController& ConnectionOwner,
	int64 Incarnation, int64 PreviousIncarnation, double PresentedX)
{
	if (bFinished || !Actor)
	{
		return;
	}

	if (&ConnectionOwner == FirstController.Get() && !bFirstObserved)
	{
		if (Incarnation != FirstIncarnation || PreviousIncarnation != 0 ||
			!FMath::IsNearlyEqual(PresentedX, FirstX) || !Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
		{
			Fail(TEXT("Initial remote presentation or owner validation mismatch"));
			return;
		}
		UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>();
		if (!Service || Service->Release(Lease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released)
		{
			Fail(TEXT("Initial release failed"));
			return;
		}

		bFirstObserved = true;
		FActorPoolAcquireParams Params;
		Params.Owner = &ConnectionOwner;
		Params.Transform.SetLocation(FVector(SecondX, 0.0, 0.0));
		const FActorPoolAcquireResult Next = Service->Acquire(Pool, Params);
		if (!Next.Succeeded() || Next.Actor != Actor.Get())
		{
			Fail(TEXT("Second lease failed to reuse the physical actor"));
			return;
		}
		Lease = Next.Handle;
		SecondIncarnation = Actor->GetPoolIncarnation();
		if (SecondIncarnation <= FirstIncarnation)
		{
			Fail(TEXT("Network incarnation failed to advance"));
		}
		return;
	}

	if (&ConnectionOwner == FirstController.Get() && !bSecondObserved)
	{
		if (Incarnation != SecondIncarnation || PreviousIncarnation != FirstIncarnation ||
			!FMath::IsNearlyEqual(PresentedX, SecondX) || Actor->IsCurrentPoolAction(PreviousIncarnation, ConnectionOwner) ||
			!Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
		{
			Fail(TEXT("Remote reuse convergence or stale request validation mismatch"));
			return;
		}
		bSecondObserved = true;
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess REUSE_OBSERVED"));
		return;
	}

	if (&ConnectionOwner == LateController.Get() && !bLateObserved)
	{
		if (Incarnation != SecondIncarnation || PreviousIncarnation != 0 ||
			!FMath::IsNearlyEqual(PresentedX, SecondX) || Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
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
			bFinished = true;
			UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess PASS"));
		}
		return;
	}

	if (&ConnectionOwner == FirstController.Get() && ThirdIncarnation > 0)
	{
		if (Incarnation != ThirdIncarnation || PreviousIncarnation != SecondIncarnation ||
			!FMath::IsNearlyEqual(PresentedX, ThirdX) || Actor->IsCurrentPoolAction(PreviousIncarnation, ConnectionOwner) ||
			!Actor->IsCurrentPoolAction(Incarnation, ConnectionOwner))
		{
			Fail(TEXT("Relevancy re-entry did not reconstruct the newest incarnation"));
			return;
		}
		bFinished = true;
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess RELEVANCY_OBSERVED"));
		UE_LOG(LogActorPoolNetProcess, Display, TEXT("ActorPoolNetProcess PASS"));
	}
}

void AActorPoolNetworkTestGameMode::ObservePoolReplicaGone(AActorPoolProcessController& ConnectionOwner,
	int64 LastIncarnation)
{
	if (bFinished || !bTestRelevancy || !bLateObserved || &ConnectionOwner != FirstController.Get() || !Actor)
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
