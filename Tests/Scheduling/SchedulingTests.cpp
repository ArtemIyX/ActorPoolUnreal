#include "ActorPoolScheduling/CommandInbox.h"
#include "ActorPoolScheduling/ExpiryQueue.h"
#include "ActorPoolScheduling/FairReadyQueue.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>

using namespace ActorPool::Scheduling;

namespace
{
	void Check(bool Condition, int Line)
	{
		if (!Condition)
		{
			std::cerr << "Scheduling test failed at line " << Line << '\n';
			std::abort();
		}
	}

#define CHECK(Condition) Check((Condition), __LINE__)

	void ExpiryModel()
	{
		FExpiryQueue Queue(2);
		FExpiryQueue Empty(0);
		const FTicket A{ 1, 0, 1 };
		const FTicket B{ 1, 1, 2 };
		const FTicket C{ 1, 0, 3 };
		FTicket Out;
		CHECK(!Empty.Set(A, EClock::Game, 0));
		CHECK(Queue.Set(A, EClock::Game, 4));
		CHECK(Queue.Set(B, EClock::Game, 4));
		CHECK(!Queue.Set({ 2, 0, 1 }, EClock::Game, 1));
		CHECK(Queue.PeekDue(EClock::Game, 4, Out) && Out == A);
		CHECK(Queue.Set(A, EClock::Real, 40));
		CHECK(Queue.Set(A, EClock::Game, 4));
		CHECK(Queue.PopDue(EClock::Game, 4, Out) && Out == A);
		CHECK(!Queue.Remove(A));
		CHECK(Queue.Set(A, EClock::Game, 10));
		CHECK(Queue.Set(C, EClock::Real, 3));
		CHECK(Queue.CountDue(1, 4, 3) == 2);
		CHECK(Queue.CountDue(1, 4, 2) == 1);
		CHECK(Queue.CountDue(2, 4, 3) == 0);
		CHECK(!Queue.Remove(A));
		CHECK(!Queue.Set(A, EClock::Game, 1));
		CHECK(Queue.PopDue(EClock::Game, 4, Out) && Out == B);
		CHECK(!Queue.PeekDue(EClock::Real, 2, Out));
		CHECK(Queue.PopDue(EClock::Real, 3, Out) && Out == C);
		CHECK(Queue.Count() == 0);

		FExpiryQueue Churn(32);
		for (uint32_t Round = 0; Round < 1024; ++Round)
		{
			for (uint32_t Id = 0; Id < 32; ++Id)
			{
				CHECK(Churn.Set({ Round + 1, Id, 1 }, EClock::Game, Id));
			}
			for (uint32_t Id = 0; Id < 32; Id += 2)
			{
				CHECK(Churn.Remove({ Round + 1, Id, 1 }));
			}
			for (uint32_t Id = 1; Id < 32; Id += 2)
			{
				CHECK(Churn.PopDue(EClock::Game, 31, Out));
				CHECK(Out.Pool == Round + 1 && Out.Slot == Id);
			}
			CHECK(Churn.Count() == 0);
		}
	}

	void ReadyFairness()
	{
		FFairReadyQueue Queue(5);
		FReadyWork Work;
		CHECK(Queue.SetDemand(1, EWork::Grow, 1000, EPriority::High));
		CHECK(Queue.SetDemand(1, EWork::Grow, 1000, EPriority::High));
		CHECK(Queue.SetDemand(2, EWork::Grow, 9, EPriority::High));
		CHECK(Queue.SetDemand(3, EWork::Trim, 1, EPriority::Low));
		CHECK(Queue.Count() == 3);
		CHECK(Queue.Pop(Work) && Work.Pool == 1);
		CHECK(Queue.Complete(Work, false));
		CHECK(!Queue.Complete(Work, true));
		CHECK(Queue.Pop(Work) && Work.Pool == 2);
		CHECK(Queue.SetDemand(2, EWork::Grow, 2, EPriority::Low));
		CHECK(Queue.Complete(Work, true));
		CHECK(Queue.Pop(Work) && Work.Pool == 3);
		CHECK(Queue.Complete(Work, true));
		CHECK(Queue.Pop(Work) && Work.Pool == 1);
		CHECK(Queue.SetDemand(1, EWork::Grow, 0));
		CHECK(Queue.Complete(Work, false));
		CHECK(Queue.Pop(Work) && Work.Pool == 2 && Work.Demand == 2);
		CHECK(Queue.Complete(Work, true));
		CHECK(Queue.SetDemand(2, EWork::Grow, 0));
		CHECK(!Queue.Pop(Work) && Queue.Count() == 0);
	}

	void InboxOwnership()
	{
		const FTicket Lease{ 2, 3, 5 };
		FCommandInbox Inbox(7, 2);
		FCommand Message;
		FCommandTicket A, B, Ticket;
		FCompletion Completion;
		bool Canceled = false;
		CHECK(Inbox.Submit(6, Message, A) == EInboxResult::InvalidTicket);
		CHECK(Inbox.Submit(7, Message, A) == EInboxResult::Accepted);
		CHECK(Inbox.Submit(7, Message, B) == EInboxResult::Accepted);
		CHECK(Inbox.Submit(7, Message, Ticket) == EInboxResult::Full);
		CHECK(Inbox.Cancel(A) == EInboxResult::Accepted);
		CHECK(Inbox.Take(3, Ticket, Message, Canceled) && Ticket == A && Canceled);
		CHECK(Inbox.Claim(A, 2, Completion) == EInboxResult::Accepted);
		CHECK(Completion.State == ECompletionState::Canceled);
		CHECK(Inbox.Take(3, Ticket, Message, Canceled) && Ticket == B && !Canceled);
		CHECK(Inbox.Cancel(B) == EInboxResult::TooLate);
		CHECK(Inbox.Complete(B, { ECompletionState::Completed, Lease, 0 }, 6) == EInboxResult::Accepted);
		CHECK(Inbox.Claim(B, 6, Completion) == EInboxResult::TooLate);
		CHECK(Inbox.ReclaimOne(6, 2, Completion) && Completion.OwnedLease == Lease);
		CHECK(!Inbox.ReclaimOne(6, 2, Completion));
		CHECK(Inbox.Submit(7, Message, A) == EInboxResult::Accepted);
		CHECK(Inbox.Take(8, Ticket, Message, Canceled) && Ticket == A && !Canceled);
		CHECK(Inbox.Complete(A, { ECompletionState::Completed, Lease, 0 }, 12) == EInboxResult::Accepted);
		CHECK(Inbox.Claim(A, 9, Completion) == EInboxResult::Accepted && Completion.OwnedLease == Lease);
		CHECK(Inbox.Claim(A, 9, Completion) == EInboxResult::InvalidTicket);
		CHECK(Inbox.Submit(7, Message, A) == EInboxResult::Accepted);
		CHECK(Inbox.Submit(7, Message, B) == EInboxResult::Accepted);
		CHECK(Inbox.Take(11, Ticket, Message, Canceled) && Ticket == A && !Canceled);
		CHECK(Inbox.Complete(A, { ECompletionState::Completed, Lease, 0 }, 17) == EInboxResult::Accepted);
		Inbox.Close(10);
		CHECK(Inbox.Submit(7, Message, Ticket) == EInboxResult::Closed);
		CHECK(Inbox.RejectedSubmissions() == 3);
		CHECK(Inbox.Claim(B, 10, Completion) == EInboxResult::Accepted && Completion.State == ECompletionState::Canceled);
		CHECK(Inbox.Claim(A, 10, Completion) == EInboxResult::TooLate);
		CHECK(Inbox.ReclaimOne(10, 2, Completion) && Completion.OwnedLease == Lease);

		FCommandInbox Running(7, 1);
		CHECK(Running.Submit(7, Message, A) == EInboxResult::Accepted);
		CHECK(Running.Take(11, Ticket, Message, Canceled) && Ticket == A && !Canceled);
		Running.Close(10);
		CHECK(Running.Complete(A, { ECompletionState::Completed, Lease, 0 }, 17) == EInboxResult::Closed);
		CHECK(Running.Claim(A, 10, Completion) == EInboxResult::Accepted);
		CHECK(Completion.State == ECompletionState::Canceled && Completion.OwnedLease.Generation == 0);
	}

	void InboxConcurrentClose()
	{
		constexpr uint32_t Producers = 8;
		FCommandInbox Inbox(1, Producers);
		std::atomic<uint32_t> BeforeClose{ 0 };
		std::atomic<bool> RaceStart{ false };
		std::vector<std::thread> Threads;
		for (uint32_t Id = 0; Id < Producers; ++Id)
		{
			Threads.emplace_back([&]() {
				FCommandTicket Ticket;
				FCompletion Completion;
				CHECK(Inbox.Submit(1, {}, Ticket) == EInboxResult::Accepted);
				++BeforeClose;
				while (!RaceStart.load())
				{
					std::this_thread::yield();
				}
				FCommandTicket Racing;
				const auto Result = Inbox.Submit(1, {}, Racing);
				CHECK(Result == EInboxResult::Closed || Result == EInboxResult::Full);
				for (auto Status = Inbox.Claim(Ticket, 0, Completion); Status == EInboxResult::NotReady;
					Status = Inbox.Claim(Ticket, 0, Completion))
				{
					std::this_thread::yield();
				}
				CHECK(Completion.State == ECompletionState::Canceled);
			});
		}
		while (BeforeClose.load() < Producers)
		{
			std::this_thread::yield();
		}
		RaceStart.store(true);
		Inbox.Close(0);
		for (auto& Thread : Threads)
		{
			Thread.join();
		}
		CHECK(Inbox.PendingCount() == 0);
	}

#undef CHECK
} // namespace

int main()
{
	ExpiryModel();
	ReadyFairness();
	InboxOwnership();
	InboxConcurrentClose();
	std::cout << "ActorPool scheduling tests passed\n";
}
