#include "ActorPoolScheduling/PrewarmTickets.h"

#include <cstdlib>
#include <iostream>

using namespace ActorPool::Scheduling;

namespace
{
	void Check(bool Condition, int Line)
	{
		if (!Condition)
		{
			std::cerr << "Prewarm ticket test failed at line " << Line << '\n';
			std::abort();
		}
	}
#define CHECK(Condition) Check((Condition), __LINE__)

	void CoalescedRequestsRemainIndependent()
	{
		FPrewarmTickets Tickets(42, 4);
		const FPrewarmTicket Free = Tickets.Issue(1, 2, true, 10);
		const FPrewarmTicket Total = Tickets.Issue(1, 4, false, 11);
		const FPrewarmTicket OtherPool = Tickets.Issue(2, 1, true, 11);
		const FPrewarmTicket SmallFree = Tickets.Issue(1, 1, true, 11);
		CHECK(Free.IsSet() && Total.IsSet() && OtherPool.IsSet() && SmallFree.IsSet());
		CHECK(Free.Sequence < Total.Sequence && Total.Sequence < OtherPool.Sequence);

		const FPrewarmDemand Demand = Tickets.GetDemand(1);
		CHECK(Demand.HasPending() && Demand.FreeTarget == 2 && Demand.LiveTarget == 4);

		Tickets.Observe(1, 1, 3, true, 12);
		FPrewarmResult Result;
		CHECK(Tickets.Poll(Free, Result, true) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Running && Result.Created == 1);
		CHECK(Result.Remaining == 1 && Result.ElapsedFrames == 2);
		CHECK(Tickets.Poll(SmallFree, Result, true) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Completed && Result.Created == 1 && Result.ElapsedFrames == 1);
		CHECK(Tickets.GetDemand(1).FreeTarget == 2);

		Tickets.Observe(1, 1, 4, true, 13);
		CHECK(Tickets.Poll(Total, Result, true) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Completed && Result.Created == 2);
		CHECK(Result.Remaining == 0 && Result.ElapsedFrames == 2);
		CHECK(Tickets.GetDemand(1).LiveTarget == 0 && Tickets.GetDemand(1).FreeTarget == 2);

		Tickets.Observe(1, 2, 4, false, 14);
		CHECK(Tickets.Poll(Free, Result, true) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Completed && Result.Created == 2 && Result.ElapsedFrames == 4);
		CHECK(!Tickets.GetDemand(1).HasPending());

		CHECK(Tickets.Poll(OtherPool, Result) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Queued && Result.Created == 0);
	}

	void CancellationAndFailurePreservePartialResults()
	{
		FPrewarmTickets Tickets(7, 3);
		const FPrewarmTicket Before = Tickets.Issue(1, 3, true, 4);
		const FPrewarmTicket Partial = Tickets.Issue(1, 5, true, 5);
		const FPrewarmTicket Failed = Tickets.Issue(1, 7, false, 5);
		CHECK(Tickets.Cancel(Before, 5));
		CHECK(!Tickets.Cancel(Before, 8));

		Tickets.Observe(1, 1, 1, true, 7);
		CHECK(Tickets.Cancel(Partial, 9));
		Tickets.FailPool(1, 23, 10);
		CHECK(!Tickets.GetDemand(1).HasPending());

		FPrewarmResult Result;
		CHECK(Tickets.Poll(Before, Result) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Canceled && Result.Created == 0 && Result.ElapsedFrames == 1);
		CHECK(Tickets.Poll(Partial, Result) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Canceled && Result.Created == 1 && Result.Remaining == 4);
		CHECK(Result.ElapsedFrames == 4);
		CHECK(Tickets.Poll(Failed, Result) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Failed && Result.Error == 23 && Result.Created == 1);
		CHECK(Result.Remaining == 6 && Result.ElapsedFrames == 5);
	}

	void BoundedResultsRejectForeignAndStaleTickets()
	{
		FPrewarmTickets Tickets(9, 1);
		CHECK(!Tickets.Issue(0, 1, true, 1).IsSet() && !Tickets.Issue(1, 0, true, 1).IsSet());
		const FPrewarmTicket Old = Tickets.Issue(1, 1, true, 1);
		CHECK(Old.IsSet());
		CHECK(!Tickets.Issue(1, 1, true, 1).IsSet());

		FPrewarmResult Result;
		Result.Target = 77;
		CHECK(Tickets.Poll({ 10, Old.Sequence, Old.Index }, Result) == EPrewarmTicketResult::WrongWorld);
		CHECK(Result.Target == 77);
		CHECK(Tickets.Poll({ 9, Old.Sequence, Old.Index + 5 }, Result) == EPrewarmTicketResult::InvalidTicket);
		CHECK(Result.Target == 77);

		Tickets.Observe(1, 1, 1, false, 1);
		CHECK(!Tickets.Issue(1, 1, true, 1).IsSet());
		CHECK(Tickets.Poll(Old, Result, true) == EPrewarmTicketResult::Found && Result.Created == 0);
		const FPrewarmTicket Next = Tickets.Issue(1, 3, false, 2);
		CHECK(Next.Index == Old.Index && Next.Sequence > Old.Sequence);
		CHECK(Tickets.Poll(Old, Result) == EPrewarmTicketResult::InvalidTicket);
		CHECK(!Tickets.Cancel(Old, 2));

		Tickets.Close(8);
		CHECK(!Tickets.GetDemand(1).HasPending());
		CHECK(!Tickets.Issue(1, 1, true, 8).IsSet());
		CHECK(Tickets.Poll(Next, Result, true) == EPrewarmTicketResult::Found);
		CHECK(Result.State == EPrewarmTicketState::Canceled && Result.ElapsedFrames == 6);
		CHECK(Tickets.Poll(Next, Result) == EPrewarmTicketResult::InvalidTicket);
	}
} // namespace

int main()
{
	CoalescedRequestsRemainIndependent();
	CancellationAndFailurePreservePartialResults();
	BoundedResultsRejectForeignAndStaleTickets();
	std::cout << "Prewarm ticket tests passed\n";
}
