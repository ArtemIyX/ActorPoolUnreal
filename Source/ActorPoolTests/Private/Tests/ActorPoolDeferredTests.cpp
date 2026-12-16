#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolScheduling/CommandInbox.h"
	#include "ActorPoolSettings.h"
	#include "Async/Async.h"
	#include "HAL/PlatformProcess.h"
	#include "HAL/PlatformTime.h"
	#include "Templates/UnrealTemplate.h"

using namespace ActorPool::Scheduling;
using ActorPool::Tests::FActorPoolTestWorld;
using ActorPool::Tests::MakeDefinition;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolPrewarmTicketIntegrationTest, "ActorPool.Engine.Scheduler.PrewarmTickets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolPrewarmTicketIntegrationTest::RunTest(const FString& Parameters)
{
	UActorPoolSettings* Settings = GetMutableDefault<UActorPoolSettings>();
	TGuardValue TicketLimit(Settings->MaxPrewarmTickets, 2);
	TGuardValue SpawnLimit(Settings->MaxSpawnsPerFrame, 1);
	TGuardValue Budget(Settings->SchedulerBudgetMs, 1000.0);

	FActorPoolTestWorld World;
	UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}
	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.MaxCapacity = 3;
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register pool"), Registration.Succeeded()))
	{
		return false;
	}

	const FActorPoolId Id = Registration.Id;
	const FPrewarmTicket Available = Pool->QueuePrewarm(Id, 1, EActorPoolPrewarmMode::Available);
	const FPrewarmTicket Total = Pool->QueuePrewarm(Id, 3, EActorPoolPrewarmMode::TotalCapacity);
	if (!TestTrue(TEXT("Both request modes produce distinct tickets"),
			Available.IsSet() && Total.IsSet() && Available != Total))
	{
		return false;
	}
	TestFalse(TEXT("The bounded request store rejects a third request"),
		Pool->QueuePrewarm(Id, 2, EActorPoolPrewarmMode::Available).IsSet());

	FPrewarmResult Result;
	TestEqual(TEXT("Pending result can be inspected without consuming it"),
		Pool->PollPrewarm(Available, Result, true), EPrewarmTicketResult::Found);
	TestEqual(TEXT("The empty pool still needs one actor"), Result.Remaining, uint32{ 1 });
	TestEqual(TEXT("Initial state is queued"), Result.State, EPrewarmTicketState::Queued);

	Pool->Tick(0.0f);
	TestEqual(TEXT("Coalesced requests share one physical creation"), Pool->GetStats(Id).Live, 1);
	TestEqual(TEXT("The smaller ticket remains available at completion"),
		Pool->PollPrewarm(Available, Result, true), EPrewarmTicketResult::Found);
	TestEqual(TEXT("The smaller ticket completed"), Result.State, EPrewarmTicketState::Completed);
	TestEqual(TEXT("The smaller ticket observed exactly one creation"), Result.Created, uint32{ 1 });
	TestEqual(TEXT("Consumed result cannot be claimed again"),
		Pool->PollPrewarm(Available, Result), EPrewarmTicketResult::InvalidTicket);

	TestTrue(TEXT("Cancel the larger ticket after partial progress"), Pool->CancelPrewarm(Total));
	TestEqual(TEXT("Partial result remains claimable"),
		Pool->PollPrewarm(Total, Result, true), EPrewarmTicketResult::Found);
	TestEqual(TEXT("Canceled result stays terminal"), Result.State, EPrewarmTicketState::Canceled);
	TestEqual(TEXT("Cancel preserves already-created actors"), Result.Created, uint32{ 1 });
	TestEqual(TEXT("Cancel preserves remaining demand"), Result.Remaining, uint32{ 2 });

	const FPrewarmTicket AlreadyReady = Pool->QueuePrewarm(Id, 1, EActorPoolPrewarmMode::Available);
	TestTrue(TEXT("Consuming terminal results returns storage capacity"), AlreadyReady.IsSet());
	TestEqual(TEXT("Satisfied target completes immediately"),
		Pool->PollPrewarm(AlreadyReady, Result, true), EPrewarmTicketResult::Found);
	TestEqual(TEXT("Satisfied target has a terminal result"), Result.State, EPrewarmTicketState::Completed);
	TestEqual(TEXT("Satisfied target schedules no creation"), Result.Created, uint32{ 0 });
	TestEqual(TEXT("Canceled work leaves the existing actor usable"), Pool->GetStats(Id).Free, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolDeferredInboxIntegrationTest, "ActorPool.Engine.Scheduler.DeferredInbox",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolDeferredInboxIntegrationTest::RunTest(const FString& Parameters)
{
	UActorPoolSettings* Settings = GetMutableDefault<UActorPoolSettings>();
	TGuardValue InboxLimit(Settings->InboxCapacity, 1);
	TGuardValue SpawnLimit(Settings->MaxSpawnsPerFrame, 1);
	TGuardValue ClaimTimeout(Settings->DeferredClaimTimeoutSeconds, 60.0);
	TSharedPtr<FCommandInbox, ESPMode::ThreadSafe> Inbox;
	uint64 Epoch = 0;
	FCommand Command;
	{
		FActorPoolTestWorld World;
		UActorPoolSubsystem* Pool = World.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Pool subsystem"), Pool))
		{
			return false;
		}
		FActorPoolDefinition Definition = MakeDefinition();
		Definition.Options.NetworkMode = EActorPoolNetworkMode::ServerOnly;
		const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
		if (!TestTrue(TEXT("Authoritative pool registered"), Registration.Succeeded()) || !TestEqual(TEXT("Prewarm a physical actor"), Pool->PrewarmImmediate(Registration.Id, 1), 1))
		{
			return false;
		}
		Inbox = Pool->GetDeferredEndpoint(Epoch);
		if (!TestTrue(TEXT("Opt-in inbox exists"), Inbox.IsValid() && Epoch == Registration.Id.WorldEpoch))
		{
			return false;
		}

		const FActorPoolId Id = Registration.Id;
		Command.Target.Pool = Id.Value;
		Command.Location = { 10.0, 20.0, 30.0 };
		FCommandTicket Ticket;
		TFuture<EInboxResult> WorkerSubmit = Async(EAsyncExecution::Thread, [Inbox, Epoch, Command, &Ticket] {
			return Inbox->Submit(Epoch, Command, Ticket);
		});
		if (!TestEqual(TEXT("Worker can enqueue value-only acquire"), WorkerSubmit.Get(), EInboxResult::Accepted))
		{
			return false;
		}
		FCommandTicket Rejected;
		TestEqual(TEXT("Second pending command hits backpressure"), Inbox->Submit(Epoch, Command, Rejected), EInboxResult::Full);
		FCompletion Completion;
		TestEqual(TEXT("Completion waits for a world pump"),
			Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion), EInboxResult::NotReady);
		Pool->Tick(0.0f);
		if (!TestEqual(TEXT("Game thread pump publishes acquire completion"),
				Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion), EInboxResult::Accepted))
		{
			return false;
		}
		TestEqual(TEXT("Acquire result code"), Completion.ResultCode, static_cast<uint8>(EActorPoolAcquireError::None));
		const FTicket& Lease = Completion.OwnedLease;
		const FActorPoolHandle Handle{ Epoch, Lease.Generation, Lease.Pool, Lease.Slot };
		const AActor* Actor = Pool->Resolve(Handle);
		if (!TestNotNull(TEXT("Claim transferred an active lease"), Actor))
		{
			return false;
		}
		TestEqual(TEXT("Worker placement survived the command handoff"), Actor->GetActorLocation(), FVector(10, 20, 30));
		TestEqual(TEXT("An acquire completion can be claimed only once"),
			Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion), EInboxResult::InvalidTicket);

		FCommand Release;
		Release.Kind = ECommandKind::Release;
		Release.Target = Lease;
		TestEqual(TEXT("Enqueue release with exact lease"), Inbox->Submit(Epoch, Release, Ticket), EInboxResult::Accepted);
		Pool->Tick(0.0f);
		TestEqual(TEXT("Release completion available"), Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion), EInboxResult::Accepted);
		TestEqual(TEXT("Release result code"), Completion.ResultCode, static_cast<uint8>(EActorPoolReleaseResult::Released));
		TestNull(TEXT("Deferred release invalidates the lease"), Pool->Resolve(Handle));

		TestEqual(TEXT("Enqueue a request to cancel"), Inbox->Submit(Epoch, Command, Ticket), EInboxResult::Accepted);
		TestEqual(TEXT("Cancel before execution"), Inbox->Cancel(Ticket), EInboxResult::Accepted);
		Pool->Tick(0.0f);
		TestEqual(TEXT("Canceled completion is claimable"), Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion), EInboxResult::Accepted);
		TestEqual(TEXT("Canceled request never ran"), Completion.State, ECompletionState::Canceled);
		TestEqual(TEXT("No lease granted after cancellation"), Pool->GetStats(Id).Active, 0);

		{
			TGuardValue ShortTimeout(Settings->DeferredClaimTimeoutSeconds, 0.01);
			TestEqual(TEXT("Enqueue a request to abandon"), Inbox->Submit(Epoch, Command, Ticket), EInboxResult::Accepted);
			Pool->Tick(0.0f);
			TestEqual(TEXT("Unclaimed completion owns its lease"), Pool->GetStats(Id).Active, 1);
			const double AfterClaimWindow = FPlatformTime::Seconds() + 0.02;
			while (FPlatformTime::Seconds() < AfterClaimWindow)
			{
				FPlatformProcess::SleepNoStats(0.002f);
			}
			Pool->Tick(0.0f);
			TestEqual(TEXT("Expired completion relinquishes the lease"), Pool->GetStats(Id).Active, 0);
			TestEqual(TEXT("The reclaimed actor is available again"), Pool->GetStats(Id).Free, 1);
			TestEqual(TEXT("Reclaimed completion cannot be claimed"),
				Inbox->Claim(Ticket, FPlatformTime::Seconds(), Completion), EInboxResult::InvalidTicket);
		}
		TestTrue(TEXT("Pool remains internally valid after the deferred workflow"), Pool->ValidatePool(Id));
	}
	FCommandTicket Ticket;
	TestEqual(TEXT("Endpoint outliving its world is closed"), Inbox->Submit(Epoch, Command, Ticket), EInboxResult::Closed);
	return true;
}

#endif
