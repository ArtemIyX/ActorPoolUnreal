#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolCore/PoolStorage.h"
	#include "ActorPoolScheduling/CommandInbox.h"
	#include "ActorPoolSettings.h"
	#include "HAL/PlatformTime.h"

namespace ActorPool::Tests
{
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolCrossPoolReentrancyTest, "ActorPool.Engine.Lifecycle.CrossPoolReentrancy",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolCrossPoolReentrancyTest::RunTest(const FString& Parameters)
	{
		using namespace ActorPool::Scheduling;

		constexpr int32 FirstPageSlots = static_cast<int32>(Core::SlotsPerPage);
		constexpr int32 WorldSlots = FirstPageSlots + 2;
		UActorPoolSettings* Settings = GetMutableDefault<UActorPoolSettings>();
		TGuardValue InboxCapacity(Settings->InboxCapacity, 2);
		TGuardValue WorldCapacity(Settings->MaxWorldLiveActors, WorldSlots);
		TGuardValue MetadataCapacity(Settings->MaxSlots, WorldSlots);
		TGuardValue SpawnLimit(Settings->MaxSpawnsPerFrame, WorldSlots);
		TGuardValue ClaimTimeout(Settings->DeferredClaimTimeoutSeconds, 60.0);

		FActorPoolTestWorld Fixture;
		UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Game world subsystem"), Service))
		{
			return false;
		}

		FActorPoolDefinition Source = MakeDefinition();
		Source.ProfileName = TEXT("CrossPoolSource");
		FActorPoolDefinition Target = Source;
		Target.ProfileName = TEXT("CrossPoolTarget");
		Target.Options.MaxCapacity = FirstPageSlots + 1;
		Target.Options.ReserveSlots = 1;
		Target.Options.Exhaustion = EActorPoolExhaustionPolicy::Expand;
		Target.Options.bAllowSynchronousGrowth = true;
		const FActorPoolRegistrationResult SourcePool = Service->RegisterPool(Source);
		const FActorPoolRegistrationResult TargetPool = Service->RegisterPool(Target);
		if (!TestTrue(TEXT("Register two independent pools"), SourcePool.Succeeded() && TargetPool.Succeeded() && SourcePool.Id != TargetPool.Id)
			|| !TestEqual(TEXT("Source has a prewarmed actor"), Service->PrewarmImmediate(SourcePool.Id, 1), 1)
			|| !TestEqual(TEXT("Fill only the first target metadata page"), Service->PrewarmImmediate(TargetPool.Id, FirstPageSlots), FirstPageSlots))
		{
			return false;
		}

		TArray<FActorPoolAcquireResult> Existing;
		Existing.Reserve(FirstPageSlots);
		for (int32 Index = 0; Index < FirstPageSlots; ++Index)
		{
			const FActorPoolAcquireResult Lease = Service->Acquire(TargetPool.Id, {});
			if (!Lease.Succeeded())
			{
				AddError(TEXT("Fixture could not lease every actor in the first metadata page."));
				return false;
			}
			Existing.Add(Lease);
		}
		const FActorPoolStats Before = Service->GetStats(TargetPool.Id);
		TestEqual(TEXT("One target metadata page is resident"), Before.ResidentPages, 1);
		TestEqual(TEXT("Every resident target slot is occupied"), Before.Active, Before.SlotCapacity);
		TestEqual(TEXT("Target is warm-exhausted before the callback"), Before.Free, 0);

		uint64 Epoch = 0;
		const auto Inbox = Service->GetDeferredEndpoint(Epoch);
		if (!TestTrue(TEXT("The real inbox is enabled for both pool IDs"),
				Inbox.IsValid() && Epoch == SourcePool.Id.WorldEpoch && Epoch == TargetPool.Id.WorldEpoch))
		{
			return false;
		}
		const FVector ExpectedLocation(100.0, 25.0, 50.0);
		FCommand Command;
		Command.Target.Pool = TargetPool.Id.Value;
		Command.Location = { ExpectedLocation.X, ExpectedLocation.Y, ExpectedLocation.Z };

		FActorPoolAcquireResult Nested;
		EInboxResult Enqueued = EInboxResult::InvalidTicket;
		FCommandTicket Ticket;
		const FActorPoolAcquireResult Outer = Service->AcquireInitialized(SourcePool.Id, {}, [&](AActor&) {
			Nested = Service->Acquire(TargetPool.Id, {});
			Enqueued = Inbox->Submit(Epoch, Command, Ticket);
			return true;
		});
		if (!TestTrue(TEXT("Outer acquire completes despite the rejected recursive request"), Outer.Succeeded())
			|| !TestEqual(TEXT("Callback can submit a value-only request to another pool"), Enqueued, EInboxResult::Accepted))
		{
			return false;
		}
		TestEqual(TEXT("Synchronous recursion into a different pool is rejected"), Nested.Error, EActorPoolAcquireError::ReentrantOperation);
		TestNull(TEXT("Rejected nested acquire produces no actor"), Nested.Actor);
		TestFalse(TEXT("Rejected nested acquire produces no lease"), Nested.Handle.IsSet());
		TestEqual(TEXT("Neither the nested call nor submit grows storage inline"), Service->GetStats(TargetPool.Id).SlotCapacity,
			Before.SlotCapacity);
		TestEqual(TEXT("Deferred submit has not created a physical actor inline"), Service->GetStats(TargetPool.Id).CreatedActors,
			Before.CreatedActors);
		FCompletion Completion;
		TestEqual(TEXT("Inbox completion cannot be claimed before pumping"), Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion),
			EInboxResult::NotReady);

		Service->Tick(0.0f);
		if (!TestEqual(TEXT("Deferred cold acquisition is claimable after the world pump"),
				Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion), EInboxResult::Accepted)
			|| !TestEqual(TEXT("Deferred acquisition succeeds"), Completion.ResultCode, static_cast<uint8>(EActorPoolAcquireError::None)))
		{
			return false;
		}
		const FActorPoolHandle Deferred{ Epoch, Completion.OwnedLease.Generation, Completion.OwnedLease.Pool, Completion.OwnedLease.Slot };
		AActor* DeferredActor = Service->Resolve(Deferred);
		if (!TestNotNull(TEXT("Claim resolves the deferred lease"), DeferredActor))
		{
			return false;
		}
		TestEqual(TEXT("Deferred lease belongs to the target pool"), Deferred.PoolId, TargetPool.Id.Value);
		TestEqual(TEXT("Deferred command passed its transform by value"), DeferredActor->GetActorLocation(), ExpectedLocation);
		TestTrue(TEXT("Outer lease still resolves across target metadata growth"), Service->Resolve(Outer.Handle) == Outer.Actor);
		const FActorPoolStats After = Service->GetStats(TargetPool.Id);
		TestEqual(TEXT("Deferred cold acquisition brought in exactly one new page"), After.ResidentPages, Before.ResidentPages + 1);
		TestEqual(TEXT("Metadata capacity crossed the original page boundary"), After.SlotCapacity, Before.SlotCapacity + 1);
		TestEqual(TEXT("Exactly one physical actor was created"), After.CreatedActors, Before.CreatedActors + 1);
		TestEqual(TEXT("Exactly one additional lease became active"), After.Active, Before.Active + 1);
		TestTrue(TEXT("Every earlier target lease survives metadata growth"), !Existing.ContainsByPredicate([Service](const FActorPoolAcquireResult& Entry) {
			return Service->Resolve(Entry.Handle) != Entry.Actor;
		}));
		TestEqual(TEXT("Completion cannot transfer the lease twice"), Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion),
			EInboxResult::InvalidTicket);
		TestTrue(TEXT("Both registries remain valid"), Service->ValidatePool(SourcePool.Id) && Service->ValidatePool(TargetPool.Id));

		TestEqual(TEXT("Release the deferred lease"), Service->Release(Deferred, EActorPoolReleaseReason::Completed),
			EActorPoolReleaseResult::Released);
		bool bAllReleased = true;
		for (const FActorPoolAcquireResult& Entry : Existing)
		{
			bAllReleased &= Service->Release(Entry.Handle, EActorPoolReleaseReason::Completed) == EActorPoolReleaseResult::Released;
		}
		TestTrue(TEXT("Every earlier target lease can still be released"), bAllReleased);
		TestEqual(TEXT("Release the independent outer lease"), Service->Release(Outer.Handle, EActorPoolReleaseReason::Completed),
			EActorPoolReleaseResult::Released);
		TestTrue(TEXT("Both registries remain valid after release"), Service->ValidatePool(SourcePool.Id) && Service->ValidatePool(TargetPool.Id));
		return true;
	}
} // namespace ActorPool::Tests

#endif
