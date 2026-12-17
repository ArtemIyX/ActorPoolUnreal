// Copyright (c) 2025 Artem Podorozhko. Licensed under MIT.
#pragma once

#include "ActorPoolCore/PoolStorage.h"

namespace ActorPool::Core
{
enum class ERecycleOrder : std::uint8_t
{
	Oldest,
	LowestPriority
};

// Tracks only eligible active leases. Selecting and removing a candidate are separate
// because the owning pool must revoke it through the normal release transaction.
class FRecycleIndex
{
public:
	explicit FRecycleIndex(ERecycleOrder OrderIn) : Order(OrderIn) {}

	[[nodiscard]] bool Reserve(FSlotIndex MaxSlotCount)
	{
		if (MaxSlotCount > static_cast<FSlotIndex>(std::numeric_limits<std::int32_t>::max()))
		{
			return false;
		}
		if (MaxSlotCount > Nodes.size())
		{
			if (Order == ERecycleOrder::LowestPriority)
			{
				Heap.reserve(MaxSlotCount);
			}
			Nodes.resize(MaxSlotCount);
		}
		return true;
	}

	[[nodiscard]] size_t GetAllocatedBytes() const
	{
		return Nodes.capacity() * sizeof(Nodes[0]) + Heap.capacity() * sizeof(Heap[0]);
	}

	[[nodiscard]] bool Contains(FLease Lease) const
	{
		return Lease.Generation != 0 && Lease.Slot < Nodes.size() && Nodes[Lease.Slot].Generation == Lease.Generation;
	}

	[[nodiscard]] FSlotIndex Num() const { return Count; }

	[[nodiscard]] FLease Peek() const
	{
		if (Count == 0)
		{
			return {};
		}
		const FSlotIndex Slot = Order == ERecycleOrder::Oldest ? Head : Heap.front();
		return {Slot, Nodes[Slot].Generation};
	}

	[[nodiscard]] bool Insert(FLease Lease, std::int32_t Priority)
	{
		if (Lease.Generation == 0 || Lease.Slot >= Nodes.size() || Nodes[Lease.Slot].Generation != 0)
		{
			return false;
		}
		if (Order == ERecycleOrder::LowestPriority && LastOrdinal == std::numeric_limits<std::uint64_t>::max())
		{
			return false;
		}

		FNode& Node = Nodes[Lease.Slot];
		Node.Generation = Lease.Generation;
		Node.Priority = Priority;
		if (Order == ERecycleOrder::Oldest)
		{
			LinkTail(Lease.Slot);
		}
		else
		{
			Node.Ordinal = ++LastOrdinal;
			Node.HeapIndex = static_cast<FSlotIndex>(Heap.size());
			Heap.push_back(Lease.Slot);
			SiftUp(Node.HeapIndex);
		}
		++Count;
		return true;
	}

	[[nodiscard]] bool Remove(FLease Lease)
	{
		if (!Contains(Lease))
		{
			return false;
		}
		if (Order == ERecycleOrder::Oldest)
		{
			Unlink(Lease.Slot);
		}
		else
		{
			const FSlotIndex Position = Nodes[Lease.Slot].HeapIndex;
			const FSlotIndex Last = Heap.back();
			Heap.pop_back();
			if (Position < Heap.size())
			{
				Heap[Position] = Last;
				Nodes[Last].HeapIndex = Position;
				Repair(Position);
			}
		}
		Nodes[Lease.Slot] = {};
		--Count;
		return true;
	}

	[[nodiscard]] bool GetPriority(FLease Lease, std::int32_t& OutPriority) const
	{
		if (!Contains(Lease))
		{
			return false;
		}
		OutPriority = Nodes[Lease.Slot].Priority;
		return true;
	}

	[[nodiscard]] bool SetPriority(FLease Lease, std::int32_t Priority)
	{
		if (!Contains(Lease))
		{
			return false;
		}
		FNode& Node = Nodes[Lease.Slot];
		Node.Priority = Priority;
		if (Order == ERecycleOrder::LowestPriority)
		{
			Repair(Node.HeapIndex);
		}
		return true;
	}

private:
	struct FNode
	{
		std::uint64_t Generation = 0;
		std::uint64_t Ordinal = 0;
		std::int32_t Priority = 0;
		FSlotIndex Previous = InvalidSlot;
		FSlotIndex Next = InvalidSlot;
		FSlotIndex HeapIndex = InvalidSlot;
	};

	void LinkTail(FSlotIndex Slot)
	{
		Nodes[Slot].Previous = Tail;
		if (Tail == InvalidSlot)
		{
			Head = Slot;
		}
		else
		{
			Nodes[Tail].Next = Slot;
		}
		Tail = Slot;
	}

	void Unlink(FSlotIndex Slot)
	{
		const FNode& Node = Nodes[Slot];
		if (Node.Previous == InvalidSlot)
		{
			Head = Node.Next;
		}
		else
		{
			Nodes[Node.Previous].Next = Node.Next;
		}
		if (Node.Next == InvalidSlot)
		{
			Tail = Node.Previous;
		}
		else
		{
			Nodes[Node.Next].Previous = Node.Previous;
		}
	}

	[[nodiscard]] bool ComesBefore(FSlotIndex Left, FSlotIndex Right) const
	{
		const FNode& A = Nodes[Heap[Left]];
		const FNode& B = Nodes[Heap[Right]];
		return A.Priority == B.Priority ? A.Ordinal < B.Ordinal : A.Priority < B.Priority;
	}

	void SwapHeap(FSlotIndex Left, FSlotIndex Right)
	{
		std::swap(Heap[Left], Heap[Right]);
		Nodes[Heap[Left]].HeapIndex = Left;
		Nodes[Heap[Right]].HeapIndex = Right;
	}

	void SiftUp(FSlotIndex Position)
	{
		while (Position != 0)
		{
			const FSlotIndex Parent = (Position - 1) / 2;
			if (!ComesBefore(Position, Parent))
			{
				break;
			}
			SwapHeap(Position, Parent);
			Position = Parent;
		}
	}

	void SiftDown(FSlotIndex Position)
	{
		const auto Size = static_cast<FSlotIndex>(Heap.size());
		while (Position < Size / 2)
		{
			FSlotIndex Child = Position * 2 + 1;
			const FSlotIndex Right = Child + 1;
			if (Right < Size && ComesBefore(Right, Child))
			{
				Child = Right;
			}
			if (!ComesBefore(Child, Position))
			{
				break;
			}
			SwapHeap(Child, Position);
			Position = Child;
		}
	}

	void Repair(FSlotIndex Position)
	{
		if (Position != 0 && ComesBefore(Position, (Position - 1) / 2))
		{
			SiftUp(Position);
		}
		else
		{
			SiftDown(Position);
		}
	}

	ERecycleOrder Order;
	FSlotIndex Count = 0;
	FSlotIndex Head = InvalidSlot;
	FSlotIndex Tail = InvalidSlot;
	std::uint64_t LastOrdinal = 0;
	std::vector<FNode> Nodes;
	std::vector<FSlotIndex> Heap;
};
}
