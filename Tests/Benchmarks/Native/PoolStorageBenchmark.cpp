// Copyright (c) 2025 Artem Podorozhko. Licensed under MIT.
#include "ActorPoolCore/PoolStorage.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <random>
#include <string_view>

namespace
{
	std::size_t Allocations = 0;
}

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
	using FClock = std::chrono::steady_clock;
	using FDuration = std::chrono::nanoseconds;

	constexpr std::array<FSlotIndex, 4> SlotCounts{ 100, 1000, 10000, 100000 };
	constexpr std::array<FSlotIndex, 4> PoolCounts{ 1, 16, 128, 1000 };
	constexpr std::array<FSlotIndex, 4> Occupancies{ 10, 50, 90, 100 };
	constexpr std::uint32_t PrimingPairs = 1000;

	struct FFixture
	{
		explicit FFixture(FSlotIndex CapacityIn) : Storage(CapacityIn), Capacity(CapacityIn) {}
		FSlotStorage Storage;
		FSlotIndex Capacity;
		std::vector<FLease> Active;
	};

	struct FOperation
	{
		FSlotIndex Pool;
		FSlotIndex ActiveIndex;
	};

	[[noreturn]] void Fail(const char* Context)
	{
		std::fprintf(stderr, "Benchmark failed: %s\n", Context);
		std::exit(EXIT_FAILURE);
	}

	void Check(bool Condition, const char* Context)
	{
		if (!Condition)
		{
			Fail(Context);
		}
	}

	[[nodiscard]] long long Elapsed(FClock::time_point Start, FClock::time_point End)
	{
		return std::chrono::duration_cast<FDuration>(End - Start).count();
	}

	[[nodiscard]] long long Percentile(const std::vector<long long>& Sorted, std::size_t Position)
	{
		const std::size_t Rank = (Sorted.size() * Position + 99) / 100;
		return Sorted[Rank - 1];
	}

	[[nodiscard]] long long MeasureClock()
	{
		std::vector<long long> Costs(10000);
		for (long long& Cost : Costs)
		{
			const auto Start = FClock::now();
			Cost = Elapsed(Start, FClock::now());
		}
		std::sort(Costs.begin(), Costs.end());
		return Percentile(Costs, 50);
	}

	[[nodiscard]] FLease Acquire(FSlotStorage& Pool)
	{
		FLease Lease;
		Check(Pool.BeginAcquire(Lease) == EResult::Ok, "begin acquire");
		Check(Pool.CommitAcquire(Lease) == EResult::Ok, "commit acquire");
		return Lease;
	}

	void Release(FSlotStorage& Pool, FLease Lease)
	{
		Check(Pool.BeginRelease(Lease) == EResult::Ok, "begin release");
		Check(Pool.FinishRelease(Lease, ESlotState::Free) == EResult::Ok, "finish release");
	}

	[[nodiscard]] FLease ExchangeLease(FFixture& Fixture, FLease Previous)
	{
		if (Fixture.Active.size() == Fixture.Capacity)
		{
			Release(Fixture.Storage, Previous);
			return Acquire(Fixture.Storage);
		}
		const FLease Current = Acquire(Fixture.Storage);
		Release(Fixture.Storage, Previous);
		return Current;
	}

	void Run(FSlotIndex SlotCount, FSlotIndex PoolCount, FSlotIndex Occupancy,
		std::uint32_t Samples, std::uint32_t Repetition, std::uint32_t Seed, long long ClockMedian,
		std::ofstream* Raw)
	{
		std::vector<std::unique_ptr<FFixture>> Pools;
		Pools.reserve(PoolCount);
		for (FSlotIndex Index = 0; Index < PoolCount; ++Index)
		{
			const FSlotIndex Capacity = SlotCount / PoolCount + (Index < SlotCount % PoolCount ? 1u : 0u);
			Pools.push_back(std::make_unique<FFixture>(Capacity));
		}

		const std::size_t ReserveAllocStart = Allocations;
		const auto ReserveStart = FClock::now();
		for (const auto& Fixture : Pools)
		{
			Check(Fixture->Storage.Reserve(Fixture->Capacity), "reserve metadata");
		}
		const auto ReserveEnd = FClock::now();
		const std::size_t ReserveAllocs = Allocations - ReserveAllocStart;

		const std::size_t PopulateAllocStart = Allocations;
		const auto PopulateStart = FClock::now();
		for (const auto& Fixture : Pools)
		{
			for (FSlotIndex Index = 0; Index < Fixture->Capacity; ++Index)
			{
				FSlotIndex Slot = InvalidSlot;
				Check(Fixture->Storage.BeginCreate(Slot) == EResult::Ok, "reserve creation");
				Check(Fixture->Storage.FinishCreate(Slot, true, true) == EResult::Ok, "publish fake actor");
			}
		}
		const auto PopulateEnd = FClock::now();
		const std::size_t PopulateAllocs = Allocations - PopulateAllocStart;

		FSlotIndex ActiveCount = 0;
		for (const auto& Fixture : Pools)
		{
			const FSlotIndex Target = std::max(1u, Fixture->Capacity * Occupancy / 100);
			Fixture->Active.reserve(Target);
			for (FSlotIndex Index = 0; Index < Target; ++Index)
			{
				Fixture->Active.push_back(Acquire(Fixture->Storage));
			}
			ActiveCount += Target;
		}

		std::mt19937 Random(Seed);
		std::vector<FOperation> Trace(Samples + PrimingPairs);
		for (FOperation& Op : Trace)
		{
			Op.Pool = static_cast<FSlotIndex>(Random() % PoolCount);
			Op.ActiveIndex = static_cast<FSlotIndex>(Random() % Pools[Op.Pool]->Active.size());
		}
		for (std::uint32_t Index = 0; Index < PrimingPairs; ++Index)
		{
			const FOperation Op = Trace[Index];
			FFixture& Fixture = *Pools[Op.Pool];
			FLease& Lease = Fixture.Active[Op.ActiveIndex];
			Lease = ExchangeLease(Fixture, Lease);
		}

		std::vector<long long> Costs(Samples);
		const std::size_t WarmAllocStart = Allocations;
		for (std::uint32_t Index = 0; Index < Samples; ++Index)
		{
			const FOperation Op = Trace[PrimingPairs + Index];
			FFixture& Fixture = *Pools[Op.Pool];
			FLease& Lease = Fixture.Active[Op.ActiveIndex];
			const auto Start = FClock::now();
			const FLease Current = ExchangeLease(Fixture, Lease);
			const auto End = FClock::now();
			Lease = Current;
			Costs[Index] = Elapsed(Start, End);
		}
		const std::size_t WarmAllocs = Allocations - WarmAllocStart;

		for (const auto& Fixture : Pools)
		{
			Check(Fixture->Storage.Validate(), "post-run invariants");
			Check(Fixture->Storage.GetCounts().Active == Fixture->Active.size(), "active occupancy");
			for (FLease Lease : Fixture->Active)
			{
				Check(Fixture->Storage.Resolve(Lease), "post-run lease resolution");
			}
		}
		Check(WarmAllocs == 0, "metadata allocations during reserved warm pairs");

		if (Raw)
		{
			for (std::uint32_t Index = 0; Index < Samples; ++Index)
			{
				*Raw << SlotCount << ',' << PoolCount << ',' << Occupancy << ',' << Repetition << ','
					 << Seed << ',' << Index << ',' << Costs[Index] << '\n';
			}
			Check(static_cast<bool>(*Raw), "write sample CSV");
		}

		std::sort(Costs.begin(), Costs.end());
		std::printf("%u,%u,%u,%u,%u,%u,%u,%lld,%zu,%lld,%zu,%zu,%lld,%lld,%lld,%lld,%lld\n",
			SlotCount, PoolCount, Occupancy, ActiveCount, Repetition, Seed, Samples,
			Elapsed(ReserveStart, ReserveEnd), ReserveAllocs, Elapsed(PopulateStart, PopulateEnd), PopulateAllocs,
			WarmAllocs, ClockMedian, Percentile(Costs, 50), Percentile(Costs, 95), Percentile(Costs, 99), Costs.back());
	}

	[[nodiscard]] std::uint32_t Parse(const char* Text, std::uint32_t Minimum, std::uint32_t Maximum)
	{
		const std::string_view Input(Text);
		std::uint32_t Result = 0;
		const auto End = Input.data() + Input.size();
		const auto Parsed = std::from_chars(Input.data(), End, Result);
		if (Parsed.ec != std::errc{} || Parsed.ptr != End || Result < Minimum || Result > Maximum)
		{
			Fail("invalid samples, repetitions, or seed");
		}
		return Result;
	}
} // namespace

int main(int Argc, char** Argv)
{
	if (Argc > 5)
	{
		Fail("usage: ActorPoolNativeBenchmark [samples] [repetitions] [seed] [raw-csv-path]");
	}
	const std::uint32_t Samples = Argc > 1 ? Parse(Argv[1], 100, 1000000) : 10000;
	const std::uint32_t Repetitions = Argc > 2 ? Parse(Argv[2], 1, 1000) : 5;
	const std::uint32_t BaseSeed = Argc > 3 ? Parse(Argv[3], 0, std::numeric_limits<std::uint32_t>::max()) : 5489;
	std::ofstream Raw;
	if (Argc == 5)
	{
		Raw.open(Argv[4], std::ios::out | std::ios::binary);
		Check(static_cast<bool>(Raw), "open sample CSV");
		Raw << "slots,pools,requested_occupancy_pct,repetition,seed,sample,latency_ns\n";
	}
	const long long ClockMedian = MeasureClock();
	std::puts("slots,pools,requested_occupancy_pct,active_slots,repetition,seed,samples,"
			  "reserve_ns,reserve_allocations,populate_ns,populate_allocations,warm_allocations,"
			  "clock_p50_ns,warm_p50_ns,warm_p95_ns,warm_p99_ns,warm_max_ns");
	for (std::uint32_t Repetition = 0; Repetition < Repetitions; ++Repetition)
	{
		for (FSlotIndex SlotCount : SlotCounts)
		{
			for (FSlotIndex PoolCount : PoolCounts)
			{
				if (PoolCount > SlotCount)
				{
					continue;
				}
				for (FSlotIndex Occupancy : Occupancies)
				{
					Run(SlotCount, PoolCount, Occupancy, Samples, Repetition, BaseSeed + Repetition,
						ClockMedian, Raw.is_open() ? &Raw : nullptr);
				}
			}
		}
	}
	if (Raw.is_open())
	{
		Raw.close();
		Check(static_cast<bool>(Raw), "close sample CSV");
	}
}
