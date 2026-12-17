#pragma once

#include "ExpiryQueue.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <vector>

namespace ActorPool::Scheduling
{
	enum class ECommandKind : uint8_t { Acquire, Release };
	enum class EInboxResult : uint8_t { Accepted, Full, Closed, InvalidTicket, TooLate, NotReady, Exhausted };
	enum class ECompletionState : uint8_t { Completed, Canceled };

	struct FCommandTicket
	{
		uint64_t Epoch = 0;
		uint64_t Request = 0;
		uint32_t Cell = 0;

		friend bool operator==(const FCommandTicket&, const FCommandTicket&) = default;
	};

	struct FCommand
	{
		ECommandKind Kind = ECommandKind::Acquire;
		FTicket Target;
		std::array<double, 3> Location{};
		std::array<double, 4> Rotation{0.0, 0.0, 0.0, 1.0};
		std::array<double, 3> Scale{1.0, 1.0, 1.0};
		double Lifetime = -1.0;
		int32_t Priority = 0;
	};

	struct FCompletion
	{
		ECompletionState State = ECompletionState::Completed;
		FTicket OwnedLease;
		uint8_t ResultCode = 0;
	};

	// Share the endpoint itself across threads. Consumers hold no world reference through this type.
	class FCommandInbox
	{
	public:
		FCommandInbox(uint64_t InEpoch, uint32_t Capacity)
			: Cells(Capacity), Ring(Capacity), Epoch(InEpoch)
		{
			Free.reserve(Capacity);
			for (uint32_t Cell = Capacity; Cell > 0; --Cell)
			{
				Free.push_back(Cell - 1);
			}
		}

		EInboxResult Submit(uint64_t WorldEpoch, const FCommand& Command, FCommandTicket& Out)
		{
			std::lock_guard Lock(Mutex);
			if (WorldEpoch == 0 || WorldEpoch != Epoch)
			{
				return RejectSubmission(EInboxResult::InvalidTicket);
			}
			if (Closed)
			{
				return RejectSubmission(EInboxResult::Closed);
			}
			if (NextRequest == 0)
			{
				return RejectSubmission(EInboxResult::Exhausted);
			}
			if (Free.empty())
			{
				return RejectSubmission(EInboxResult::Full);
			}

			const uint32_t Id = Free.back();
			Free.pop_back();
			auto& Cell = Cells[Id];
			Cell = {};
			Cell.State = ECell::Queued;
			Cell.Ticket = {Epoch, NextRequest++, Id};
			Cell.Command = Command;
			Ring[Tail] = Id;
			Tail = (Tail + 1) % Ring.size();
			++Pending;
			Out = Cell.Ticket;
			return EInboxResult::Accepted;
		}

		EInboxResult Cancel(FCommandTicket Ticket)
		{
			std::lock_guard Lock(Mutex);
			auto* Cell = Find(Ticket);
			if (!Cell)
			{
				return EInboxResult::InvalidTicket;
			}
			if (Cell->State != ECell::Queued)
			{
				return EInboxResult::TooLate;
			}
			Cell->State = ECell::CancelPending;
			return EInboxResult::Accepted;
		}

		// Pump at most one command. A canceled command consumes one pump slot and never runs.
		bool Take(double CancelClaimDeadline, FCommandTicket& Ticket, FCommand& Command, bool& Canceled)
		{
			std::lock_guard Lock(Mutex);
			if (Pending == 0 || Closed || !std::isfinite(CancelClaimDeadline))
			{
				return false;
			}

			auto& Cell = Pop();
			Ticket = Cell.Ticket;
			Canceled = Cell.State == ECell::CancelPending;
			if (Canceled)
			{
				Command = {};
				CancelComplete(Cell, CancelClaimDeadline);
			}
			else
			{
				Cell.State = ECell::Running;
				Command = Cell.Command;
			}
			return true;
		}

		// A nonaccepted completion leaves ownership of OwnedLease with the caller.
		EInboxResult Complete(FCommandTicket Ticket, FCompletion Result, double ClaimDeadline)
		{
			std::lock_guard Lock(Mutex);
			auto* Cell = Find(Ticket);
			if (!Cell || !std::isfinite(ClaimDeadline))
			{
				return EInboxResult::InvalidTicket;
			}
			if (Closed)
			{
				return EInboxResult::Closed;
			}
			if (Cell->State != ECell::Running)
			{
				return EInboxResult::TooLate;
			}

			Cell->Completion = Result;
			Cell->Deadline = ClaimDeadline;
			Cell->State = ECell::Ready;
			++Ready;
			return EInboxResult::Accepted;
		}

		EInboxResult Claim(FCommandTicket Ticket, double Now, FCompletion& Out)
		{
			std::lock_guard Lock(Mutex);
			auto* Cell = Find(Ticket);
			if (!Cell || !std::isfinite(Now))
			{
				return EInboxResult::InvalidTicket;
			}
			if (Cell->State != ECell::Ready)
			{
				return EInboxResult::NotReady;
			}
			if (Cell->Completion.State != ECompletionState::Canceled && (Closed || Now >= Cell->Deadline))
			{
				return EInboxResult::TooLate;
			}

			Out = Cell->Completion;
			ReturnCell(*Cell);
			return EInboxResult::Accepted;
		}

		// Pump in bounded slices. The caller releases returned leases outside the inbox lock.
		bool ReclaimOne(double Now, uint32_t ExaminedLimit, FCompletion& Out)
		{
			std::lock_guard Lock(Mutex);
			if (Ready == 0 || !std::isfinite(Now))
			{
				return false;
			}
			for (size_t Examined = 0; Examined < ExaminedLimit && Examined < Cells.size(); ++Examined)
			{
				auto& Cell = Cells[Sweep];
				Sweep = (Sweep + 1) % Cells.size();
				if (Cell.State == ECell::Ready && Now >= Cell.Deadline)
				{
					Out = Cell.Completion;
					ReturnCell(Cell);
					return true;
				}
			}
			return false;
		}

		void Close(double Now)
		{
			std::lock_guard Lock(Mutex);
			if (Closed)
			{
				return;
			}
			Closed = true;
			while (Pending > 0)
			{
				CancelComplete(Pop(), Now);
			}
			for (auto& Cell : Cells)
			{
				if (Cell.State == ECell::Running)
				{
					CancelComplete(Cell, Now);
				}
				else if (Cell.State == ECell::Ready && Cell.Completion.OwnedLease.Generation != 0)
				{
					Cell.Deadline = Now;
				}
			}
		}

		bool HasWork() const
	{
		std::lock_guard Lock(Mutex);
		return Pending > 0 || Ready > 0;
	}

	size_t PendingCount() const
		{
			std::lock_guard Lock(Mutex);
			return Pending;
		}

		int64_t RejectedSubmissions() const
		{
			std::lock_guard Lock(Mutex);
			return Rejected;
		}

	private:
		EInboxResult RejectSubmission(EInboxResult Reason)
		{
			if (Rejected < std::numeric_limits<int64_t>::max())
			{
				++Rejected;
			}
			return Reason;
		}

		enum class ECell : uint8_t { Free, Queued, CancelPending, Running, Ready };

		struct FCell
		{
			FCommandTicket Ticket;
			FCommand Command;
			FCompletion Completion;
			double Deadline = 0.0;
			ECell State = ECell::Free;
		};

		FCell* Find(FCommandTicket Ticket)
		{
			if (Ticket.Epoch != Epoch || Ticket.Request == 0 || Ticket.Cell >= Cells.size())
			{
				return nullptr;
			}
			auto& Cell = Cells[Ticket.Cell];
			return Cell.State != ECell::Free && Cell.Ticket == Ticket ? &Cell : nullptr;
		}

		FCell& Pop()
		{
			auto& Cell = Cells[Ring[Head]];
			Head = (Head + 1) % Ring.size();
			--Pending;
			return Cell;
		}

		void CancelComplete(FCell& Cell, double Deadline)
		{
			Cell.Completion = {ECompletionState::Canceled, {}, 0};
			Cell.Deadline = Deadline;
			Cell.State = ECell::Ready;
			++Ready;
		}

		void ReturnCell(FCell& Cell)
		{
			Free.push_back(Cell.Ticket.Cell);
			Cell.State = ECell::Free;
			--Ready;
		}

		mutable std::mutex Mutex;
		std::vector<FCell> Cells;
		std::vector<uint32_t> Ring;
		std::vector<uint32_t> Free;
		uint64_t Epoch;
		uint64_t NextRequest = 1;
		size_t Head = 0;
		size_t Tail = 0;
		size_t Pending = 0;
		int64_t Rejected = 0;
		size_t Ready = 0;
		size_t Sweep = 0;
		bool Closed = false;
	};
}
