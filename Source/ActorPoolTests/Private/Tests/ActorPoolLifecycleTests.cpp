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

	#if WITH_EDITOR
		#include "Components/SceneComponent.h"
		#include "Engine/Blueprint.h"
		#include "Engine/SCS_Node.h"
		#include "Engine/SimpleConstructionScript.h"
		#include "Kismet2/BlueprintEditorUtils.h"
		#include "Kismet2/KismetEditorUtilities.h"
		#include "UObject/StrongObjectPtr.h"
		#include "UObject/UnrealType.h"
	#endif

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

	class FActorPoolFailingResetAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override { return Actor.IsA<ATriggerBox>(); }

		EActorPoolStepResult Reset(AActor&, const FActorPoolBlueprintContext& Context) const override
		{
			if (Context.Handle.ToNative().IsSet())
			{
				++FailedResets;
				return EActorPoolStepResult::Failed;
			}
			return EActorPoolStepResult::Ok;
		}

		void Retire(AActor&, const FActorPoolBlueprintContext&) const override { ++RetireCalls; }

		mutable int32 FailedResets = 0;
		mutable int32 RetireCalls = 0;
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolAdapterResetFailureTest, "ActorPool.Engine.Lifecycle.AdapterResetFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolAdapterResetFailureTest::RunTest(const FString& Parameters)
{
	FActorPoolLifecycleFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("Game world subsystem"), Service))
	{
		return false;
	}
	const FName AdapterName(TEXT("ResetFailureAutomation"));
	TSharedRef<FActorPoolFailingResetAdapter> Adapter = MakeShared<FActorPoolFailingResetAdapter>();
	if (!TestTrue(TEXT("Register the failing reset adapter"), Service->RegisterAdapter(AdapterName, Adapter)))
	{
		return false;
	}

	const FActorPoolRegistrationResult Registration = Fixture.RegisterTrigger(AdapterName);
	if (!TestTrue(TEXT("Register the adapter-backed pool"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm a trigger before exercising its release"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const FActorPoolAcquireResult First = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Acquire trigger before its reset fails"), First.Succeeded()))
	{
		return false;
	}
	const TWeakObjectPtr<AActor> FailedActor(First.Actor);
	TestEqual(TEXT("Adapter reset failure is reported"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed),
		EActorPoolReleaseResult::ResetFailed);
	TestEqual(TEXT("The failed reset is called exactly once"), Adapter->FailedResets, 1);
	TestEqual(TEXT("The unusable actor is retired exactly once"), Adapter->RetireCalls, 1);
	TestNull(TEXT("The failed lease no longer resolves"), Service->Resolve(First.Handle));
	TestFalse(TEXT("Engine destruction invalidates the failed physical actor"), FailedActor.IsValid());
	const FActorPoolStats Failed = Service->GetStats(Registration.Id);
	TestEqual(TEXT("The failure appears in diagnostics"), Failed.ResetFailures, int64(1));
	TestEqual(TEXT("The failed physical actor is not placed on the free list"), Failed.Free, 0);
	TestEqual(TEXT("Confirmed destruction releases the actor's live charge"), Failed.Live, 0);
	TestEqual(TEXT("An empty warm pool cannot acquire the failed actor"), Service->Acquire(Registration.Id, {}).Error,
		EActorPoolAcquireError::CapacityExhausted);
	TestTrue(TEXT("Reset failure preserves registry invariants"), Service->ValidatePool(Registration.Id));

	if (!TestEqual(TEXT("Capacity can be prewarmed again after retirement"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}
	const FActorPoolAcquireResult Second = Service->Acquire(Registration.Id, {});
	TestTrue(TEXT("A new physical actor and generation are available"), Second.Succeeded() && TWeakObjectPtr<AActor>(Second.Actor) != FailedActor && Second.Handle.Generation > First.Handle.Generation);
	TestNull(TEXT("Replacement never revives the failed lease"), Service->Resolve(First.Handle));
	return true;
}

	#if WITH_EDITOR

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolDisabledComponentTickTest, "ActorPool.Engine.Lifecycle.DisabledComponentTick",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolDisabledComponentTickTest::RunTest(const FString& Parameters)
{
	const FName ComponentName(TEXT("InitiallyDisabledTick"));
	UPackage* Package = GetTransientPackage();
	const FName Name = MakeUniqueObjectName(Package, UBlueprint::StaticClass(), TEXT("ActorPoolTransientComponentTick"));
	TStrongObjectPtr<UBlueprint> Blueprint(FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, Name, BPTYPE_Normal));
	if (!TestTrue(TEXT("Create an in-memory actor Blueprint with a construction script"), Blueprint && Blueprint->SimpleConstructionScript))
	{
		return false;
	}

	USimpleConstructionScript* Construction = Blueprint->SimpleConstructionScript;
	USCS_Node* Node = Construction->CreateNode(USceneComponent::StaticClass(), ComponentName);
	USceneComponent* Template = Node ? Cast<USceneComponent>(Node->ComponentTemplate) : nullptr;
	if (!TestNotNull(TEXT("Create a scene component template"), Template))
	{
		return false;
	}
	Template->PrimaryComponentTick.bCanEverTick = true;
	Template->PrimaryComponentTick.bStartWithTickEnabled = false;
	Template->SetAutoActivate(false);
	Construction->AddNode(Node);
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint.Get());
	FKismetEditorUtilities::CompileBlueprint(Blueprint.Get());
	if (!TestTrue(TEXT("Compile the Blueprint fixture"), Blueprint->Status == BS_UpToDate && Blueprint->GeneratedClass))
	{
		return false;
	}

	FActorPoolLifecycleFixture Fixture;
	UActorPoolSubsystem* Service = Fixture.Service;
	if (!TestNotNull(TEXT("Game world subsystem"), Service))
	{
		return false;
	}
	FActorPoolDefinition Definition;
	Definition.ActorClass = Blueprint->GeneratedClass;
	Definition.ProfileName = TEXT("DisabledComponentTickAutomation");
	Definition.Options.MaxCapacity = 1;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register the Blueprint with its authored tick baseline"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm the Blueprint actor"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const FObjectPropertyBase* ComponentProperty = FindFProperty<FObjectPropertyBase>(Blueprint->GeneratedClass, ComponentName);
	if (!TestNotNull(TEXT("Find the generated component property"), ComponentProperty))
	{
		return false;
	}
	USceneComponent* Component = nullptr;
	const FActorPoolAcquireResult First = Service->AcquireInitialized(Registration.Id, {}, [&](AActor& Actor) {
		Component = Cast<USceneComponent>(ComponentProperty->GetObjectPropertyValue_InContainer(&Actor));
		if (!TestTrue(TEXT("The authored component can tick and has a registered tick function"),
				Component && Component->PrimaryComponentTick.bCanEverTick && Component->PrimaryComponentTick.IsTickFunctionRegistered()))
		{
			return false;
		}
		TestFalse(TEXT("The component is authored to start with tick disabled"), Component->PrimaryComponentTick.bStartWithTickEnabled);
		TestFalse(TEXT("The component tick is disabled before activation"), Component->IsComponentTickEnabled());
		Component->SetComponentTickEnabled(true);
		return TestTrue(TEXT("Initializer changed the tick state so the restore is observable"), Component->IsComponentTickEnabled());
	});
	if (!TestTrue(TEXT("Acquire the Blueprint actor"), First.Succeeded() && Component))
	{
		return false;
	}
	TestFalse(TEXT("Baseline restored the component's initially disabled tick"), Component->IsComponentTickEnabled());

	Component->SetComponentTickEnabled(true);
	TestEqual(TEXT("Release the actor after gameplay enables its component tick"),
		Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestFalse(TEXT("Release quenches the manually enabled tick"), Component->IsComponentTickEnabled());
	const FActorPoolAcquireResult Second = Service->Acquire(Registration.Id, {});
	TestTrue(TEXT("The same physical actor is reusable"), Second.Succeeded() && Second.Actor == First.Actor);
	TestFalse(TEXT("Reuse preserves the authored disabled tick"), Component->IsComponentTickEnabled());
	TestTrue(TEXT("Component tick restoration preserves registry invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

	#endif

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
