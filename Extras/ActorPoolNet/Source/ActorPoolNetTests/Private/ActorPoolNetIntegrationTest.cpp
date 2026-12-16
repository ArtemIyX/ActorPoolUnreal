#include "ActorPoolNetTestActor.h"

#include "ActorPoolNetworkAdapter.h"
#include "ActorPoolSubsystem.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

AActorPoolNetTestActor::AActorPoolNetTestActor()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	bAlwaysRelevant = true;
}

void AActorPoolNetTestActor::SetExcludedViewer(const AActor* Viewer)
{
	ExcludedViewer = Viewer;
	ForceNetUpdate();
}

bool AActorPoolNetTestActor::IsNetRelevantFor(const AActor* RealViewer, const AActor* ViewTarget,
	const FVector& SrcLocation) const
{
	return (!RealViewer || RealViewer != ExcludedViewer.Get()) && Super::IsNetRelevantFor(RealViewer, ViewTarget, SrcLocation);
}

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolAwakeIntegrationTest, "ActorPool.Net.Lifetime.AwakeAdapter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolAwakeIntegrationTest::RunTest(const FString&)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World))
	{
		return false;
	}
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT
	{
		World->BeginTearingDown();
		World->EndPlay(EEndPlayReason::Quit);
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	World->GetWorldSettings()->NotifyBeginPlay();

	UActorPoolSubsystem* Service = World->GetSubsystem<UActorPoolSubsystem>();
	if (!TestNotNull(TEXT("Pool subsystem"), Service))
	{
		return false;
	}

	FActorPoolDefinition Definition;
	Definition.ActorClass = AActorPoolNetTestActor::StaticClass();
	Definition.ProfileName = TEXT("AwakeIntegration");
	Definition.Options.MaxCapacity = 1;
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Definition.Options.NetworkMode = EActorPoolNetworkMode::ReplicatedAuthoritative;
	Definition.Options.AdapterName = ActorPool::Net::GetAwakeAdapterName();
	TestFalse(TEXT("Replicated pooling requires explicit provider registration"), Service->RegisterPool(Definition).Succeeded());
	if (!TestTrue(TEXT("Register awake adapter"), ActorPool::Net::RegisterAwakeAdapter(*Service)))
	{
		return false;
	}

	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register managed replicated actor pool"), Registration.Succeeded()) ||
		!TestEqual(TEXT("Prewarm leaves network actor inactive"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	APlayerController* Owner = World->SpawnActor<APlayerController>();
	APlayerController* NextOwner = World->SpawnActor<APlayerController>();
	if (!TestNotNull(TEXT("First controller"), Owner) || !TestNotNull(TEXT("Second controller"), NextOwner))
	{
		return false;
	}
	Owner->Player = NewObject<ULocalPlayer>(GEngine);
	NextOwner->Player = NewObject<ULocalPlayer>(GEngine);

	FActorPoolAcquireParams Params;
	Params.Owner = Owner;
	const FActorPoolAcquireResult First = Service->AcquireInitialized<APooledReplicatedActor>(
		Registration.Id, Params, [](APooledReplicatedActor& Actor) { return Actor.SetPreparedPoolPayload(9); });
	if (!TestTrue(TEXT("First acquire"), First.Succeeded()))
	{
		return false;
	}
	auto* Actor = CastChecked<APooledReplicatedActor>(First.Actor);
	const int64 PriorIncarnation = Actor->GetPoolIncarnation();
	TestTrue(TEXT("Commit publishes the first nonzero incarnation"), PriorIncarnation > 0);
	TestFalse(TEXT("Activated actor uses its visible authority baseline"), Actor->IsHidden());
	TestFalse(TEXT("Active incarnation payload is immutable"), Actor->SetPreparedPoolPayload(3));
	TestTrue(TEXT("Current owner's action is eligible"), Actor->IsCurrentPoolAction(PriorIncarnation, *Owner));
	TestFalse(TEXT("Unrelated caller cannot use the incarnation"), Actor->IsCurrentPoolAction(PriorIncarnation, *NextOwner));
	TestEqual(TEXT("Release"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestFalse(TEXT("Released incarnation rejects actions"), Actor->IsCurrentPoolAction(PriorIncarnation, *Owner));

	Params.Owner = NextOwner;
	const FActorPoolAcquireResult Second = Service->Acquire(Registration.Id, Params);
	if (!TestTrue(TEXT("Second acquire"), Second.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("Second lease reuses the physical actor"), Second.Actor == Actor);
	const int64 CurrentIncarnation = Actor->GetPoolIncarnation();
	TestTrue(TEXT("Network incarnation advances"), CurrentIncarnation > PriorIncarnation);
	TestFalse(TEXT("Stale action rejected even for current owner"), Actor->IsCurrentPoolAction(PriorIncarnation, *NextOwner));
	TestFalse(TEXT("Old owner rejected even with current incarnation"), Actor->IsCurrentPoolAction(CurrentIncarnation, *Owner));
	TestTrue(TEXT("Current incarnation and owner are eligible"), Actor->IsCurrentPoolAction(CurrentIncarnation, *NextOwner));
	TestTrue(TEXT("Pool invariant after two incarnations"), Service->ValidatePool(Registration.Id));

	return true;
}

#endif
