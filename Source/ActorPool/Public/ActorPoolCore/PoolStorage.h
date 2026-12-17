// Copyright (c) 2025 Artem Podorozhko. Licensed under MIT.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace ActorPool::Core
{
	using FSlotIndex = std::uint32_t;
	inline constexpr FSlotIndex InvalidSlot = std::numeric_limits<FSlotIndex>::max();
	inline constexpr FSlotIndex SlotsPerPage = 256;

	enum class ESlotState : std::uint8_t
	{
		Vacant,
		Creating,
		Free,
		Preparing,
		Active,
		Releasing,
		Quarantined,
		Retiring
	};

	enum class EResult : std::uint8_t
	{
		Ok,
		CapacityExhausted,
		InvalidSlot,
		StaleGeneration,
		InvalidState,
		GenerationExhausted
	};

	struct FLease
	{
		FSlotIndex Slot = InvalidSlot;
		std::uint64_t Generation = 0;

		friend bool operator==(const FLease&, const FLease&) = default;
	};

	struct FCounts
	{
		FSlotIndex Vacant = 0;
		FSlotIndex Creating = 0;
		FSlotIndex Free = 0;
		FSlotIndex Preparing = 0;
		FSlotIndex Active = 0;
		FSlotIndex Releasing = 0;
		FSlotIndex Quarantined = 0;
		FSlotIndex Retiring = 0;

		[[nodiscard]] FSlotIndex GetLive() const { return Free + Preparing + Active + Releasing + Quarantined + Retiring; }
		[[nodiscard]] FSlotIndex GetAdmissionUsed() const { return Creating + GetLive(); }

		friend bool operator==(const FCounts&, const FCounts&) = default;
	};

	class FAdmissionBudget
	{
	public:
		explicit FAdmissionBudget(FSlotIndex LimitIn) : Limit(LimitIn) {}
		FAdmissionBudget(const FAdmissionBudget&) = delete;
		FAdmissionBudget& operator=(const FAdmissionBudget&) = delete;

		void SetLimit(FSlotIndex NewLimit) { Limit = NewLimit; }
		[[nodiscard]] FSlotIndex GetUsed() const { return Used; }
		[[nodiscard]] FSlotIndex GetLimit() const { return Limit; }

	private:
		friend class FSlotStorage;
		FSlotIndex Limit;
		FSlotIndex Used = 0;
	};

	// Game-thread-owned metadata. The shared admission budget must outlive the storage.
	class FSlotStorage
	{
	public:
		explicit FSlotStorage(FSlotIndex MaxSlotsIn, FAdmissionBudget* WorldBudgetIn = nullptr,
			std::uint64_t LastGenerationIn = 0)
			: MaxSlots(std::min(MaxSlotsIn, MaxSupportedSlots)), LiveLimit(MaxSlots), WorldBudget(WorldBudgetIn), LastGeneration(LastGenerationIn)
		{
		}

		~FSlotStorage()
		{
			if (WorldBudget)
			{
				WorldBudget->Used -= Counts.GetAdmissionUsed();
			}
		}

		FSlotStorage(const FSlotStorage&) = delete;
		FSlotStorage& operator=(const FSlotStorage&) = delete;

		[[nodiscard]] FCounts GetCounts() const { return Counts; }
		[[nodiscard]] FSlotIndex GetCapacity() const { return ResidentSlots; }
		[[nodiscard]] size_t GetAllocatedBytes() const
		{
			return Pages.capacity() * sizeof(Pages[0]) + Pages.size() * sizeof(FPage) + (Vacant.capacity() + Free.capacity() + Active.capacity()) * sizeof(FSlotIndex);
		}
		[[nodiscard]] FSlotIndex GetLiveLimit() const { return LiveLimit; }
		void SetLiveLimit(FSlotIndex Limit) { LiveLimit = std::min(Limit, MaxSlots); }
		[[nodiscard]] FSlotIndex PeekFree() const { return Free.empty() ? InvalidSlot : Free.back(); }
		[[nodiscard]] std::span<const FSlotIndex> GetActiveSlots() const { return Active; }

		// The views and any derived indices must be revalidated after calling into user code.
		[[nodiscard]] ESlotState GetState(FSlotIndex Slot) const
		{
			return Slot < ResidentSlots ? At(Slot).State : ESlotState::Vacant;
		}

		[[nodiscard]] FLease GetActiveLease(FSlotIndex Slot) const
		{
			return GetState(Slot) == ESlotState::Active ? FLease{ Slot, At(Slot).Generation } : FLease{};
		}

		[[nodiscard]] bool Reserve(FSlotIndex Count)
		{
			if (Count > MaxSlots)
			{
				return false;
			}
			if (Count <= ResidentSlots)
			{
				return true;
			}

			const FSlotIndex PageCount = (Count + SlotsPerPage - 1) / SlotsPerPage;
			const FSlotIndex Capacity = std::min(MaxSlots, PageCount * SlotsPerPage);
			Pages.reserve(PageCount);
			Vacant.reserve(Capacity);
			Free.reserve(Capacity);
			Active.reserve(Capacity);

			while (Pages.size() < PageCount)
			{
				Pages.push_back(std::make_unique<FPage>());
			}
			const FSlotIndex PreviousCapacity = ResidentSlots;
			ResidentSlots = Capacity;
			for (FSlotIndex Slot = Capacity; Slot > PreviousCapacity; --Slot)
			{
				AddToDense(Vacant, Slot - 1);
			}
			Counts.Vacant += Capacity - PreviousCapacity;
			return true;
		}

		// Maintenance only. Limit page visits per call. Index buffers retain their reserve.
		FSlotIndex ReclaimVacantTail(FSlotIndex PageBudget, FSlotIndex RetainSlots = 0)
		{
			FSlotIndex Reclaimed = 0;
			while (Reclaimed < PageBudget && !Pages.empty())
			{
				const auto First = static_cast<FSlotIndex>(Pages.size() - 1) * SlotsPerPage;
				if (First < RetainSlots || Pages.back()->Occupied != 0)
				{
					break;
				}
				for (FSlotIndex Slot = First; Slot < ResidentSlots; ++Slot)
				{
					RemoveFromDense(Vacant, Slot);
				}
				Counts.Vacant -= ResidentSlots - First;
				ResidentSlots = First;
				Pages.pop_back();
				++Reclaimed;
			}
			return Reclaimed;
		}

		[[nodiscard]] EResult BeginCreate(FSlotIndex& Out)
		{
			Out = InvalidSlot;
			if (Counts.GetAdmissionUsed() >= LiveLimit || (WorldBudget && WorldBudget->Used >= WorldBudget->Limit))
			{
				return EResult::CapacityExhausted;
			}
			if (Vacant.empty() && (ResidentSlots == MaxSlots || !Reserve(ResidentSlots + 1)))
			{
				return EResult::CapacityExhausted;
			}
			Out = Vacant.back();
			Transition(Out, ESlotState::Creating);
			return EResult::Ok;
		}

		[[nodiscard]] EResult FinishCreate(FSlotIndex Slot, bool Created, bool Reusable)
		{
			const ESlotState State = Created ? (Reusable ? ESlotState::Free : ESlotState::Retiring) : ESlotState::Vacant;
			return ChangeState(Slot, ESlotState::Creating, State);
		}

		[[nodiscard]] bool IsGenerationExhausted() const
		{
			return LastGeneration == std::numeric_limits<std::uint64_t>::max();
		}

		[[nodiscard]] EResult BeginAcquire(FLease& Out)
		{
			Out = {};
			if (IsGenerationExhausted())
			{
				return EResult::GenerationExhausted;
			}
			if (Free.empty())
			{
				return EResult::CapacityExhausted;
			}

			Out = { Free.back(), ++LastGeneration };
			At(Out.Slot).Generation = Out.Generation;
			Transition(Out.Slot, ESlotState::Preparing);
			return EResult::Ok;
		}

		[[nodiscard]] EResult CommitAcquire(FLease Lease)
		{
			return ChangeLease(Lease, ESlotState::Preparing, ESlotState::Active);
		}

		[[nodiscard]] EResult AbortAcquire(FLease Lease, bool Reusable)
		{
			return ChangeLease(Lease, ESlotState::Preparing, Reusable ? ESlotState::Free : ESlotState::Retiring);
		}

		[[nodiscard]] EResult BeginRelease(FLease Lease)
		{
			return ChangeLease(Lease, ESlotState::Active, ESlotState::Releasing);
		}

		[[nodiscard]] EResult FinishRelease(FLease Lease, ESlotState Destination)
		{
			if (Destination != ESlotState::Free && Destination != ESlotState::Quarantined && Destination != ESlotState::Retiring)
			{
				return EResult::InvalidState;
			}
			return ChangeLease(Lease, ESlotState::Releasing, Destination);
		}

		[[nodiscard]] EResult FinishQuarantine(FLease Lease, bool Reusable)
		{
			return ChangeLease(Lease, ESlotState::Quarantined, Reusable ? ESlotState::Free : ESlotState::Retiring);
		}

		// The caller authenticates the physical identity before acting on a slot index.
		[[nodiscard]] EResult Retire(FSlotIndex Slot)
		{
			if (Slot >= ResidentSlots)
			{
				return EResult::InvalidSlot;
			}
			if (At(Slot).State == ESlotState::Vacant)
			{
				return EResult::InvalidState;
			}
			if (At(Slot).State != ESlotState::Retiring)
			{
				Transition(Slot, ESlotState::Retiring);
			}
			return EResult::Ok;
		}

		[[nodiscard]] EResult ConfirmRemoved(FSlotIndex Slot)
		{
			return ChangeState(Slot, ESlotState::Retiring, ESlotState::Vacant);
		}

		[[nodiscard]] bool Resolve(FLease Lease) const
		{
			return ValidateLease(Lease, ESlotState::Active) == EResult::Ok;
		}

		[[nodiscard]] EResult ValidateLease(FLease Lease, ESlotState Expected) const
		{
			if (Lease.Slot >= ResidentSlots || Lease.Generation == 0)
			{
				return EResult::InvalidSlot;
			}
			const FSlot& Slot = At(Lease.Slot);
			if (Slot.Generation != Lease.Generation)
			{
				return EResult::StaleGeneration;
			}
			return Slot.State == Expected ? EResult::Ok : EResult::InvalidState;
		}

		[[nodiscard]] bool Validate() const
		{
			FCounts Actual;
			for (std::size_t Page = 0; Page < Pages.size(); ++Page)
			{
				FSlotIndex Occupied = 0;
				const auto First = static_cast<FSlotIndex>(Page) * SlotsPerPage;
				const FSlotIndex End = std::min(ResidentSlots, First + SlotsPerPage);
				for (FSlotIndex Index = First; Index < End; ++Index)
				{
					const FSlot& Slot = At(Index);
					++CountFor(Actual, Slot.State);
					if (Slot.State != ESlotState::Vacant)
					{
						++Occupied;
					}
					const auto* Dense = DenseFor(Slot.State);
					if (Dense ? (Slot.DenseIndex >= Dense->size() || (*Dense)[Slot.DenseIndex] != Index)
							  : Slot.DenseIndex != InvalidSlot)
					{
						return false;
					}
				}
				if (Occupied != Pages[Page]->Occupied)
				{
					return false;
				}
			}
			return Actual == Counts && Vacant.size() == Counts.Vacant && Free.size() == Counts.Free && Active.size() == Counts.Active && Counts.GetAdmissionUsed() + Counts.Vacant == ResidentSlots;
		}

	private:
		static constexpr FSlotIndex MaxSupportedSlots = std::numeric_limits<std::int32_t>::max();

		struct FSlot
		{
			std::uint64_t Generation = 0;
			FSlotIndex DenseIndex = InvalidSlot;
			ESlotState State = ESlotState::Vacant;
		};

		struct FPage
		{
			std::array<FSlot, SlotsPerPage> Slots;
			FSlotIndex Occupied = 0;
		};

		[[nodiscard]] FSlot& At(FSlotIndex Slot)
		{
			return Pages[Slot / SlotsPerPage]->Slots[Slot % SlotsPerPage];
		}

		[[nodiscard]] const FSlot& At(FSlotIndex Slot) const
		{
			return Pages[Slot / SlotsPerPage]->Slots[Slot % SlotsPerPage];
		}

		[[nodiscard]] static FSlotIndex& CountFor(FCounts& InCounts, ESlotState State)
		{
			switch (State)
			{
				case ESlotState::Vacant:
					return InCounts.Vacant;
				case ESlotState::Creating:
					return InCounts.Creating;
				case ESlotState::Free:
					return InCounts.Free;
				case ESlotState::Preparing:
					return InCounts.Preparing;
				case ESlotState::Active:
					return InCounts.Active;
				case ESlotState::Releasing:
					return InCounts.Releasing;
				case ESlotState::Quarantined:
					return InCounts.Quarantined;
				case ESlotState::Retiring:
					return InCounts.Retiring;
			}
			return InCounts.Vacant;
		}

		[[nodiscard]] std::vector<FSlotIndex>* DenseFor(ESlotState State)
		{
			switch (State)
			{
				case ESlotState::Vacant:
					return &Vacant;
				case ESlotState::Free:
					return &Free;
				case ESlotState::Active:
					return &Active;
				default:
					return nullptr;
			}
		}

		[[nodiscard]] const std::vector<FSlotIndex>* DenseFor(ESlotState State) const
		{
			switch (State)
			{
				case ESlotState::Vacant:
					return &Vacant;
				case ESlotState::Free:
					return &Free;
				case ESlotState::Active:
					return &Active;
				default:
					return nullptr;
			}
		}

		void AddToDense(std::vector<FSlotIndex>& Dense, FSlotIndex Slot)
		{
			At(Slot).DenseIndex = static_cast<FSlotIndex>(Dense.size());
			Dense.push_back(Slot);
		}

		void RemoveFromDense(std::vector<FSlotIndex>& Dense, FSlotIndex Slot)
		{
			const FSlotIndex Position = At(Slot).DenseIndex;
			const FSlotIndex Last = Dense.back();
			Dense[Position] = Last;
			At(Last).DenseIndex = Position;
			Dense.pop_back();
			At(Slot).DenseIndex = InvalidSlot;
		}

		void Transition(FSlotIndex Slot, ESlotState Destination)
		{
			FSlot& Record = At(Slot);
			const ESlotState Source = Record.State;
			if (auto* Dense = DenseFor(Source))
			{
				RemoveFromDense(*Dense, Slot);
			}
			if (auto* Dense = DenseFor(Destination))
			{
				AddToDense(*Dense, Slot);
			}
			--CountFor(Counts, Source);
			++CountFor(Counts, Destination);
			Record.State = Destination;

			FPage& Page = *Pages[Slot / SlotsPerPage];
			if (Source == ESlotState::Vacant)
			{
				++Page.Occupied;
				if (WorldBudget)
				{
					++WorldBudget->Used;
				}
			}
			else if (Destination == ESlotState::Vacant)
			{
				--Page.Occupied;
				if (WorldBudget)
				{
					--WorldBudget->Used;
				}
			}
		}

		[[nodiscard]] EResult ChangeState(FSlotIndex Slot, ESlotState Expected, ESlotState Destination)
		{
			if (Slot >= ResidentSlots)
			{
				return EResult::InvalidSlot;
			}
			if (At(Slot).State != Expected)
			{
				return EResult::InvalidState;
			}
			Transition(Slot, Destination);
			return EResult::Ok;
		}

		[[nodiscard]] EResult ChangeLease(FLease Lease, ESlotState Expected, ESlotState Destination)
		{
			const EResult Result = ValidateLease(Lease, Expected);
			if (Result == EResult::Ok)
			{
				Transition(Lease.Slot, Destination);
			}
			return Result;
		}

		const FSlotIndex MaxSlots;
		FSlotIndex LiveLimit;
		FAdmissionBudget* const WorldBudget;
		std::uint64_t LastGeneration;
		FSlotIndex ResidentSlots = 0;
		FCounts Counts;
		std::vector<std::unique_ptr<FPage>> Pages;
		std::vector<FSlotIndex> Vacant;
		std::vector<FSlotIndex> Free;
		std::vector<FSlotIndex> Active;
	};
} // namespace ActorPool::Core
