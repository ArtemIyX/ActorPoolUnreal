#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, ActorPoolAITests)

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAIAdapter.h"
	#include "ActorPoolAITestActors.h"
	#include "ActorPoolSubsystem.h"
	#include "Components/BoxComponent.h"
	#include "Engine/Engine.h"
	#include "Engine/TargetPoint.h"
	#include "Engine/World.h"
	#include "GameFramework/WorldSettings.h"
	#include "Misc/AutomationTest.h"
	#include "Navigation/PathFollowingComponent.h"
	#include "NavigationSystem.h"
	#include "NavMesh/NavMeshBoundsVolume.h"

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

DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FActorPoolAIMovementFrames, TFunction<bool()>, TickFixture);
bool FActorPoolAIMovementFrames::Update()
{
	return TickFixture();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolAIPathFollowingTest, "ActorPool.AI.PathFollowingReuse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolAIPathFollowingTest::RunTest(const FString& Parameters)
{
	const TSharedRef<FWorldFixture> Fixture = MakeShared<FWorldFixture>();
	UWorld* World = Fixture->World;
	UActorPoolSubsystem* Service = Fixture->Service;
	if (!TestNotNull(TEXT("World actor pool service"), Service)
		|| !TestTrue(TEXT("Register authority AI adapter"), ActorPoolAI::RegisterAdapter(*Service)))
	{
		return false;
	}

	UActorPoolAITestNavigationSystem* Navigation = NewObject<UActorPoolAITestNavigationSystem>(World);
	Navigation->SelectFixtureAgent();
	World->SetNavigationSystem(Navigation);
	AActor* Floor = World->SpawnActor<AActor>();
	ANavMeshBoundsVolume* Volume = World->SpawnActor<ANavMeshBoundsVolume>();
	if (!TestNotNull(TEXT("Floor actor"), Floor) || !TestNotNull(TEXT("Navigation bounds volume"), Volume))
	{
		return false;
	}

	UBoxComponent* FloorGeometry = NewObject<UBoxComponent>(Floor);
	Floor->SetRootComponent(FloorGeometry);
	FloorGeometry->SetBoxExtent(FVector(1000.0, 1000.0, 50.0));
	FloorGeometry->SetCollisionProfileName(TEXT("BlockAll"));
	FloorGeometry->RegisterComponent();
	Floor->SetActorLocation(FVector(0.0, 0.0, -50.0));

	UBoxComponent* Bounds = NewObject<UBoxComponent>(Volume);
	Bounds->SetupAttachment(Volume->GetRootComponent());
	Bounds->SetBoxExtent(FVector(900.0, 900.0, 200.0));
	Bounds->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Bounds->SetCanEverAffectNavigation(false);
	Bounds->RegisterComponent();
	Navigation->OnNavigationBoundsUpdated(Volume);
	AActorPoolAITestNavMesh* Mesh = World->SpawnActor<AActorPoolAITestNavMesh>();
	if (!TestNotNull(TEXT("Spawn a runtime Recast navmesh for the fixture agent"), Mesh))
	{
		return false;
	}
	Mesh->ConfigureFixture(Navigation->GetDefaultSupportedAgentConfig());
	FNavigationSystem::AddNavigationSystemToWorld(*World, FNavigationSystemRunMode::GameMode);
	Navigation->Build();
	if (!TestTrue(TEXT("Registered the runtime Recast navmesh"), Mesh->IsRegistered()))
	{
		return false;
	}

	const FVector Start(0.0, 0.0, 45.0);
	FNavLocation ProjectedStart;
	if (!TestTrue(TEXT("Runtime navmesh covers the fixture floor"), Navigation->ProjectPointToNavigation(Start, ProjectedStart)))
	{
		return false;
	}

	const FActorPoolRegistrationResult Registration = Fixture->Register(AActorPoolAIPathPawn::StaticClass());
	if (!TestTrue(TEXT("Register path-following pawn pool"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm a pawn without assigning a controller"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	FActorPoolAcquireParams Params;
	Params.Transform.SetLocation(Start);
	const auto First = Service->Acquire<AActorPoolAIPathPawn>(Registration.Id, Params);
	if (!TestTrue(FString::Printf(TEXT("Acquire path-following pawn (%s)"), *UEnum::GetValueAsString(First.Error)), First.Succeeded()))
	{
		return false;
	}
	AActorPoolAIPathPawn* Pawn = First.Actor;
	AActorPoolAITestController* Controller = Cast<AActorPoolAITestController>(Pawn->GetController());
	if (!TestNotNull(TEXT("Supported controller possesses the path-following pawn"), Controller))
	{
		return false;
	}

	UPathFollowingComponent* Following = Controller->GetPathFollowingComponent();
	if (!TestNotNull(TEXT("Controller has a path-following component"), Following))
	{
		return false;
	}
	const auto BeginMove = [Controller, Mesh, this](const FVector& Destination) {
		FAIMoveRequest Request(Destination);
		Request.SetUsePathfinding(true);
		Request.SetAllowPartialPath(false);
		FNavPathSharedPtr Path;
		const FPathFollowingRequestResult Result = Controller->MoveTo(Request, &Path);
		TestTrue(TEXT("Navigation accepted a real Recast path"), Result.Code == EPathFollowingRequestResult::RequestSuccessful && Path.IsValid() && Path->GetNavigationDataUsed() == Mesh);
		return Result.MoveId;
	};
	const FAIRequestID FirstMove = BeginMove(FVector(650.0, 0.0, 0.0));
	if (!FirstMove.IsValid())
	{
		return false;
	}

	enum class EPhase : uint8
	{
		FirstMove,
		Idle,
		SecondMove
	};
	ADD_LATENT_AUTOMATION_COMMAND(FActorPoolAIMovementFrames(
		[this, Fixture, Service, Pool = Registration.Id, FirstHandle = First.Handle, Params, Start, Pawn, Controller, Following,
			BeginMove, FirstMove, Phase = EPhase::FirstMove, Frame = 0, IdleLocation = FVector::ZeroVector, NextHandle = FActorPoolHandle()]() mutable {
			Fixture->World->Tick(LEVELTICK_All, 1.0f / 30.0f);
			if (++Frame < 12)
			{
				return false;
			}
			Frame = 0;

			if (Phase == EPhase::FirstMove)
			{
				TestTrue(TEXT("First lease advances on its path"), Pawn->GetActorLocation().X > Start.X + 10.0);
				TestEqual(TEXT("First path remains in progress"), Following->GetStatus(), EPathFollowingStatus::Moving);

				bool bAbortedWhilePossessed = false;
				int32 FirstCompletionCount = 0;
				const FDelegateHandle CompletionBinding = Following->OnRequestFinished.AddLambda([&](FAIRequestID Finished, const FPathFollowingResult& Result) {
					if (Finished == FirstMove)
					{
						++FirstCompletionCount;
						bAbortedWhilePossessed = Result.Code == EPathFollowingResult::Aborted
							&& Controller->GetPawn() == Pawn && Pawn->GetController() == Controller;
					}
				});
				const EActorPoolReleaseResult Released = Service->Release(FirstHandle, EActorPoolReleaseReason::Completed);
				Following->OnRequestFinished.Remove(CompletionBinding);
				if (!TestEqual(TEXT("Releasing a moving pawn recycles it"), Released, EActorPoolReleaseResult::Released))
				{
					return true;
				}
				TestEqual(TEXT("The old request completed once"), FirstCompletionCount, 1);
				TestTrue(TEXT("The old path aborted while the pawn was still possessed"), bAbortedWhilePossessed);
				TestNull(TEXT("Released pawn is unpossessed"), Pawn->GetController());
				TestEqual(TEXT("Path following is idle during the free interval"), Following->GetStatus(), EPathFollowingStatus::Idle);
				IdleLocation = Pawn->GetActorLocation();
				Phase = EPhase::Idle;
				return false;
			}

			if (Phase == EPhase::Idle)
			{
				TestEqual(TEXT("Released pawn stops moving"), Pawn->GetActorLocation(), IdleLocation);
				const auto Next = Service->Acquire<AActorPoolAIPathPawn>(Pool, Params);
				if (!TestTrue(TEXT("Reacquire the same pawn and retained controller"), Next.Succeeded() && Next.Actor == Pawn && Pawn->GetController() == Controller))
				{
					return true;
				}
				TestNull(TEXT("The old lease cannot resolve the reused pawn"), Service->Resolve(FirstHandle));
				TestEqual(TEXT("No old path follows the pawn into the new lease"), Following->GetStatus(), EPathFollowingStatus::Idle);
				const FAIRequestID NewMove = BeginMove(FVector(0.0, 650.0, 0.0));
				TestTrue(TEXT("A distinct path request belongs to the new lease"), NewMove.IsValid() && NewMove != FirstMove);
				NextHandle = Next.Handle;
				Phase = EPhase::SecondMove;
				return false;
			}

			TestTrue(TEXT("New lease advances toward the new destination"), Pawn->GetActorLocation().Y > Start.Y + 10.0);
			TestTrue(TEXT("New lease does not resume its prior path"), FMath::IsNearlyEqual(Pawn->GetActorLocation().X, Start.X, 1.0));
			TestEqual(TEXT("New path remains in progress"), Following->GetStatus(), EPathFollowingStatus::Moving);
			TestEqual(TEXT("Second lease releases cleanly"), Service->Release(NextHandle, EActorPoolReleaseReason::Completed),
				EActorPoolReleaseResult::Released);
			TestTrue(TEXT("Pool remains internally valid"), Service->ValidatePool(Pool));
			return true;
		}));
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
