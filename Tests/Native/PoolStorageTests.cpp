// Copyright (c) 2025 Artem Podorozhko. Licensed under MIT.
#include "ActorPoolCore/PoolStorage.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <new>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
	std::size_t Allocations = 0;

	void Require(bool Condition, const char* Expression, int Line)
	{
		if (!Condition)
		{
			std::fprintf(stderr, "Line %d: %s\n", Line, Expression);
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

	constexpr FSlotIndex ModelSlots = 37;
	constexpr std::uint32_t ModelOperations = 9;
	constexpr std::size_t ModelSteps = 10000;

	struct FModelStep
	{
		FSlotIndex Slot;
		std::uint32_t Operation;
		std::uint32_t FirstRoll;
		std::uint32_t SecondRoll;
	};

	struct FModelFailure
	{
		std::size_t Step = 0;
		int Line = 0;
		const char* Expression = nullptr;
	};

#define MODEL_REQUIRE(Expression)                   \
	do                                              \
	{                                               \
		if (!(Expression))                          \
		{                                           \
			return { Step, __LINE__, #Expression }; \
		}                                           \
	}                                               \
	while (false)

	FModelFailure ReplayModel(std::span<const FModelStep> Trace)
	{

		FSlotStorage Pool(ModelSlots);
		REQUIRE(Pool.Reserve(ModelSlots));
		std::array<ESlotState, ModelSlots> States{};
		std::array<FLease, ModelSlots> Leases{};
		for (std::size_t Step = 0; Step < Trace.size(); ++Step)
		{
			const FModelStep& Input = Trace[Step];
			FSlotIndex Index = Input.Slot;
			switch (Input.Operation)
			{
				case 0:
					if (Pool.BeginCreate(Index) == EResult::Ok)
					{
						MODEL_REQUIRE(States[Index] == ESlotState::Vacant);
						States[Index] = ESlotState::Creating;
					}
					else
					{
						MODEL_REQUIRE(std::count(States.begin(), States.end(), ESlotState::Vacant) == 0);
					}
					break;
				case 1:
					if (States[Index] == ESlotState::Creating)
					{
						const bool Created = (Input.FirstRoll % 3) != 0;
						const bool Reusable = (Input.SecondRoll % 3) != 0;
						MODEL_REQUIRE(Pool.FinishCreate(Index, Created, Reusable) == EResult::Ok);
						States[Index] = Created ? (Reusable ? ESlotState::Free : ESlotState::Retiring) : ESlotState::Vacant;
					}
					break;
				case 2:
				{
					FLease Lease;
					if (Pool.BeginAcquire(Lease) == EResult::Ok)
					{
						Index = Lease.Slot;
						MODEL_REQUIRE(States[Index] == ESlotState::Free);
						MODEL_REQUIRE(!Pool.Resolve(Leases[Index]));
						MODEL_REQUIRE(Lease.Generation > Leases[Index].Generation);
						States[Index] = ESlotState::Preparing;
						Leases[Index] = Lease;
					}
					else
					{
						MODEL_REQUIRE(std::count(States.begin(), States.end(), ESlotState::Free) == 0);
					}
					break;
				}
				case 3:
					if (States[Index] == ESlotState::Preparing)
					{
						if ((Input.FirstRoll % 3) == 0)
						{
							MODEL_REQUIRE(Pool.AbortAcquire(Leases[Index], true) == EResult::Ok);
							States[Index] = ESlotState::Free;
						}
						else
						{
							MODEL_REQUIRE(Pool.CommitAcquire(Leases[Index]) == EResult::Ok);
							States[Index] = ESlotState::Active;
						}
					}
					break;
				case 4:
					if (States[Index] == ESlotState::Active)
					{
						MODEL_REQUIRE(Pool.BeginRelease(Leases[Index]) == EResult::Ok);
						States[Index] = ESlotState::Releasing;
					}
					else
					{
						MODEL_REQUIRE(Pool.BeginRelease(Leases[Index]) != EResult::Ok);
					}
					break;
				case 5:
					if (States[Index] == ESlotState::Releasing)
					{
						const ESlotState Destination = Input.FirstRoll % 2 == 0 ? ESlotState::Free : ESlotState::Quarantined;
						MODEL_REQUIRE(Pool.FinishRelease(Leases[Index], Destination) == EResult::Ok);
						States[Index] = Destination;
					}
					break;
				case 6:
					if (States[Index] == ESlotState::Quarantined)
					{
						MODEL_REQUIRE(Pool.FinishQuarantine(Leases[Index], true) == EResult::Ok);
						States[Index] = ESlotState::Free;
					}
					break;
				case 7:
					if (States[Index] != ESlotState::Vacant)
					{
						MODEL_REQUIRE(Pool.Retire(Index) == EResult::Ok);
						States[Index] = ESlotState::Retiring;
					}
					break;
				case 8:
					if (States[Index] == ESlotState::Retiring)
					{
						MODEL_REQUIRE(Pool.ConfirmRemoved(Index) == EResult::Ok);
						States[Index] = ESlotState::Vacant;
					}
					break;
			}

			MODEL_REQUIRE(Pool.Validate());
			for (FSlotIndex Slot = 0; Slot < ModelSlots; ++Slot)
			{
				MODEL_REQUIRE(Pool.GetState(Slot) == States[Slot]);
				MODEL_REQUIRE(Pool.Resolve(Leases[Slot]) == (States[Slot] == ESlotState::Active));
			}
		}
		return {};
	}

#undef MODEL_REQUIRE

	std::vector<FModelStep> MinimizeModel(std::span<const FModelStep> FailedTrace, FModelFailure Failure)
	{
		std::vector<FModelStep> Trace(FailedTrace.begin(), FailedTrace.begin() + Failure.Step + 1);
		std::size_t Chunk = std::max<std::size_t>(1, Trace.size() / 2);
		while (!Trace.empty())
		{
			bool Removed = false;
			for (std::size_t Start = 0; Start < Trace.size(); Start += Chunk)
			{
				const std::size_t End = std::min(Start + Chunk, Trace.size());
				std::vector<FModelStep> Candidate = Trace;
				Candidate.erase(Candidate.begin() + Start, Candidate.begin() + End);
				const FModelFailure CandidateFailure = ReplayModel(Candidate);
				if (CandidateFailure.Line == Failure.Line)
				{
					Candidate.resize(CandidateFailure.Step + 1);
					Trace = std::move(Candidate);
					Removed = true;
					break;
				}
			}
			if (!Removed)
			{
				if (Chunk == 1)
				{
					break;
				}
				Chunk /= 2;
			}
		}
		return Trace;
	}

	bool RunSeed(unsigned int Seed)
	{
		std::mt19937 Random(Seed);
		std::vector<FModelStep> Trace;
		Trace.reserve(ModelSteps);
		for (std::size_t Step = 0; Step < ModelSteps; ++Step)
		{
			Trace.push_back({ static_cast<FSlotIndex>(Random() % ModelSlots),
				static_cast<std::uint32_t>(Random() % ModelOperations),
				static_cast<std::uint32_t>(Random()), static_cast<std::uint32_t>(Random()) });
		}

		const FModelFailure Failure = ReplayModel(Trace);
		if (!Failure.Expression)
		{
			return true;
		}

		std::fprintf(stderr, "Line %d, seed %u, step %zu: %s\n", Failure.Line, Seed, Failure.Step, Failure.Expression);
		const std::vector<FModelStep> Reduced = MinimizeModel(Trace, Failure);
		std::fprintf(stderr, "Minimized replay trace (%zu operations; save the rows for --replay):\n", Reduced.size());
		for (const FModelStep& Step : Reduced)
		{
			std::fprintf(stderr, "%u %u %u %u\n", Step.Slot, Step.Operation, Step.FirstRoll, Step.SecondRoll);
		}
		return false;
	}

	bool ParseUnsigned(std::string_view Text, std::uint32_t& Value)
	{
		const auto Parsed = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
		return Parsed.ec == std::errc{} && Parsed.ptr == Text.data() + Text.size();
	}

	int RunReplay(const char* Path)
	{
		std::ifstream Input(Path);
		if (!Input)
		{
			std::fprintf(stderr, "Cannot read model trace: %s\n", Path);
			return EXIT_FAILURE;
		}
		std::vector<FModelStep> Trace;
		for (std::string Line; std::getline(Input, Line);)
		{
			std::istringstream Row(Line);
			const auto ReadField = [&Row](std::uint32_t& Field) {
				std::string Token;
				return (Row >> Token) && ParseUnsigned(Token, Field);
			};
			FModelStep Step{};
			char Extra;
			if (!ReadField(Step.Slot) || !ReadField(Step.Operation) || !ReadField(Step.FirstRoll) || !ReadField(Step.SecondRoll)
				|| (Row >> Extra) || Step.Slot >= ModelSlots || Step.Operation >= ModelOperations || Trace.size() >= ModelSteps)
			{
				std::fprintf(stderr, "Invalid model trace row %zu\n", Trace.size() + 1);
				return EXIT_FAILURE;
			}
			Trace.push_back(Step);
		}
		if (Input.bad() || Trace.empty())
		{
			std::fputs("Missing or unreadable model trace rows\n", stderr);
			return EXIT_FAILURE;
		}
		const FModelFailure Failure = ReplayModel(Trace);
		if (Failure.Expression)
		{
			std::fprintf(stderr, "Line %d, replay step %zu: %s\n", Failure.Line, Failure.Step, Failure.Expression);
			return EXIT_FAILURE;
		}
		std::printf("Model trace passed (%zu operations).\n", Trace.size());
		return EXIT_SUCCESS;
	}
} // namespace

int main(int Argc, char** Argv)
{
	TestPagesAndGenerations();
	TestAdmissionAndRollback();
	TestAdmissionAcrossManyPools();
	TestExhaustionAndReservedAllocations();
	if (Argc == 3 && std::string_view(Argv[1]) == "--replay")
	{
		return RunReplay(Argv[2]);
	}
	if (Argc == 2)
	{
		std::uint32_t Seed = 0;
		if (!ParseUnsigned(Argv[1], Seed))
		{
			std::fputs("Expected an unsigned decimal seed\n", stderr);
			return EXIT_FAILURE;
		}
		if (!RunSeed(Seed))
		{
			return EXIT_FAILURE;
		}
	}
	else if (Argc == 1)
	{
		for (unsigned int Seed = 0; Seed < 100; ++Seed)
		{
			if (!RunSeed(Seed))
			{
				return EXIT_FAILURE;
			}
		}
	}
	else
	{
		std::fputs("Usage: ActorPoolNativeTests [seed | --replay trace-file]\n", stderr);
		return EXIT_FAILURE;
	}
	std::printf("PoolStorage tests passed (slot index %zu bytes, lease %zu bytes).\n", sizeof(FSlotIndex), sizeof(FLease));
}
