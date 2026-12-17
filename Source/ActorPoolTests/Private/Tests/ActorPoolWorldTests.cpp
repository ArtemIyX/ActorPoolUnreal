#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolBlueprintLibrary.h"
	#include "ActorPoolProfile.h"
	#include "ActorPoolSettings.h"
	#include "ActorPoolAutomationFixture.h"
	#include "Engine/StaticMeshActor.h"

using ActorPool::Tests::FActorPoolTestWorld;
using ActorPool::Tests::MakeDefinition;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolReuseTest, "ActorPool.Engine.World.LeaseReuse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolReuseTest::RunTest(const FString& Parameters)
{
	FActorPoolTestWorld World;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Game world has a pool subsystem"), Pool))
	{
		return false;
	}

	const FActorPoolDefinition Definition = MakeDefinition();
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
	if (!TestTrue(TEXT("Pool registration succeeds"), Registration.Succeeded()))
	{
		return false;
	}

	const FActorPoolId Id = Registration.Id;
	TestTrue(TEXT("Identical registration returns the same ID"), Pool->RegisterPool(Definition).Id == Id);
	FActorPoolDefinition SiblingDefinition = Definition;
	SiblingDefinition.ProfileName = TEXT("IndependentProfile");
	const FActorPoolRegistrationResult Sibling = Pool->RegisterPool(SiblingDefinition);
	if (!TestTrue(TEXT("Same class with a different profile has a distinct pool"), Sibling.Succeeded() && Sibling.Id != Id))
	{
		return false;
	}
	TestEqual(TEXT("One physical actor created"), Pool->PrewarmImmediate(Id, 1), 1);
	TestEqual(TEXT("Prewarm leaves the sibling pool empty"), Pool->GetStats(Sibling.Id).Live, 0);
	TestEqual(TEXT("Sibling pool can independently warm the same class"), Pool->PrewarmImmediate(Sibling.Id, 1), 1);
	FActorPoolAcquireParams Params;
	Params.Transform.SetLocation(FVector(100, 200, 300));
	const FActorPoolAcquireResult First = Pool->Acquire(Id, Params);
	if (!TestTrue(TEXT("Acquire prewarmed actor"), First.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("Actor received the leased transform"), First.Actor->GetActorLocation().Equals(Params.Transform.GetLocation()));
	TestTrue(TEXT("Lease resolves while active"), Pool->Resolve(First.Handle) == First.Actor);
	TestEqual(TEXT("Pool is exhausted while actor is active"), Pool->Acquire(Id, Params).Error, EActorPoolAcquireError::CapacityExhausted);
	TestEqual(TEXT("An exhausted pool cannot consume a free actor from the other profile"), Pool->GetStats(Sibling.Id).Free, 1);
	TestEqual(TEXT("First release succeeds"), Pool->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestNull(TEXT("Released lease no longer resolves"), Pool->Resolve(First.Handle));

	for (int32 Cycle = 0; Cycle != 101; ++Cycle)
	{
		const FActorPoolAcquireResult Next = Pool->Acquire(Id, Params);
		if (!TestTrue(TEXT("Warm acquire succeeds"), Next.Succeeded()))
		{
			return false;
		}
		TestTrue(TEXT("Warm acquire keeps the physical actor"), Next.Actor == First.Actor);
		TestTrue(TEXT("New acquisition has a different lease"), Next.Handle != First.Handle);
		TestEqual(TEXT("Stale release does not affect a newer lease"),
			Pool->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::StaleGeneration);
		TestTrue(TEXT("Current lease still resolves"), Pool->Resolve(Next.Handle) == Next.Actor);
		TestEqual(TEXT("Current release succeeds"), Pool->Release(Next.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	}
	TestTrue(TEXT("Storage invariants hold"), Pool->ValidatePool(Id));
	TestEqual(TEXT("Only one retained actor"), Pool->GetStats(Id).Live, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolInvalidationTest, "ActorPool.Engine.World.ExternalInvalidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolInvalidationTest::RunTest(const FString& Parameters)
{
	FActorPoolTestWorld World;
	FActorPoolTestWorld OtherWorld;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	UActorPoolSubsystem* OtherPool = OtherWorld.GetPoolSubsystem();
	if (!TestNotNull(TEXT("First pool subsystem"), Pool) || !TestNotNull(TEXT("Second pool subsystem"), OtherPool))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(MakeDefinition());
	if (!TestTrue(TEXT("Pool registration succeeds"), Registration.Succeeded()))
	{
		return false;
	}
	const FActorPoolId Id = Registration.Id;
	TestEqual(TEXT("One actor is prewarmed"), Pool->PrewarmImmediate(Id, 1), 1);
	const FActorPoolAcquireResult Active = Pool->Acquire(Id, {});
	if (!TestTrue(TEXT("Acquire succeeds"), Active.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Lease belongs to its issuing world"),
		OtherPool->Release(Active.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::WrongWorld);
	TestTrue(TEXT("Physical actor can be destroyed externally"), Active.Actor->Destroy());
	TestNull(TEXT("External destruction invalidates lease"), Pool->Resolve(Active.Handle));
	TestEqual(TEXT("External destruction restores quota"), Pool->GetStats(Id).Live, 0);
	TestEqual(TEXT("Prewarm can reuse capacity"), Pool->PrewarmImmediate(Id, 1), 1);
	TestTrue(TEXT("Storage invariants hold after invalidation"), Pool->ValidatePool(Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolRollbackTest, "ActorPool.Engine.World.Transactions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolRollbackTest::RunTest(const FString& Parameters)
{
	FActorPoolTestWorld World;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(MakeDefinition());
	if (!TestTrue(TEXT("Pool registration succeeds"), Registration.Succeeded()))
	{
		return false;
	}
	const FActorPoolId Id = Registration.Id;
	TestEqual(TEXT("One actor is prewarmed"), Pool->PrewarmImmediate(Id, 1), 1);
	const FActorPoolAcquireResult Failed = Pool->AcquireInitialized(Id, {}, [this, Pool, Id](AActor& Preparing) {
		TestFalse(TEXT("Preparing actor has no active lease"), Pool->GetHandleForActor(Preparing).IsSet());
		TestEqual(TEXT("Recursive acquire is rejected"), Pool->Acquire(Id, {}).Error, EActorPoolAcquireError::ReentrantOperation);
		return false;
	});
	TestFalse(TEXT("Failed initialization returns no lease"), Failed.Handle.IsSet());
	TestNull(TEXT("Failed initialization returns no borrowed actor"), Failed.Actor);
	TestEqual(TEXT("Failed transaction does not leave an active actor"), Pool->GetStats(Id).Active, 0);
	TestTrue(TEXT("Storage invariants hold after rollback"), Pool->ValidatePool(Id));

	const int32 Recreated = Pool->PrewarmImmediate(Id, 1);
	TestTrue(TEXT("One reusable actor remains for the next transaction"), Recreated == 1 || Pool->GetStats(Id).Free == 1);
	const FActorPoolAcquireResult SelfDestroyed = Pool->AcquireInitialized(Id, {}, [this](AActor& Preparing) {
		TestTrue(TEXT("Preparing actor can destroy itself"), Preparing.Destroy());
		return true;
	});
	TestFalse(TEXT("Self-destruction prevents lease success"), SelfDestroyed.Succeeded());
	TestFalse(TEXT("Self-destruction returns no lease"), SelfDestroyed.Handle.IsSet());
	TestEqual(TEXT("Self-destruction frees capacity"), Pool->GetStats(Id).Live, 0);
	TestTrue(TEXT("Storage invariants hold after self-destruction"), Pool->ValidatePool(Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolBlueprintRuntimeTest, "ActorPool.Engine.Blueprint.ClassCompatibility",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolBlueprintRuntimeTest::RunTest(const FString& Parameters)
{
	FActorPoolTestWorld World;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}
	UWorld* Context = Pool->GetWorld();
	UActorPoolProfile* Profile = NewObject<UActorPoolProfile>();
	Profile->ActorClass = ATargetPoint::StaticClass();
	Profile->ProfileName = TEXT("BlueprintTest");
	Profile->Options.MaxCapacity = 1;

	AActor* Actor = Context->GetWorldSettings();
	FActorPoolBlueprintHandle Handle = FActorPoolBlueprintHandle::FromNative({ 1, 1, 1, 0 });
	TestEqual(TEXT("Incompatible requested output class fails before lease creation"),
		UActorPoolBlueprintLibrary::AcquirePooledActor(Context, AStaticMeshActor::StaticClass(),
			FTransform::Identity, Actor, Handle, Profile),
		EActorPoolAcquireError::TypeMismatch);
	TestFalse(TEXT("Mismatch clears output lease"), Handle.ToNative().IsSet());
	TestNull(TEXT("Mismatch clears actor output"), Actor);

	const TSharedRef<TOptional<EActorPoolRegistrationError>> PreloadError =
		MakeShared<TOptional<EActorPoolRegistrationError>>();
	UActorPoolBlueprintLibrary::PreloadPoolProfileAsync(Context, Profile,
		[PreloadError](EActorPoolRegistrationError Error) {
			PreloadError->Emplace(Error);
		});
	if (!TestTrue(TEXT("Resident class completes preload synchronously"), PreloadError->IsSet()) || !TestEqual(TEXT("Resident profile registration succeeds"), PreloadError->GetValue(), EActorPoolRegistrationError::None))
	{
		return false;
	}

	bool bScheduled = false;
	TestEqual(TEXT("Blueprint prewarm request succeeds"),
		UActorPoolBlueprintLibrary::PrewarmPool(Context, ATargetPoint::StaticClass(), 1, bScheduled, Profile),
		EActorPoolRegistrationError::None);
	TestTrue(TEXT("Prewarm queued capacity"), bScheduled);
	Pool->Tick(0);
	if (!TestEqual(TEXT("Compatible output class acquires"),
			UActorPoolBlueprintLibrary::AcquirePooledActor(Context, ATargetPoint::StaticClass(),
				FTransform::Identity, Actor, Handle, Profile),
			EActorPoolAcquireError::None))
	{
		return false;
	}
	TestTrue(TEXT("Acquire returns compatible actor"), Actor && Actor->IsA<ATargetPoint>());
	TestTrue(TEXT("Blueprint lease resolves"), UActorPoolBlueprintLibrary::ResolvePooledActor(Context, Handle) == Actor);
	TestEqual(TEXT("Blueprint release succeeds"), UActorPoolBlueprintLibrary::ReleasePooledActor(Context, Handle),
		EActorPoolReleaseResult::Released);
	TestNull(TEXT("Blueprint lease stops resolving after release"), UActorPoolBlueprintLibrary::ResolvePooledActor(Context, Handle));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolExpiryTest, "ActorPool.Engine.Scheduling.IndexedExpiry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolExpiryTest::RunTest(const FString& Parameters)
{
	FActorPoolTestWorld World;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(MakeDefinition());
	if (!TestTrue(TEXT("Pool registration succeeds"), Registration.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("One actor is prewarmed"), Pool->PrewarmImmediate(Registration.Id, 1), 1);
	const FActorPoolAcquireResult Initial = Pool->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Initial acquire succeeds"), Initial.Succeeded()))
	{
		return false;
	}

	TestTrue(TEXT("Set lifetime on active lease"), Pool->SetLifetime(Initial.Handle, 0.02, false));
	TestTrue(TEXT("Extend the indexed deadline"), Pool->SetLifetime(Initial.Handle, 1.0, false));
	Pool->GetWorld()->Tick(LEVELTICK_All, 0.05f);
	TestTrue(TEXT("The old deadline has no effect after extension"), Pool->IsLeaseActive(Initial.Handle));
	TestTrue(TEXT("Clear the indexed deadline"), Pool->SetLifetime(Initial.Handle, 0.0, false));
	for (int32 Frame = 0; Frame < 21; ++Frame)
	{
		Pool->GetWorld()->Tick(LEVELTICK_All, 0.05f);
	}
	TestTrue(TEXT("The extended deadline has no effect after cancellation"), Pool->IsLeaseActive(Initial.Handle));
	TestTrue(TEXT("Reapply a short deadline"), Pool->SetLifetime(Initial.Handle, 0.02, false));
	Pool->GetWorld()->Tick(LEVELTICK_All, 0.05f);
	TestNull(TEXT("A due lease expires on tick"), Pool->Resolve(Initial.Handle));
	TestEqual(TEXT("Exactly one lifetime expired"), Pool->GetStats(Registration.Id).ExpiredLeases, int64{ 1 });
	TestTrue(TEXT("Expired actor can be reissued"), Pool->Acquire(Registration.Id, {}).Succeeded());
	TestFalse(TEXT("Expiry of prior generation cannot be set after reuse"), Pool->SetLifetime(Initial.Handle, 0.02, false));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolRecycleTest, "ActorPool.Engine.Scheduling.RecyclePolicies",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolRecycleTest::RunTest(const FString& Parameters)
{
	FActorPoolTestWorld World;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}

	for (const EActorPoolExhaustionPolicy Policy : { EActorPoolExhaustionPolicy::RecycleOldest,
			 EActorPoolExhaustionPolicy::RecycleLowestPriority })
	{
		const bool bOldest = Policy == EActorPoolExhaustionPolicy::RecycleOldest;
		FActorPoolDefinition Definition = MakeDefinition();
		Definition.ProfileName = bOldest ? TEXT("Oldest") : TEXT("LowestPriority");
		Definition.Options.MaxCapacity = 2;
		Definition.Options.Exhaustion = Policy;
		Definition.Options.bAllowForcedRecycle = true;
		const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
		if (!TestTrue(TEXT("Opt-in recycler registers"), Registration.Succeeded()))
		{
			return false;
		}
		TestEqual(TEXT("Both slots are warmed"), Pool->PrewarmImmediate(Registration.Id, 2), 2);
		FActorPoolAcquireParams Params;
		Params.RecyclePriority = 10;
		const FActorPoolAcquireResult Older = Pool->Acquire(Registration.Id, Params);
		Params.RecyclePriority = 1;
		const FActorPoolAcquireResult Newer = Pool->Acquire(Registration.Id, Params);
		if (!TestTrue(TEXT("Two active leases fill the pool"), Older.Succeeded() && Newer.Succeeded()))
		{
			return false;
		}
		const FActorPoolAcquireResult Replacement = Pool->Acquire(Registration.Id, {});
		const FActorPoolAcquireResult& Victim = bOldest ? Older : Newer;
		const FActorPoolAcquireResult& Survivor = bOldest ? Newer : Older;
		TestTrue(TEXT("Exhausted acquire reuses the expected physical actor"),
			Replacement.Succeeded() && Replacement.Actor == Victim.Actor);
		TestFalse(TEXT("Recycle revokes the victim lease"), Pool->IsLeaseActive(Victim.Handle));
		TestTrue(TEXT("Recycle preserves the other lease"), Pool->IsLeaseActive(Survivor.Handle));
		TestTrue(TEXT("Storage invariants hold"), Pool->ValidatePool(Registration.Id));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolBatchBudgetTest, "ActorPool.Engine.Scheduling.BatchBudget",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolBatchBudgetTest::RunTest(const FString& Parameters)
{
	TGuardValue SpawnLimit(GetMutableDefault<UActorPoolSettings>()->MaxSpawnsPerFrame, 1);
	TGuardValue SchedulerBudget(GetMutableDefault<UActorPoolSettings>()->SchedulerBudgetMs, 1000.0);
	FActorPoolTestWorld World;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}
	FActorPoolDefinition Definition = MakeDefinition();
	Definition.ProfileName = TEXT("Batch");
	Definition.Options.MaxCapacity = 2;
	Definition.Options.Exhaustion = EActorPoolExhaustionPolicy::Expand;
	Definition.Options.bAllowSynchronousGrowth = true;
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
	if (!TestTrue(TEXT("Expandable pool registers"), Registration.Succeeded()))
	{
		return false;
	}
	FActorPoolAcquireParams Params[2];
	FActorPoolAcquireResult Results[2];
	TestFalse(TEXT("Mismatched output span rejects before creation"),
		Pool->AcquireBatch(Registration.Id, Params, MakeArrayView(Results, 1)));
	TestEqual(TEXT("Mismatched buffer made no actor"), Pool->GetStats(Registration.Id).Live, 0);
	TestTrue(TEXT("Valid batch produces one result per item"), Pool->AcquireBatch(Registration.Id, Params, Results));
	if (!TestTrue(TEXT("First cold acquisition succeeds"), Results[0].Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("The second acquisition shares the frame budget"), Results[1].Error, EActorPoolAcquireError::BudgetExhausted);
	TestTrue(TEXT("Scheduler accepts prewarm after exhaustion"), Pool->SchedulePrewarm(Registration.Id, 2, false));
	Pool->Tick(0);
	TestEqual(TEXT("Scheduled work also respects the same frame's spawn budget"), Pool->GetStats(Registration.Id).Live, 1);
	const FActorPoolHandle Leases[] = { {}, Results[0].Handle, Results[0].Handle };
	EActorPoolReleaseResult Releases[UE_ARRAY_COUNT(Leases)];
	TestTrue(TEXT("Release batch processes mixed invalid and duplicate input"), Pool->ReleaseBatch(Leases, EActorPoolReleaseReason::Completed, Releases));
	TestEqual(TEXT("Malformed handle returns its own error"), Releases[0], EActorPoolReleaseResult::InvalidHandle);
	TestEqual(TEXT("Valid lease is still released"), Releases[1], EActorPoolReleaseResult::Released);
	TestEqual(TEXT("Duplicate does not release another actor"), Releases[2], EActorPoolReleaseResult::NotActive);
	TestEqual(TEXT("Duplicate release leaves exactly one free actor"), Pool->GetStats(Registration.Id).Free, 1);
	return true;
}

#endif
