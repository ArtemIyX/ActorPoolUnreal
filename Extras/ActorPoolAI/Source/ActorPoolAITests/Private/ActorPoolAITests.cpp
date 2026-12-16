#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, ActorPoolAITests)

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAIAdapter.h"
	#include "ActorPoolAITestActors.h"
	#include "ActorPoolSubsystem.h"
	#include "Engine/Engine.h"
	#include "Engine/TargetPoint.h"
	#include "Engine/World.h"
	#include "GameFramework/WorldSettings.h"
	#include "Misc/AutomationTest.h"

namespace
{
	struct FWorldFixture
	{
		UWorld* World = nullptr;
		UActorPoolSubsystem* Service = nullptr;

		FWorldFixture()
		{
			World = UWorld::CreateWorld(EWorldType::Game, false);
			if (World)
			{
				GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
				World->InitializeActorsForPlay(FURL());
				World->BeginPlay();
				World->GetWorldSettings()->NotifyBeginPlay();
				Service = World->GetSubsystem<UActorPoolSubsystem>();
			}
		}

		~FWorldFixture()
		{
			if (World)
			{
				World->BeginTearingDown();
				World->EndPlay(EEndPlayReason::Quit);
				World->DestroyWorld(false);
				GEngine->DestroyWorldContext(World);
			}
		}

		FActorPoolRegistrationResult Register(TSubclassOf<AActor> Class) const
		{
			FActorPoolDefinition Definition;
			Definition.ActorClass = Class;
			Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
			Definition.Options.AdapterName = ActorPoolAI::GetAdapterName();
			Definition.Options.NetworkMode = EActorPoolNetworkMode::ServerOnly;
			Definition.Options.MaxCapacity = 1;
			return Service->RegisterPool(Definition);
		}
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolAIPossessionTest, "ActorPool.AI.PossessionAndReset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolAIPossessionTest::RunTest(const FString& Parameters)
{
	FWorldFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("World actor pool service"), Service)
		|| !TestTrue(TEXT("Register authority AI adapter"), ActorPoolAI::RegisterAdapter(*Service)))
	{
		return false;
	}
	TestFalse(TEXT("Duplicate adapter registration rejected"), ActorPoolAI::RegisterAdapter(*Service));

	const FActorPoolRegistrationResult Registration = Fixture.Register(AActorPoolAITestPawn::StaticClass());
	if (!TestTrue(TEXT("Register managed AI pawn profile"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm a pawn without assigning a controller"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const FActorPoolAcquireResult First = Service->AcquireInitialized(Registration.Id, {}, [this](AActor& Actor) {
		const AActorPoolAITestPawn* Pawn = CastChecked<AActorPoolAITestPawn>(&Actor);
		TestTrue(TEXT("Lease initializer precedes possession"), Pawn->GetController() == nullptr);
		return true;
	});
	if (!TestTrue(FString::Printf(TEXT("Acquire managed AI pawn (%s)"), *UEnum::GetValueAsString(First.Error)), First.Succeeded()))
	{
		return false;
	}
	AActorPoolAITestPawn* Pawn = CastChecked<AActorPoolAITestPawn>(First.Actor);
	AActorPoolAITestController* Controller = Cast<AActorPoolAITestController>(Pawn->GetController());
	if (!TestNotNull(TEXT("Lease owns the selected controller"), Controller))
	{
		return false;
	}
	TestTrue(TEXT("Controller possessed while actor remained gated"), Controller->bPawnWasGated);
	TestTrue(TEXT("Controller tick is enabled during the lease"), Controller->IsActorTickEnabled());
	Controller->SetFocus(Pawn, EAIFocusPriority::Gameplay);
	Controller->SetGenericTeamId(FGenericTeamId(7));
	Pawn->AddMovementInput(FVector::ForwardVector, 1.0f, true);

	TestTrue(TEXT("Release recycles the AI pair"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed) == EActorPoolReleaseResult::Released);
	TestTrue(TEXT("StopMovement preceded unpossession"), Controller->bStoppedBeforeUnpossess);
	TestTrue(TEXT("Controller reset runs without possession or tick"), Controller->bResetUnpossessed);
	TestNull(TEXT("Released pawn is unpossessed"), Pawn->GetController());
	TestNull(TEXT("Released controller focus was cleared"), Controller->GetFocusActor());
	TestTrue(TEXT("Released controller team restored"), Controller->GetGenericTeamId() == FGenericTeamId::NoTeam);
	TestTrue(TEXT("Released pawn movement input was cleared"), Pawn->GetPendingMovementInputVector().IsZero() && Pawn->GetLastMovementInputVector().IsZero());

	const FActorPoolAcquireResult Next = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Reacquire same physical pawn"), Next.Succeeded() && Next.Actor == Pawn))
	{
		return false;
	}
	TestTrue(TEXT("Reacquire same physical controller"), Pawn->GetController() == Controller && Controller->PossessCount == 2);
	TestNull(TEXT("Old lease cannot resolve the reused pawn"), Service->Resolve(First.Handle));

	Controller->bRejectReset = true;
	const TWeakObjectPtr<AActorPoolAITestController> ControllerGuard(Controller);
	TestTrue(TEXT("Controller reset refusal does not publish Free"),
		Service->Release(Next.Handle, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released);
	TestFalse(TEXT("Failed reset retires the controller with the pawn"), ControllerGuard.IsValid());
	TestNull(TEXT("Failed reset invalidates active lease"), Service->Resolve(Next.Handle));
	TestEqual(TEXT("Failed pair releases pawn quota"), Service->GetStats(Registration.Id).Live, 0);
	TestTrue(TEXT("Retiring the pair preserves storage invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolAIEligibilityTest, "ActorPool.AI.UnsupportedArchetypes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolAIEligibilityTest::RunTest(const FString& Parameters)
{
	FWorldFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("World actor pool service"), Service)
		|| !TestTrue(TEXT("Register authority AI adapter"), ActorPoolAI::RegisterAdapter(*Service)))
	{
		return false;
	}

	const TSubclassOf<AActor> Unsupported[]{
		ATargetPoint::StaticClass(), AActorPoolAIPerceptionPawn::StaticClass(), AActorPoolAIAutoPossessPawn::StaticClass()
	};
	for (const TSubclassOf<AActor> Class : Unsupported)
	{
		const FActorPoolRegistrationResult Registration = Fixture.Register(Class);
		if (!TestTrue(TEXT("Explicit adapter is available"), Registration.Succeeded()))
		{
			return false;
		}
		TestEqual(TEXT("Reject unrelated, perception-enabled, or auto-possessing actors before issuing a lease"),
			Service->PrewarmImmediate(Registration.Id, 1), 0);
		TestEqual(TEXT("Rejected actors release admission"), Service->GetStats(Registration.Id).Live, 0);
		TestTrue(TEXT("Rejected actors preserve registry invariants"), Service->ValidatePool(Registration.Id));
	}
	return true;
}

#endif
