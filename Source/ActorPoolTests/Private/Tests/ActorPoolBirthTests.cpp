#include "ActorPoolBirthProbes.h"

#include "TimerManager.h"

void AActorPoolFailingBirthProbe::BeginPlay()
{
	Super::BeginPlay();
	Destroy();
}

void AActorPoolTimedBirthProbe::BeginPlay()
{
	Super::BeginPlay();
	GetWorldTimerManager().SetTimer(BirthTimer, this, &ThisClass::OnBirthTimer, 0.02f, true);
	bScheduledAtBirth = HasBirthWork();
}

void AActorPoolTimedBirthProbe::CancelBirthWork()
{
	GetWorldTimerManager().ClearTimer(BirthTimer);
}

bool AActorPoolTimedBirthProbe::HasBirthWork() const
{
	return GetWorldTimerManager().TimerExists(BirthTimer);
}

void AActorPoolTimedBirthProbe::OnBirthTimer()
{
	++CallbackCount;
}

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAdapter.h"
	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolSettings.h"
	#include "Misc/AutomationTest.h"

namespace
{
	class FTimedBirthAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override { return Actor.IsA<AActorPoolTimedBirthProbe>(); }

		EActorPoolStepResult Reset(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			auto* Probe = CastChecked<AActorPoolTimedBirthProbe>(&Actor);
			Probe->CancelBirthWork();
			return EActorPoolStepResult::Ok;
		}
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolFinishSpawningFailureTest, "ActorPool.Engine.Lifecycle.Birth.FinishSpawningFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolFinishSpawningFailureTest::RunTest(const FString& Parameters)
{
	TGuardValue LiveBudget(GetMutableDefault<UActorPoolSettings>()->MaxWorldLiveActors, 1);
	ActorPool::Tests::FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}

	FActorPoolDefinition Definition = ActorPool::Tests::MakeDefinition();
	Definition.ActorClass = AActorPoolFailingBirthProbe::StaticClass();
	Definition.Options.Exhaustion = EActorPoolExhaustionPolicy::Expand;
	Definition.Options.bAllowSynchronousGrowth = true;
	const FActorPoolRegistrationResult FailingPool = Service->RegisterPool(Definition);
	const FActorPoolRegistrationResult HealthyPool = Service->RegisterPool(ActorPool::Tests::MakeDefinition());
	if (!TestTrue(TEXT("Registered both pools"), FailingPool.Succeeded() && HealthyPool.Succeeded()))
	{
		return false;
	}

	const FActorPoolAcquireResult Failed = Service->Acquire(FailingPool.Id, {});
	TestEqual(TEXT("Self-destruction during FinishSpawning is a spawn failure"), Failed.Error, EActorPoolAcquireError::SpawnFailed);
	TestNull(TEXT("Failure returns no actor"), Failed.Actor);
	TestFalse(TEXT("Failure returns no lease"), Failed.Handle.IsSet());
	const FActorPoolStats Stats = Service->GetStats(FailingPool.Id);
	TestEqual(TEXT("Failure rolls back the creation reservation"), Stats.Reserved, 0);
	TestEqual(TEXT("Failure leaves no charged physical actor"), Stats.Live, 0);
	TestTrue(TEXT("Failure preserves registry invariants"), Service->ValidatePool(FailingPool.Id));
	TestEqual(TEXT("Another pool can use the sole world slot"), Service->PrewarmImmediate(HealthyPool.Id, 1), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolTimedBirthTest, "ActorPool.Engine.Lifecycle.Birth.ManagedTimer",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolTimedBirthTest::RunTest(const FString& Parameters)
{
	ActorPool::Tests::FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}

	FActorPoolDefinition Definition = ActorPool::Tests::MakeDefinition();
	Definition.ActorClass = AActorPoolTimedBirthProbe::StaticClass();
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Definition.Options.AdapterName = TEXT("TimedBirth");
	if (!TestTrue(TEXT("Register timer cleanup adapter"), Service->RegisterAdapter(Definition.Options.AdapterName, MakeShared<FTimedBirthAdapter>())))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Registered timer actor pool"), Registration.Succeeded()) || !TestEqual(TEXT("Prewarm physical timer actor"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}
	const auto Lease = Service->Acquire<AActorPoolTimedBirthProbe>(Registration.Id, {});
	if (!TestTrue(TEXT("Acquire prewarmed timer actor"), Lease.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("BeginPlay scheduled a real world timer"), Lease.Actor->bScheduledAtBirth);
	TestFalse(TEXT("Managed boot reset cleared the timer before publication"), Lease.Actor->HasBirthWork());
	Service->GetWorld()->Tick(LEVELTICK_All, 0.1f);
	TestEqual(TEXT("Birth work never dispatched into the active lease"), Lease.Actor->CallbackCount, 0);
	TestEqual(TEXT("Release timer actor"), Service->Release(Lease.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	return true;
}

#endif
