// Copyright (c) 2025 Artem Podorozhko. Licensed under MIT.
#include "ActorPoolCore/RecycleIndex.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <random>

namespace
{
	std::size_t Allocations = 0;
	unsigned int Step = 0;

	void Require(bool Condition, const char* Expression, int Line)
	{
		if (!Condition)
		{
			std::fprintf(stderr, "Line %d, step %u: %s\n", Line, Step, Expression);
			std::abort();
		}
	}

#define REQUIRE(Expression) Require((Expression), #Expression, __LINE__)
} // namespace

void* operator new(std::size_t Size)
{
	if (void* Memory = std::malloc(Size == 0 ? 1 : Size))
	{
		++Allocations;
		return Memory;
	}
	throw std::bad_alloc();
}

void operator delete(void* Memory) noexcept
{
	std::free(Memory);
}

void operator delete(void* Memory, std::size_t) noexcept
{
	std::free(Memory);
}

namespace
{
	using namespace ActorPool::Core;

	void TestOldest()
	{
		FRecycleIndex Index(ERecycleOrder::Oldest);
		REQUIRE(Index.Reserve(4));
		REQUIRE(Index.Peek() == FLease{});
		REQUIRE(!Index.Insert({ InvalidSlot, 1 }, 0));
		REQUIRE(!Index.Insert({ 0, 0 }, 0));

		const FLease First{ 2, 1 };
		const FLease Middle{ 0, 2 };
		const FLease Last{ 3, 3 };
		const FLease Reacquired{ 2, 4 };
		REQUIRE(Index.Insert(First, 10));
		REQUIRE(Index.Insert(Middle, -10));
		REQUIRE(Index.Insert(Last, 1));
		REQUIRE(!Index.Insert(Reacquired, 0));
		REQUIRE(Index.Peek() == First);
		REQUIRE(Index.Remove(Middle));
		REQUIRE(Index.Remove(First));
		REQUIRE(Index.Peek() == Last);
		REQUIRE(Index.Insert(Reacquired, 100));
		REQUIRE(!Index.Remove(First));
		REQUIRE(Index.Remove(Reacquired));
		REQUIRE(Index.Remove(Last));
		REQUIRE(Index.Num() == 0);
		REQUIRE(Index.Insert(First, 0));
		REQUIRE(Index.Peek() == First);
	}

	void TestLowestPriority()
	{
		FRecycleIndex Index(ERecycleOrder::LowestPriority);
		REQUIRE(Index.Reserve(4));
		const FLease First{ 2, 1 };
		const FLease Second{ 3, 2 };
		const FLease Third{ 0, 3 };
		REQUIRE(Index.Insert(First, 0));
		REQUIRE(Index.Insert(Second, 0));
		REQUIRE(Index.Insert(Third, -10));
		REQUIRE(Index.Peek() == Third);
		REQUIRE(Index.SetPriority(Third, 0));
		REQUIRE(Index.Peek() == First);
		REQUIRE(Index.SetPriority(Second, -1));
		REQUIRE(Index.Peek() == Second);
		REQUIRE(Index.SetPriority(Second, 0));
		REQUIRE(Index.Peek() == First);
		REQUIRE(Index.Remove(First));
		REQUIRE(Index.Peek() == Second);
		REQUIRE(Index.Reserve(7));
		REQUIRE(Index.Peek() == Second);
		REQUIRE(Index.Remove(Second));
		REQUIRE(Index.Peek() == Third);
		REQUIRE(Index.Remove(Third));
		REQUIRE(Index.Peek() == FLease{});
	}

	void TestModel(ERecycleOrder Order)
	{
		constexpr FSlotIndex Slots = 41;
		struct FRecord
		{
			FLease Lease;
			std::uint64_t Ordinal = 0;
			std::int32_t Priority = 0;
		};

		FRecycleIndex Index(Order);
		REQUIRE(Index.Reserve(Slots));
		std::array<FRecord, Slots> Records{};
		std::mt19937 Random(5489);
		std::uint64_t Generation = 0;
		const std::size_t Before = Allocations;
		for (Step = 0; Step < 10000; ++Step)
		{
			const auto Slot = static_cast<FSlotIndex>(Random() % Slots);
			const auto Priority = static_cast<std::int32_t>(Random() % 9) - 4;
			FRecord& Record = Records[Slot];
			switch (Random() % 3)
			{
				case 0:
				{
					const FLease NewLease{ Slot, ++Generation };
					const bool Present = Record.Lease.Generation != 0;
					REQUIRE(Index.Insert(NewLease, Priority) == !Present);
					if (!Present)
					{
						Record = { NewLease, Generation, Priority };
					}
					break;
				}
				case 1:
				{
					const FLease Stale{ Slot, ++Generation };
					REQUIRE(!Index.Remove(Stale));
					REQUIRE(Index.Remove(Record.Lease) == (Record.Lease.Generation != 0));
					Record = {};
					break;
				}
				case 2:
					if (Record.Lease.Generation != 0)
					{
						REQUIRE(Index.SetPriority(Record.Lease, Priority));
						Record.Priority = Priority;
					}
					break;
			}

			const FRecord* Best = nullptr;
			FSlotIndex Count = 0;
			for (const FRecord& Current : Records)
			{
				if (Current.Lease.Generation == 0)
				{
					continue;
				}
				++Count;
				std::int32_t ActualPriority = 0;
				REQUIRE(Index.GetPriority(Current.Lease, ActualPriority));
				REQUIRE(ActualPriority == Current.Priority);
				const bool Earlier = !Best || (Order == ERecycleOrder::LowestPriority && Current.Priority != Best->Priority ? Current.Priority < Best->Priority : Current.Ordinal < Best->Ordinal);
				if (Earlier)
				{
					Best = &Current;
				}
			}
			REQUIRE(Index.Num() == Count);
			REQUIRE(Index.Peek() == (Best ? Best->Lease : FLease{}));
		}
		REQUIRE(Allocations == Before);
	}
} // namespace

int main()
{
	TestOldest();
	TestLowestPriority();
	TestModel(ERecycleOrder::Oldest);
	TestModel(ERecycleOrder::LowestPriority);
	std::puts("Recycler index tests passed.");
}
