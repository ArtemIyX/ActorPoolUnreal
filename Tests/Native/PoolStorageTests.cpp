// Copyright (c) 2025 Artem Podorozhko. Licensed under MIT.
#include "ActorPoolCore/PoolStorage.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <random>

namespace
{
	std::size_t Allocations = 0;
	unsigned int Seed = 0;
	unsigned int Step = 0;

	void Require(bool Condition, const char* Expression, int Line)
	{
		if (!Condition)
		{
			std::fprintf(stderr, "Line %d, seed %u, step %u: %s\n", Line, Seed, Step, Expression);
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

	FSlotIndex CreateFree(FSlotStorage& Pool)
	{
		FSlotIndex Slot = InvalidSlot;
		REQUIRE(Pool.BeginCreate(Slot) == EResult::Ok);
		REQUIRE(Pool.FinishCreate(Slot, true, true) == EResult::Ok);
		return Slot;
	}

	FLease Acquire(FSlotStorage& Pool)
	{
		FLease Lease;
		REQUIRE(Pool.BeginAcquire(Lease) == EResult::Ok);
		REQUIRE(!Pool.Resolve(Lease));
		REQUIRE(Pool.CommitAcquire(Lease) == EResult::Ok);
		REQUIRE(Pool.Resolve(Lease));
		return Lease;
	}

	void Release(FSlotStorage& Pool, FLease Lease)
	{
		REQUIRE(Pool.BeginRelease(Lease) == EResult::Ok);
		REQUIRE(!Pool.Resolve(Lease));
		REQUIRE(Pool.FinishRelease(Lease, ESlotState::Free) == EResult::Ok);
	}

	void TestPagesAndGenerations()
	{
		FSlotStorage Pool(SlotsPerPage + 1);
		REQUIRE(Pool.Reserve(SlotsPerPage + 1));
		REQUIRE(!Pool.Reserve(SlotsPerPage + 2));
		for (FSlotIndex Index = 0; Index <= SlotsPerPage; ++Index)
		{
			REQUIRE(CreateFree(Pool) == Index);
		}
		const FLease Old = Acquire(Pool);
		REQUIRE(Old.Slot == SlotsPerPage);

		REQUIRE(Pool.Retire(Old.Slot) == EResult::Ok);
		REQUIRE(!Pool.Resolve(Old));
		REQUIRE(Pool.ConfirmRemoved(Old.Slot) == EResult::Ok);
		REQUIRE(Pool.ReclaimVacantTail(1) == 1);
		REQUIRE(Pool.GetCapacity() == SlotsPerPage);

		REQUIRE(CreateFree(Pool) == Old.Slot);
		const FLease Current = Acquire(Pool);
		REQUIRE(Current.Generation > Old.Generation);
		REQUIRE(Pool.BeginRelease(Old) == EResult::StaleGeneration);
		REQUIRE(Pool.Resolve(Current));
		Release(Pool, Current);
		REQUIRE(Pool.BeginRelease(Current) == EResult::InvalidState);
		REQUIRE(Pool.Validate());
	}

	void TestAdmissionAndRollback()
	{
		FAdmissionBudget WorldBudget(1);
		FSlotStorage First(4, &WorldBudget);
		FSlotStorage Second(1, &WorldBudget);
		FSlotIndex Slot;
		FSlotIndex OtherSlot;
		REQUIRE(First.BeginCreate(Slot) == EResult::Ok);
		REQUIRE(First.GetCounts().GetLive() == 0);
		REQUIRE(First.GetCounts().Creating == 1);
		REQUIRE(WorldBudget.GetUsed() == 1);
		REQUIRE(Second.BeginCreate(OtherSlot) == EResult::CapacityExhausted);
		REQUIRE(OtherSlot == InvalidSlot);

		REQUIRE(First.FinishCreate(Slot, false, false) == EResult::Ok);
		REQUIRE(WorldBudget.GetUsed() == 0);
		Slot = CreateFree(First);
		const FLease Lease = Acquire(First);
		REQUIRE(First.BeginRelease(Lease) == EResult::Ok);
		REQUIRE(First.FinishRelease(Lease, ESlotState::Quarantined) == EResult::Ok);
		FLease Empty;
		REQUIRE(First.BeginAcquire(Empty) == EResult::CapacityExhausted);
		REQUIRE(First.FinishQuarantine(Lease, false) == EResult::Ok);
		REQUIRE(Second.BeginCreate(OtherSlot) == EResult::CapacityExhausted);
		REQUIRE(First.ConfirmRemoved(Slot) == EResult::Ok);
		REQUIRE(First.ConfirmRemoved(Slot) == EResult::InvalidState);

		REQUIRE(Second.BeginCreate(OtherSlot) == EResult::Ok);
		REQUIRE(Second.Retire(OtherSlot) == EResult::Ok);
		REQUIRE(Second.GetCounts().Retiring == 1);
		REQUIRE(Second.ConfirmRemoved(OtherSlot) == EResult::Ok);
		First.SetLiveLimit(0);
		REQUIRE(First.BeginCreate(Slot) == EResult::CapacityExhausted);
		REQUIRE(WorldBudget.GetUsed() == 0);
		REQUIRE(First.Validate());
		REQUIRE(Second.Validate());
	}

	void TestAdmissionAcrossManyPools()
	{
		constexpr FSlotIndex WorldLimit = 3;
		FAdmissionBudget WorldBudget(WorldLimit);
		std::array<std::unique_ptr<FSlotStorage>, 8> Pools;
		for (auto& Pool : Pools)
		{
			Pool = std::make_unique<FSlotStorage>(2, &WorldBudget);
			REQUIRE(Pool->Reserve(2));
		}
		REQUIRE(WorldBudget.GetUsed() == 0);

		for (FSlotIndex Index = 0; Index < WorldLimit; ++Index)
		{
			CreateFree(*Pools[Index]);
			REQUIRE(WorldBudget.GetUsed() == Index + 1);
		}

		const auto RequireFullWorld = [&] {
			for (const auto& Pool : Pools)
			{
				FSlotIndex Rejected = 0;
				REQUIRE(Pool->BeginCreate(Rejected) == EResult::CapacityExhausted);
				REQUIRE(Rejected == InvalidSlot);
				REQUIRE(Pool->Validate());
			}
			REQUIRE(WorldBudget.GetUsed() == WorldLimit);
		};
		RequireFullWorld();

		FSlotStorage& RetiringPool = *Pools.front();
		const FLease Old = Acquire(RetiringPool);
		REQUIRE(RetiringPool.Retire(Old.Slot) == EResult::Ok);
		REQUIRE(!RetiringPool.Resolve(Old));
		REQUIRE(RetiringPool.GetCounts().Retiring == 1);
		RequireFullWorld();

		REQUIRE(RetiringPool.ConfirmRemoved(Old.Slot) == EResult::Ok);
		REQUIRE(RetiringPool.ConfirmRemoved(Old.Slot) == EResult::InvalidState);
		REQUIRE(WorldBudget.GetUsed() == WorldLimit - 1);

		FSlotStorage& Recipient = *Pools.back();
		FSlotIndex Replacement = InvalidSlot;
		REQUIRE(Recipient.BeginCreate(Replacement) == EResult::Ok);
		REQUIRE(Recipient.GetCounts().Creating == 1);
		RequireFullWorld();
		REQUIRE(Recipient.FinishCreate(Replacement, true, true) == EResult::Ok);
		REQUIRE(Recipient.GetCounts().Free == 1);
		RequireFullWorld();
	}

	void TestExhaustionAndReservedAllocations()
	{
		FSlotStorage NearWrap(1, nullptr, std::numeric_limits<std::uint64_t>::max() - 1);
		CreateFree(NearWrap);
		FLease Aborted;
		REQUIRE(NearWrap.BeginAcquire(Aborted) == EResult::Ok);
		REQUIRE(NearWrap.AbortAcquire(Aborted, true) == EResult::Ok);
		FLease None;
		REQUIRE(NearWrap.BeginAcquire(None) == EResult::GenerationExhausted);
		REQUIRE(None == FLease{});
		REQUIRE(!NearWrap.Resolve({ 0, 0 }));
		REQUIRE(!NearWrap.Resolve({ InvalidSlot, 1 }));
		REQUIRE(NearWrap.Validate());

		FSlotStorage FinalLease(1, nullptr, std::numeric_limits<std::uint64_t>::max() - 1);
		CreateFree(FinalLease);
		REQUIRE(!FinalLease.IsGenerationExhausted());
		const FLease Active = Acquire(FinalLease);
		REQUIRE(FinalLease.IsGenerationExhausted());
		REQUIRE(Active.Generation == std::numeric_limits<std::uint64_t>::max());
		FLease Retry = Active;
		REQUIRE(FinalLease.BeginAcquire(Retry) == EResult::GenerationExhausted);
		REQUIRE(Retry == FLease{});
		REQUIRE(FinalLease.Resolve(Active));
		REQUIRE(FinalLease.GetCounts().Active == 1);
		Release(FinalLease, Active);
		REQUIRE(FinalLease.Validate());

		FSlotStorage Pool(256);
		REQUIRE(Pool.Reserve(256));
		for (int Index = 0; Index < 256; ++Index)
		{
			CreateFree(Pool);
		}
		const std::size_t Before = Allocations;
		for (int I = 0; I < 128; ++I)
		{
			std::array<FLease, 256> Leases;
			for (FLease& Lease : Leases)
			{
				Lease = Acquire(Pool);
			}
			for (FLease Lease : Leases)
			{
				Release(Pool, Lease);
			}
		}
		REQUIRE(Allocations == Before);
		REQUIRE(Pool.Validate());
	}

	void RunModel(unsigned int InSeed)
	{
		constexpr FSlotIndex Slots = 37;
		FSlotStorage Pool(Slots);
		REQUIRE(Pool.Reserve(Slots));
		std::array<ESlotState, Slots> States{};
		std::array<FLease, Slots> Leases{};
		std::mt19937 Random(InSeed);
		for (Step = 0; Step < 10000; ++Step)
		{
			auto Index = static_cast<FSlotIndex>(Random() % Slots);
			switch (Random() % 9)
			{
				case 0:
					if (Pool.BeginCreate(Index) == EResult::Ok)
					{
						REQUIRE(States[Index] == ESlotState::Vacant);
						States[Index] = ESlotState::Creating;
					}
					else
					{
						REQUIRE(std::count(States.begin(), States.end(), ESlotState::Vacant) == 0);
					}
					break;
				case 1:
					if (States[Index] == ESlotState::Creating)
					{
						const bool Created = (Random() % 3) != 0;
						const bool Reusable = (Random() % 3) != 0;
						REQUIRE(Pool.FinishCreate(Index, Created, Reusable) == EResult::Ok);
						States[Index] = Created ? (Reusable ? ESlotState::Free : ESlotState::Retiring) : ESlotState::Vacant;
					}
					break;
				case 2:
				{
					FLease Lease;
					if (Pool.BeginAcquire(Lease) == EResult::Ok)
					{
						Index = Lease.Slot;
						REQUIRE(States[Index] == ESlotState::Free);
						REQUIRE(!Pool.Resolve(Leases[Index]));
						REQUIRE(Lease.Generation > Leases[Index].Generation);
						States[Index] = ESlotState::Preparing;
						Leases[Index] = Lease;
					}
					else
					{
						REQUIRE(std::count(States.begin(), States.end(), ESlotState::Free) == 0);
					}
					break;
				}
				case 3:
					if (States[Index] == ESlotState::Preparing)
					{
						if ((Random() % 3) == 0)
						{
							REQUIRE(Pool.AbortAcquire(Leases[Index], true) == EResult::Ok);
							States[Index] = ESlotState::Free;
						}
						else
						{
							REQUIRE(Pool.CommitAcquire(Leases[Index]) == EResult::Ok);
							States[Index] = ESlotState::Active;
						}
					}
					break;
				case 4:
					if (States[Index] == ESlotState::Active)
					{
						REQUIRE(Pool.BeginRelease(Leases[Index]) == EResult::Ok);
						States[Index] = ESlotState::Releasing;
					}
					else
					{
						REQUIRE(Pool.BeginRelease(Leases[Index]) != EResult::Ok);
					}
					break;
				case 5:
					if (States[Index] == ESlotState::Releasing)
					{
						const ESlotState Destination = Random() % 2 == 0 ? ESlotState::Free : ESlotState::Quarantined;
						REQUIRE(Pool.FinishRelease(Leases[Index], Destination) == EResult::Ok);
						States[Index] = Destination;
					}
					break;
				case 6:
					if (States[Index] == ESlotState::Quarantined)
					{
						REQUIRE(Pool.FinishQuarantine(Leases[Index], true) == EResult::Ok);
						States[Index] = ESlotState::Free;
					}
					break;
				case 7:
					if (States[Index] != ESlotState::Vacant)
					{
						REQUIRE(Pool.Retire(Index) == EResult::Ok);
						States[Index] = ESlotState::Retiring;
					}
					break;
				case 8:
					if (States[Index] == ESlotState::Retiring)
					{
						REQUIRE(Pool.ConfirmRemoved(Index) == EResult::Ok);
						States[Index] = ESlotState::Vacant;
					}
					break;
			}

			REQUIRE(Pool.Validate());
			for (FSlotIndex Slot = 0; Slot < Slots; ++Slot)
			{
				REQUIRE(Pool.GetState(Slot) == States[Slot]);
				REQUIRE(Pool.Resolve(Leases[Slot]) == (States[Slot] == ESlotState::Active));
			}
		}
	}
} // namespace

int main(int Argc, char** Argv)
{
	TestPagesAndGenerations();
	TestAdmissionAndRollback();
	TestAdmissionAcrossManyPools();
	TestExhaustionAndReservedAllocations();
	if (Argc == 2)
	{
		Seed = static_cast<unsigned int>(std::strtoul(Argv[1], nullptr, 10));
		RunModel(Seed);
	}
	else
	{
		for (Seed = 0; Seed < 100; ++Seed)
		{
			RunModel(Seed);
		}
	}
	std::printf("PoolStorage tests passed (slot index %zu bytes, lease %zu bytes).\n", sizeof(FSlotIndex), sizeof(FLease));
}
