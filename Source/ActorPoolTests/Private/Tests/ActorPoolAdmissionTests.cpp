#include "ActorPoolAutomationFixture.h"
#include "ActorPoolSettings.h"
#include "GameFramework/Pawn.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

using namespace ActorPool::Tests;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolLoadingAdmissionTest, "ActorPool.Engine.Capacity.LoadingOverride",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolLoadingAdmissionTest::RunTest(const FString& Parameters)
{
	TGuardValue SpawnLimit(GetMutableDefault<UActorPoolSettings>()->MaxSpawnsPerFrame, 1);
	FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}

	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.MaxCapacity = 3;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Pool registers"), Registration.Succeeded()))
	{
		return false;
	}

	TestTrue(TEXT("Identical registration returns its original ID"), Service->RegisterPool(Definition).Id == Registration.Id);
	TestEqual(TEXT("Immediate prewarm respects frame quota by default"), Service->PrewarmImmediate(Registration.Id, 3), 1);
	TestEqual(TEXT("Explicit loading override fills remaining capacity"),
		Service->PrewarmImmediate(Registration.Id, 4, true, EActorPoolCreationBudget::LoadingOverride), 2);
	TestEqual(TEXT("Loading override still honors physical cap"), Service->GetStats(Registration.Id).Live, 3);
	const auto WrongType = Service->Acquire<APawn>(Registration.Id, {});
	TestEqual(TEXT("Typed acquire rejects an incompatible class"), WrongType.Error, EActorPoolAcquireError::TypeMismatch);
	TestEqual(TEXT("Incompatible acquisition did not consume capacity"), Service->GetStats(Registration.Id).Free, 3);

	const auto Lease = Service->Acquire<ATargetPoint>(Registration.Id, {});
	if (TestTrue(TEXT("Typed warm acquire succeeds with a typed borrow"), Lease.Succeeded()))
	{
		TestTrue(TEXT("Typed borrow is the currently resolved actor"), Service->Resolve(Lease.Handle) == Lease.Actor);
		TestEqual(TEXT("Typed lease returns normally"), Service->Release(Lease.Handle, EActorPoolReleaseReason::Completed),
			EActorPoolReleaseResult::Released);
	}
	return TestTrue(TEXT("Native and reverse indexes agree"), Service->ValidatePool(Registration.Id));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolDrainAndTrimTest, "ActorPool.Engine.Capacity.DrainAndTrim",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolDrainAndTrimTest::RunTest(const FString& Parameters)
{
	UActorPoolSettings* Settings = GetMutableDefault<UActorPoolSettings>();
	TGuardValue DestroyLimit(Settings->MaxDestroysPerFrame, 4);
	TGuardValue SchedulerBudget(Settings->SchedulerBudgetMs, 1000.0);
	FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}
	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.MaxCapacity = 300;
	Definition.Options.MinCapacity = 1;
	Definition.Options.ShrinkDelaySec = 0.0;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Pool registers"), Registration.Succeeded()))
	{
		return false;
	}

	TestTrue(TEXT("Reserve cold metadata in two pages"), Service->ReserveMetadata(Registration.Id, 300));
	TestEqual(TEXT("Two resident pages"), Service->GetStats(Registration.Id).ResidentPages, 2);
	TestEqual(TEXT("Prepare three physical actors"), Service->PrewarmImmediate(Registration.Id, 3, true, EActorPoolCreationBudget::LoadingOverride), 3);
	const FActorPoolAcquireResult Held = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Acquire lease across trim and drain"), Held.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("Request idle trim"), Service->TrimIdle(Registration.Id, 3));
	for (int32 Pump = 0; Pump < 8 && Service->GetStats(Registration.Id).Free > 0; ++Pump)
	{
		Service->Tick(0.0f);
	}
	TestEqual(TEXT("Trim honors the configured minimum"), Service->GetStats(Registration.Id).Live, 1);
	TestEqual(TEXT("Trim reclaims empty trailing storage"), Service->GetStats(Registration.Id).ResidentPages, 1);

	if (!TestEqual(TEXT("Rewarm one spare before draining"),
			Service->PrewarmImmediate(Registration.Id, 1, true, EActorPoolCreationBudget::LoadingOverride), 1))
	{
		return false;
	}
	const FActorPoolAcquireResult Spare = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Identify the spare physical actor"), Spare.Succeeded() && Spare.Actor != Held.Actor)
		|| !TestEqual(TEXT("Return the spare to the free list before draining"),
			Service->Release(Spare.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released))
	{
		return false;
	}
	const TWeakObjectPtr<AActor> FreeActor(Spare.Actor);
	const FActorPoolStats BeforeDrain = Service->GetStats(Registration.Id);
	TestTrue(TEXT("The spare physical actor exists before drain"), FreeActor.IsValid());
	TestEqual(TEXT("Drain begins with exactly one outstanding lease"), BeforeDrain.Active, 1);
	TestEqual(TEXT("Drain begins with exactly one free actor"), BeforeDrain.Free, 1);

	TestTrue(TEXT("Drain starts"), Service->UnregisterPool(Registration.Id));
	TestTrue(TEXT("Drain preserves an outstanding lease"), Service->Resolve(Held.Handle) == Held.Actor);
	TestEqual(TEXT("Drain rejects new leases"), Service->Acquire(Registration.Id, {}).Error, EActorPoolAcquireError::PoolRetiring);
	for (int32 Pump = 0; Pump < 8 && Service->GetStats(Registration.Id).Live > 1; ++Pump)
	{
		Service->Tick(0.0f);
	}
	const FActorPoolStats AfterSpare = Service->GetStats(Registration.Id);
	TestFalse(TEXT("Drain destroys the free physical actor"), FreeActor.IsValid());
	TestEqual(TEXT("Drain retired exactly the free actor"), AfterSpare.RetiredActors, BeforeDrain.RetiredActors + 1);
	TestEqual(TEXT("Drain cleared free capacity while retaining the held actor"), AfterSpare.Live, 1);
	TestEqual(TEXT("The held actor remains active after the free actor retires"), AfterSpare.Active, 1);
	TestTrue(TEXT("The held lease still resolves after the free actor retires"), Service->Resolve(Held.Handle) == Held.Actor);

	TestEqual(TEXT("Returning an outstanding lease retires its actor"), Service->Release(Held.Handle, EActorPoolReleaseReason::Completed),
		EActorPoolReleaseResult::Retired);
	for (int32 Pump = 0; Pump < 8 && Service->FindPool(Definition).IsSet(); ++Pump)
	{
		Service->Tick(0.0f);
	}
	TestFalse(TEXT("Finished drain removes the registration"), Service->FindPool(Definition).IsSet());
	TestNull(TEXT("Removed pool cannot resolve the last lease"), Service->Resolve(Held.Handle));

	const FActorPoolRegistrationResult Next = Service->RegisterPool(Definition);
	TestTrue(TEXT("Registration can be recreated with a new identity"), Next.Succeeded() && Next.Id != Registration.Id);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolRetirementBudgetTest, "ActorPool.Engine.Capacity.RetirementBudget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolRetirementBudgetTest::RunTest(const FString& Parameters)
{
	int32& DestroyLimit = GetMutableDefault<UActorPoolSettings>()->MaxDestroysPerFrame;
	TGuardValue Override(DestroyLimit, 1);
	FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}
	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.MaxCapacity = 2;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Pool registers"), Registration.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Prepare two actors"), Service->PrewarmImmediate(Registration.Id, 2, true, EActorPoolCreationBudget::LoadingOverride), 2);
	const FActorPoolAcquireResult A = Service->Acquire(Registration.Id, {});
	const FActorPoolAcquireResult B = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Both leases resolve"), A.Succeeded() && B.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("Mark pool draining"), Service->UnregisterPool(Registration.Id));
	TestEqual(TEXT("First release retires"), Service->Release(A.Handle, EActorPoolReleaseReason::Drained), EActorPoolReleaseResult::Retired);
	TestEqual(TEXT("Second release retires logically in the same frame"), Service->Release(B.Handle, EActorPoolReleaseReason::Drained),
		EActorPoolReleaseResult::Retired);
	TestNull(TEXT("Queued retirement already revoked the lease"), Service->Resolve(B.Handle));
	TestEqual(TEXT("Physical actor counts against quota while waiting"), Service->GetStats(Registration.Id).Retiring, 1);
	Service->Tick(0.0f);
	TestEqual(TEXT("Same-frame scheduler cannot bypass destruction budget"), Service->GetStats(Registration.Id).Retiring, 1);

	DestroyLimit = 2;
	for (int32 Pump = 0; Pump < 8 && Service->FindPool(Definition).IsSet(); ++Pump)
	{
		Service->Tick(0.0f);
	}
	TestFalse(TEXT("Budgeted destroy completes drain"), Service->FindPool(Definition).IsSet());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolQuotaShrinkTest, "ActorPool.Engine.Capacity.ShrinkLiveQuota",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolQuotaShrinkTest::RunTest(const FString& Parameters)
{
	FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}
	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.MaxCapacity = 3;
	Definition.Options.ShrinkDelaySec = 3600.0;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Pool registers"), Registration.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Prepare three actors"), Service->PrewarmImmediate(Registration.Id, 3, true, EActorPoolCreationBudget::LoadingOverride), 3);
	const FActorPoolAcquireResult A = Service->Acquire(Registration.Id, {});
	const FActorPoolAcquireResult B = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Both leases resolve"), A.Succeeded() && B.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("Schedule trim while the free actor is still young"), Service->TrimIdle(Registration.Id, 1));
	Service->Tick(0.0f);
	TestEqual(TEXT("Young actor remains free until idle deadline"), Service->GetStats(Registration.Id).Free, 1);
	TestFalse(TEXT("Delayed idle trim does not keep the subsystem ticking"), Service->IsTickable());
	const auto Ticket = Service->QueuePrewarm(Registration.Id, 3, EActorPoolPrewarmMode::Available);
	TestTrue(TEXT("Independent prewarm ticket initially accepted"), Ticket.IsSet());
	TestTrue(TEXT("Shrink quota while two leases are active"), Service->SetMaxCapacity(Registration.Id, 1));
	ActorPool::Scheduling::FPrewarmResult Prewarm;
	TestEqual(TEXT("Ticket remains queryable after shrink"), Service->PollPrewarm(Ticket, Prewarm, true),
		ActorPool::Scheduling::EPrewarmTicketResult::Found);
	TestEqual(TEXT("Quota shrink fails unattainable prewarm tickets"), Prewarm.State,
		ActorPool::Scheduling::EPrewarmTicketState::Failed);
	for (int32 Pump = 0; Pump < 8 && Service->GetStats(Registration.Id).Free > 0; ++Pump)
	{
		Service->Tick(0.0f);
	}
	TestEqual(TEXT("Quota trim retires the idle actor without waiting for idle age"), Service->GetStats(Registration.Id).Free, 0);
	TestEqual(TEXT("Both active leases remain valid above the new quota"), Service->GetStats(Registration.Id).Active, 2);
	TestEqual(TEXT("Returning excess active capacity retires the actor"),
		Service->Release(A.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Retired);
	TestTrue(TEXT("Other lease still resolves"), Service->Resolve(B.Handle) == B.Actor);
	TestEqual(TEXT("Pool converges to the new quota"), Service->GetStats(Registration.Id).Live, 1);
	TestEqual(TEXT("Returning within quota is warm-reusable"),
		Service->Release(B.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestTrue(TEXT("Pool contracts remain valid after quota changes"), Service->ValidatePool(Registration.Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolAdaptiveRetentionTest, "ActorPool.Engine.Capacity.AdaptiveRetention",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolAdaptiveRetentionTest::RunTest(const FString& Parameters)
{
	UActorPoolSettings* Settings = GetMutableDefault<UActorPoolSettings>();
	TGuardValue SpawnLimit(Settings->MaxSpawnsPerFrame, 8);
	TGuardValue DestroyLimit(Settings->MaxDestroysPerFrame, 8);
	TGuardValue SchedulerBudget(Settings->SchedulerBudgetMs, 1000.0);
	FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}
	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.MinCapacity = 1;
	Definition.Options.MaxCapacity = 5;
	Definition.Options.TargetFree = 1;
	Definition.Options.GrowthStep = 2;
	Definition.Options.ShrinkStep = 4;
	Definition.Options.ShrinkDelaySec = 0.0;
	Definition.Options.bAdaptiveGrowth = true;
	Definition.Options.bAdaptiveTrim = true;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register adaptive pool"), Registration.Succeeded())
		|| !TestEqual(TEXT("Warm just one starting actor"), Service->PrewarmImmediate(Registration.Id, 1, true, EActorPoolCreationBudget::LoadingOverride), 1))
	{
		return false;
	}
	const FActorPoolAcquireResult First = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Initial acquire uses the warm actor"), First.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Acquire does not spawn the adaptive reserve inline"), Service->GetStats(Registration.Id).Live, 1);
	Service->Tick(0.0f);
	TestEqual(TEXT("Scheduler replenishes the free target plus the growth step"), Service->GetStats(Registration.Id).Free, 3);

	const FActorPoolAcquireResult Held = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Second lease comes from the adaptive reserve"), Held.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Available stock above the target does not request more growth"), Service->GetStats(Registration.Id).Free, 2);
	TestEqual(TEXT("Release can request adaptive trimming"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	Service->Tick(0.0f);
	TestEqual(TEXT("Trim stops at the free target"), Service->GetStats(Registration.Id).Free, 1);
	TestEqual(TEXT("Trim preserves the held lease and one reserve actor"), Service->GetStats(Registration.Id).Live, 2);
	TestTrue(TEXT("The held actor still resolves"), Service->Resolve(Held.Handle) == Held.Actor);
	TestNull(TEXT("Trimming does not make the returned lease valid again"), Service->Resolve(First.Handle));

	TestEqual(TEXT("Release the held lease"), Service->Release(Held.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	Service->Tick(0.0f);
	TestEqual(TEXT("Idle retention leaves one actor"), Service->GetStats(Registration.Id).Live, 1);
	TestFalse(TEXT("No maintenance runs once the pool is settled"), Service->IsTickable());
	TestTrue(TEXT("Adaptive scheduler preserved pool invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

#endif
