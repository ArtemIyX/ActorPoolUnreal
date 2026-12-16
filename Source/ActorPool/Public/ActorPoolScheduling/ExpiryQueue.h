#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace ActorPool::Scheduling
{
	enum class EClock : uint8_t { Game, Real };

	struct FTicket
	{
		uint32_t Pool = 0;
		uint32_t Slot = 0;
		uint64_t Generation = 0;

		friend bool operator==(const FTicket&, const FTicket&) = default;
	};

	class FExpiryQueue
	{
	public:
		explicit FExpiryQueue(uint32_t Capacity)
			: Entries(Capacity), Index(static_cast<size_t>(Capacity) * 2 + 1, None)
		{
			Free.reserve(Capacity);
			for (size_t Entry = Capacity; Entry > 0; --Entry)
			{
				Free.push_back(Entry - 1);
			}
			for (auto& Heap : Heaps)
			{
				Heap.reserve(Capacity);
			}
		}

		bool Set(FTicket Ticket, EClock Clock, double Deadline)
		{
			if (Ticket.Pool == 0 || Ticket.Generation == 0 || !IsClockValid(Clock) || !std::isfinite(Deadline))
			{
				return false;
			}

			const size_t Bucket = Find(Ticket);
			size_t Entry = Index[Bucket];
			if (Entry != None)
			{
				auto& Existing = Entries[Entry];
				if (Ticket.Generation < Existing.Ticket.Generation)
				{
					return false;
				}
				if (Ticket == Existing.Ticket && Clock == Existing.Clock)
				{
					Existing.Deadline = Deadline;
					Fix(Clock, Existing.Position);
					return true;
				}
				if (Ticket != Existing.Ticket && Sequence == std::numeric_limits<uint64_t>::max())
				{
					return false;
				}

				EraseHeap(Existing.Clock, Existing.Position);
				if (Ticket != Existing.Ticket)
				{
					Existing.Sequence = ++Sequence;
				}
				Existing.Ticket = Ticket;
				Existing.Clock = Clock;
				Existing.Deadline = Deadline;
			}
			else
			{
				if (Free.empty() || Sequence == std::numeric_limits<uint64_t>::max())
				{
					return false;
				}
				Entry = Free.back();
				Free.pop_back();
				Index[Bucket] = Entry;
				Entries[Entry] = {Ticket, Deadline, ++Sequence, Clock, 0};
			}

			auto& Heap = GetHeap(Clock);
			Entries[Entry].Position = Heap.size();
			Heap.push_back(Entry);
			Fix(Clock, Heap.size() - 1);
			return true;
		}

		bool Remove(FTicket Ticket)
		{
			const size_t Bucket = Find(Ticket);
			const size_t Entry = Index[Bucket];
			if (Entry == None || Entries[Entry].Ticket != Ticket)
			{
				return false;
			}

			EraseHeap(Entries[Entry].Clock, Entries[Entry].Position);
			EraseIndex(Bucket);
			Free.push_back(Entry);
			return true;
		}

		bool PeekDue(EClock Clock, double Now, FTicket& Out) const
		{
			if (!IsClockValid(Clock) || !std::isfinite(Now))
			{
				return false;
			}
			const auto& Heap = Heaps[static_cast<size_t>(Clock)];
			if (Heap.empty() || Entries[Heap.front()].Deadline > Now)
			{
				return false;
			}
			Out = Entries[Heap.front()].Ticket;
			return true;
		}

		bool PopDue(EClock Clock, double Now, FTicket& Out)
		{
			return PeekDue(Clock, Now, Out) && Remove(Out);
		}

		size_t CountDue(uint32_t Pool, double GameNow, double RealNow) const
	{
		return CountDueInHeap(Pool, Heaps[static_cast<size_t>(EClock::Game)], GameNow, 0) +
			CountDueInHeap(Pool, Heaps[static_cast<size_t>(EClock::Real)], RealNow, 0);
	}

	size_t Count() const
		{
			return Entries.size() - Free.size();
		}

	private:
		static constexpr size_t None = std::numeric_limits<size_t>::max();

		struct FEntry
		{
			FTicket Ticket;
			double Deadline = 0.0;
			uint64_t Sequence = 0;
			EClock Clock = EClock::Game;
			size_t Position = 0;
		};

		size_t CountDueInHeap(uint32_t Pool, const std::vector<size_t>& Heap, double Now, size_t Position) const
	{
		if (Position >= Heap.size() || Entries[Heap[Position]].Deadline > Now)
		{
			return 0;
		}
		const size_t Left = Position * 2 + 1;
		return static_cast<size_t>(Entries[Heap[Position]].Ticket.Pool == Pool) +
			CountDueInHeap(Pool, Heap, Now, Left) + CountDueInHeap(Pool, Heap, Now, Left + 1);
	}

	static bool IsClockValid(EClock Clock)
		{
			return Clock == EClock::Game || Clock == EClock::Real;
		}

		size_t Home(FTicket Ticket) const
		{
			uint64_t Key = (static_cast<uint64_t>(Ticket.Pool) << 32) | Ticket.Slot;
			Key = (Key ^ (Key >> 30)) * 0xbf58476d1ce4e5b9ull;
			Key = (Key ^ (Key >> 27)) * 0x94d049bb133111ebull;
			return static_cast<size_t>((Key ^ (Key >> 31)) % Index.size());
		}

		size_t Next(size_t Bucket) const
		{
			return Bucket + 1 == Index.size() ? 0 : Bucket + 1;
		}

		size_t Distance(size_t From, size_t To) const
		{
			return To >= From ? To - From : Index.size() - From + To;
		}

		size_t Find(FTicket Ticket) const
		{
			size_t Bucket = Home(Ticket);
			while (Index[Bucket] != None)
			{
				const auto& Key = Entries[Index[Bucket]].Ticket;
				if (Key.Pool == Ticket.Pool && Key.Slot == Ticket.Slot)
				{
					break;
				}
				Bucket = Next(Bucket);
			}
			return Bucket;
		}

		void EraseIndex(size_t Hole)
		{
			// Shift the probe chain back without accumulating tombstones during churn.
			for (size_t Bucket = Next(Hole); Index[Bucket] != None; Bucket = Next(Bucket))
			{
				const size_t Origin = Home(Entries[Index[Bucket]].Ticket);
				if (Distance(Origin, Hole) < Distance(Origin, Bucket))
				{
					Index[Hole] = Index[Bucket];
					Hole = Bucket;
				}
			}
			Index[Hole] = None;
		}

		std::vector<size_t>& GetHeap(EClock Clock)
		{
			return Heaps[static_cast<size_t>(Clock)];
		}

		bool Before(size_t Left, size_t Right) const
		{
			const auto& A = Entries[Left];
			const auto& B = Entries[Right];
			return A.Deadline < B.Deadline || (A.Deadline == B.Deadline && A.Sequence < B.Sequence);
		}

		void Swap(std::vector<size_t>& Heap, size_t A, size_t B)
		{
			const size_t Entry = Heap[A];
			Heap[A] = Heap[B];
			Heap[B] = Entry;
			Entries[Heap[A]].Position = A;
			Entries[Heap[B]].Position = B;
		}

		void Fix(EClock Clock, size_t Position)
		{
			auto& Heap = GetHeap(Clock);
			while (Position > 0)
			{
				const size_t Parent = (Position - 1) / 2;
				if (!Before(Heap[Position], Heap[Parent]))
				{
					break;
				}
				Swap(Heap, Position, Parent);
				Position = Parent;
			}
			while (Position < Heap.size() / 2)
			{
				size_t Child = Position * 2 + 1;
				if (Child + 1 < Heap.size() && Before(Heap[Child + 1], Heap[Child]))
				{
					++Child;
				}
				if (!Before(Heap[Child], Heap[Position]))
				{
					break;
				}
				Swap(Heap, Position, Child);
				Position = Child;
			}
		}

		void EraseHeap(EClock Clock, size_t Position)
		{
			auto& Heap = GetHeap(Clock);
			const size_t Last = Heap.back();
			Heap.pop_back();
			if (Position < Heap.size())
			{
				Heap[Position] = Last;
				Entries[Last].Position = Position;
				Fix(Clock, Position);
			}
		}

		std::vector<FEntry> Entries;
		std::vector<size_t> Index;
		std::vector<size_t> Free;
		std::vector<size_t> Heaps[2];
		uint64_t Sequence = 0;
	};
}
