#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAdapter.h"
	#include "ActorPoolLeaseWork.h"
	#include "ActorPoolSubsystem.h"
	#include "Components/ShapeComponent.h"
	#include "Engine/Engine.h"
	#include "Engine/TriggerBox.h"
	#include "Engine/World.h"
	#include "GameFramework/WorldSettings.h"
	#include "TimerManager.h"

namespace
{
	struct FActorPoolLifecycleFixture
	{
		FActorPoolLifecycleFixture()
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

		~FActorPoolLifecycleFixture()
		{
			if (World)
			{
				World->BeginTearingDown();
				World->EndPlay(EEndPlayReason::Quit);
				World->DestroyWorld(false);
				GEngine->DestroyWorldContext(World);
			}
		}

		FActorPoolRegistrationResult RegisterTrigger(FName AdapterName = NAME_None) const
		{
			FActorPoolDefinition Definition;
			Definition.ActorClass = ATriggerBox::StaticClass();
			Definition.ProfileName = TEXT("LifecycleAutomation");
			Definition.Options.MaxCapacity = 1;
			Definition.Options.AdapterName = AdapterName;
			if (!AdapterName.IsNone())
			{
				Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
			}
			return Service->RegisterPool(Definition);
		}

		UWorld* World = nullptr;
		UActorPoolSubsystem* Service = nullptr;
	};

	class FActorPoolFenceAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override { return Actor.IsA<ATriggerBox>(); }
		EActorPoolStepResult Reset(AActor&, const FActorPoolBlueprintContext& Context) const override
		{
			return Context.Handle.ToNative().IsSet() ? EActorPoolStepResult::DeferredFence : EActorPoolStepResult::Ok;
		}

		bool IsFenceComplete(const AActor&) const override { return bComplete; }
		bool bComplete = false;
	};

	class FActorPoolDestroyDuringPrepareAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override { return Actor.IsA<ATriggerBox>(); }
		EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			return Actor.Destroy() ? EActorPoolStepResult::Ok : EActorPoolStepResult::Failed;
		}
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolComponentStateTest, "ActorPool.Engine.Lifecycle.ComponentBaseline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolComponentStateTest::RunTest(const FString& Parameters)
{
	FActorPoolLifecycleFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("Game world subsystem"), Service))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Fixture.RegisterTrigger();
	if (!TestTrue(TEXT("Register trigger profile"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm physical trigger"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const FActorPoolAcquireResult First = Service->AcquireInitialized(Registration.Id, {}, [this](AActor& Actor) {
		const ATriggerBox* Trigger = CastChecked<ATriggerBox>(&Actor);
		TestTrue(TEXT("Prepare keeps actor hidden"), Actor.IsHidden());
		TestFalse(TEXT("Prepare keeps actor collision gated"), Actor.GetActorEnableCollision());
		TestFalse(TEXT("Prepare keeps shape overlaps gated"), Trigger->GetCollisionComponent()->GetGenerateOverlapEvents());
		return true;
	});
	if (!TestTrue(TEXT("Acquire managed trigger"), First.Succeeded()))
	{
		return false;
	}

	ATriggerBox* Trigger = CastChecked<ATriggerBox>(First.Actor);
	const ATriggerBox* Defaults = GetDefault<ATriggerBox>();
	TestEqual(TEXT("Restore blueprint-visible actor state"), Trigger->IsHidden(), Defaults->IsHidden());
	TestFalse(TEXT("Never turn on initially disabled actor tick"), Trigger->IsActorTickEnabled());
	TestEqual(TEXT("Restore baseline collision mode"), Trigger->GetCollisionComponent()->GetCollisionEnabled(),
		Defaults->GetCollisionComponent()->GetCollisionEnabled());
	TestEqual(TEXT("Restore baseline overlap setting"), Trigger->GetCollisionComponent()->GetGenerateOverlapEvents(),
		Defaults->GetCollisionComponent()->GetGenerateOverlapEvents());

	TestEqual(TEXT("Release trigger"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestTrue(TEXT("Inactive actor is hidden"), Trigger->IsHidden());
	TestFalse(TEXT("Inactive actor collision is off"), Trigger->GetActorEnableCollision());

	Trigger->GetCollisionComponent()->DestroyComponent();
	const FActorPoolAcquireResult Second = Service->Acquire(Registration.Id, {});
	TestFalse(TEXT("Reject a stale cached component plan"), Second.Succeeded());
	TestNull(TEXT("Failure returns no actor"), Second.Actor);
	TestFalse(TEXT("Failure returns no lease"), Second.Handle.IsSet());
	TestTrue(TEXT("Component invalidation preserves registry invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolAdapterSelfDestructTest, "ActorPool.Engine.Lifecycle.AdapterSelfDestruct",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolAdapterSelfDestructTest::RunTest(const FString& Parameters)
{
	FActorPoolLifecycleFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("Game world subsystem"), Service))
	{
		return false;
	}
	const FName AdapterName(TEXT("DestroyDuringPrepare"));
	if (!TestTrue(TEXT("Register test adapter"), Service->RegisterAdapter(AdapterName, MakeShared<FActorPoolDestroyDuringPrepareAdapter>())))
	{
		return false;
	}

	const FActorPoolRegistrationResult Registration = Fixture.RegisterTrigger(AdapterName);
	if (!TestTrue(TEXT("Register adapter profile"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm physical trigger"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const FActorPoolAcquireResult Result = Service->Acquire(Registration.Id, {});
	TestFalse(TEXT("Actor destroying itself during prepare cannot acquire"), Result.Succeeded());
	TestNull(TEXT("Self-destruction returns no actor"), Result.Actor);
	TestFalse(TEXT("Self-destruction returns no lease"), Result.Handle.IsSet());
	TestTrue(TEXT("Self-destruction preserves registry invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolFenceTest, "ActorPool.Engine.Lifecycle.QuarantineFence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolFenceTest::RunTest(const FString& Parameters)
{
	FActorPoolLifecycleFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("Game world subsystem"), Service))
	{
		return false;
	}
	const FName AdapterName(TEXT("AutomationFence"));
	TSharedRef<FActorPoolFenceAdapter> Adapter = MakeShared<FActorPoolFenceAdapter>();
	if (!TestTrue(TEXT("Register fence test adapter"), Service->RegisterAdapter(AdapterName, Adapter)))
	{
		return false;
	}

	const FActorPoolRegistrationResult Registration = Fixture.RegisterTrigger(AdapterName);
	if (!TestTrue(TEXT("Register fence profile"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm physical trigger"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const FActorPoolAcquireResult First = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Acquire trigger before fence"), First.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Release waits for the adapter fence"),
		Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Quarantined);
	TestNull(TEXT("Release immediately invalidates lease"), Service->Resolve(First.Handle));
	Service->Tick(0.0f);
	TestFalse(TEXT("Quarantined actor is unavailable"), Service->Acquire(Registration.Id, {}).Succeeded());

	Adapter->bComplete = true;
	Service->Tick(0.0f);
	const FActorPoolAcquireResult Second = Service->Acquire(Registration.Id, {});
	TestTrue(TEXT("Fence completion makes the physical actor reusable"), Second.Succeeded() && Second.Actor == First.Actor);
	TestNull(TEXT("Fence completion does not restore the old lease"), Service->Resolve(First.Handle));
	TestTrue(TEXT("Fence completion preserves registry invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolLeaseWorkTest, "ActorPool.Engine.Lifecycle.LeaseTimers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolLeaseWorkTest::RunTest(const FString& Parameters)
{
	FActorPoolLifecycleFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("Game world subsystem"), Service))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Fixture.RegisterTrigger();
	if (!TestTrue(TEXT("Register trigger profile"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm physical trigger"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const FActorPoolAcquireResult First = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Acquire trigger before tracking work"), First.Succeeded()))
	{
		return false;
	}
	FActorPoolLeaseWork Work;
	const FTimerHandle Timer = Work.SetTimer(*Service, First.Handle, 1.0f, true, [](AActor&) {});
	FTimerManager& Timers = Fixture.World->GetTimerManager();
	TestTrue(TEXT("Tracked timer is pending"), Timer.IsValid() && Timers.TimerExists(Timer));
	TestEqual(TEXT("Release invalidates first lease"),
		Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	Work.Clear(Timers, First.Handle);
	TestFalse(TEXT("Lease cleanup removes its timer"), Timers.TimerExists(Timer));

	const FActorPoolAcquireResult Second = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Reacquire physical trigger"), Second.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("Reuse physical actor"), First.Actor == Second.Actor);
	TestFalse(TEXT("Stale lease cannot install work for the reused actor"),
		Work.SetTimer(*Service, First.Handle, 1.0f, false, [](AActor&) {}).IsValid());
	const FTimerHandle SecondTimer = Work.SetTimer(*Service, Second.Handle, 1.0f, false, [](AActor&) {});
	TestTrue(TEXT("New lease can install work"), SecondTimer.IsValid());
	Work.Clear(Timers, First.Handle);
	TestTrue(TEXT("Old lease cleanup cannot remove new work"), Timers.TimerExists(SecondTimer));
	Work.ClearAll(Timers);
	TestFalse(TEXT("Teardown removes all remaining owned timers"), Timers.TimerExists(SecondTimer));
	return true;
}

#endif
