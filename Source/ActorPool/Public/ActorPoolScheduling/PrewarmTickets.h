#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace ActorPool::Scheduling
{
	enum class EPrewarmTicketState : uint8_t { Queued, Running, Completed, Failed, Canceled };
	enum class EPrewarmTicketResult : uint8_t { Found, InvalidTicket, WrongWorld };

	struct FPrewarmTicket
	{
		uint64_t WorldEpoch = 0;
		uint64_t Sequence = 0;
		uint32_t Index = std::numeric_limits<uint32_t>::max();

		[[nodiscard]] bool IsSet() const
		{
			return WorldEpoch != 0 && Sequence != 0 && Index != std::numeric_limits<uint32_t>::max();
		}
		friend bool operator==(const FPrewarmTicket&, const FPrewarmTicket&) = default;
	};

	struct FPrewarmResult
	{
		uint32_t Pool = 0;
		uint32_t Target = 0;
		uint32_t Created = 0;
		uint32_t Remaining = 0;
		uint64_t ElapsedFrames = 0;
		EPrewarmTicketState State = EPrewarmTicketState::Queued;
		uint8_t Error = 0;
		bool bTargetFree = true;

		[[nodiscard]] bool IsTerminal() const
		{
			return State != EPrewarmTicketState::Queued && State != EPrewarmTicketState::Running;
		}
	};

	struct FPrewarmDemand
	{
		uint32_t FreeTarget = 0;
		uint32_t LiveTarget = 0;

		[[nodiscard]] bool HasPending() const { return FreeTarget != 0 || LiveTarget != 0; }
	};

	// Game-thread only. Each slot belongs to a request until its terminal result is consumed.
	class FPrewarmTickets
	{
	public:
		FPrewarmTickets(uint64_t InWorldEpoch, uint32_t Capacity) : WorldEpoch(InWorldEpoch), Entries(Capacity)
		{
			FreeIndices.reserve(Capacity);
			for (uint32_t Index = Capacity; Index > 0; --Index)
			{
				FreeIndices.push_back(Index - 1);
			}
		}

		[[nodiscard]] FPrewarmTicket Issue(uint32_t Pool, uint32_t Target, bool bTargetFree, uint64_t Frame)
		{
			if (bClosed || WorldEpoch == 0 || Pool == 0 || Target == 0 || FreeIndices.empty() ||
				LastSequence == std::numeric_limits<uint64_t>::max())
			{
				return {};
			}
			const uint32_t Index = FreeIndices.back();
			FreeIndices.pop_back();
			FEntry& Entry = Entries[Index];
			Entry.Sequence = ++LastSequence;
			Entry.StartedFrame = Frame;
			Entry.Result = {};
			Entry.Result.Pool = Pool;
			Entry.Result.Target = Target;
			Entry.Result.Remaining = Target;
			Entry.Result.bTargetFree = bTargetFree;
			return {WorldEpoch, Entry.Sequence, Index};
		}

		// On failure leave the output untouched. A pending observation never consumes a ticket.
		EPrewarmTicketResult Poll(FPrewarmTicket Ticket, FPrewarmResult& Out, bool bConsumeTerminal = false)
		{
			if (Ticket.IsSet() && Ticket.WorldEpoch != WorldEpoch)
			{
				return EPrewarmTicketResult::WrongWorld;
			}
			FEntry* Entry = Find(Ticket);
			if (!Entry)
			{
				return EPrewarmTicketResult::InvalidTicket;
			}
			Out = Entry->Result;
			if (bConsumeTerminal && Out.IsTerminal())
			{
				*Entry = {};
				FreeIndices.push_back(Ticket.Index);
			}
			return EPrewarmTicketResult::Found;
		}

		bool Cancel(FPrewarmTicket Ticket, uint64_t Frame)
		{
			FEntry* Entry = Find(Ticket);
			if (!Entry || Entry->Result.IsTerminal())
			{
				return false;
			}
			Finish(*Entry, EPrewarmTicketState::Canceled, 0, Frame);
			return true;
		}

		// Call with the current counts after recording at most one successful scheduler-created actor.
		// Coalesced tickets each observe that physical creation while they are pending.
		void Observe(uint32_t Pool, uint32_t Free, uint32_t Live, bool bCreated, uint64_t Frame)
		{
			ForEachPending(Pool, [&](FEntry& Entry)
			{
				FPrewarmResult& Result = Entry.Result;
				if (bCreated)
				{
					Result.State = EPrewarmTicketState::Running;
					if (Result.Created < std::numeric_limits<uint32_t>::max())
					{
						++Result.Created;
					}
				}
				const uint32_t Current = Result.bTargetFree ? Free : Live;
				Result.Remaining = Current < Result.Target ? Result.Target - Current : 0;
				UpdateElapsed(Entry, Frame);
				if (Result.Remaining == 0)
				{
					Finish(Entry, EPrewarmTicketState::Completed, 0, Frame);
				}
			});
		}

		void FailPool(uint32_t Pool, uint8_t Error, uint64_t Frame)
		{
			ForEachPending(Pool, [&](FEntry& Entry) { Finish(Entry, EPrewarmTicketState::Failed, Error, Frame); });
		}

		void FailAboveCapacity(uint32_t Pool, uint32_t Capacity, uint8_t Error, uint64_t Frame)
	{
		ForEachPending(Pool, [&](FEntry& Entry)
		{
			if (Entry.Result.Target > Capacity)
			{
				Finish(Entry, EPrewarmTicketState::Failed, Error, Frame);
			}
		});
	}

	void CancelPool(uint32_t Pool, uint64_t Frame)
		{
			ForEachPending(Pool, [&](FEntry& Entry) { Finish(Entry, EPrewarmTicketState::Canceled, 0, Frame); });
		}

		[[nodiscard]] FPrewarmDemand GetDemand(uint32_t Pool) const
		{
			FPrewarmDemand Demand;
			ForEachPending(Pool, [&](const FEntry& Entry)
			{
				const FPrewarmResult& Result = Entry.Result;
				uint32_t& Target = Result.bTargetFree ? Demand.FreeTarget : Demand.LiveTarget;
				Target = std::max(Target, Result.Target);
			});
			return Demand;
		}

		void Close(uint64_t Frame)
		{
			bClosed = true;
			for (FEntry& Entry : Entries)
			{
				if (Entry.Sequence != 0 && !Entry.Result.IsTerminal())
				{
					Finish(Entry, EPrewarmTicketState::Canceled, 0, Frame);
				}
			}
		}

	private:
		struct FEntry
		{
			uint64_t Sequence = 0;
			uint64_t StartedFrame = 0;
			FPrewarmResult Result;
		};

		FEntry* Find(FPrewarmTicket Ticket)
		{
			if (!Ticket.IsSet() || Ticket.WorldEpoch != WorldEpoch || Ticket.Index >= Entries.size())
			{
				return nullptr;
			}
			FEntry& Entry = Entries[Ticket.Index];
			return Entry.Sequence == Ticket.Sequence ? &Entry : nullptr;
		}

		template <typename F>
		void ForEachPending(uint32_t Pool, F&& Visitor)
		{
			for (FEntry& Entry : Entries)
			{
				if (Entry.Sequence != 0 && Entry.Result.Pool == Pool && !Entry.Result.IsTerminal())
				{
					Visitor(Entry);
				}
			}
		}

		template <typename F>
		void ForEachPending(uint32_t Pool, F&& Visitor) const
		{
			for (const FEntry& Entry : Entries)
			{
				if (Entry.Sequence != 0 && Entry.Result.Pool == Pool && !Entry.Result.IsTerminal())
				{
					Visitor(Entry);
				}
			}
		}

		static void UpdateElapsed(FEntry& Entry, uint64_t Frame)
		{
			if (Frame >= Entry.StartedFrame)
			{
				Entry.Result.ElapsedFrames = std::max(Entry.Result.ElapsedFrames, Frame - Entry.StartedFrame);
			}
		}

		static void Finish(FEntry& Entry, EPrewarmTicketState State, uint8_t Error, uint64_t Frame)
		{
			Entry.Result.State = State;
			Entry.Result.Error = Error;
			UpdateElapsed(Entry, Frame);
		}

		const uint64_t WorldEpoch;
		uint64_t LastSequence = 0;
		bool bClosed = false;
		std::vector<FEntry> Entries;
		std::vector<uint32_t> FreeIndices;
	};
}
