#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace ActorPool::Scheduling
{
	enum class EWork : uint8_t { Grow, Trim, Drain, Fence, Retire };
	enum class EPriority : uint8_t { Low, Normal, High };

	struct FReadyWork
	{
		uint32_t Pool = 0;
		EWork Kind = EWork::Grow;
		uint32_t Demand = 0;
		uint64_t Dispatch = 0;
	};

	class FFairReadyQueue
	{
	public:
		explicit FFairReadyQueue(uint32_t MaxPoolId) : Nodes(static_cast<size_t>(MaxPoolId) * Kinds)
		{
		}

		bool SetDemand(uint32_t Pool, EWork Kind, uint32_t Demand, EPriority Priority = EPriority::Normal)
		{
			if (!Valid(Pool, Kind) || static_cast<size_t>(Priority) >= Lanes.size())
			{
				return false;
			}
			const size_t Id = IdFor(Pool, Kind);
			auto& Node = Nodes[Id];
			if (Node.Queued && (Demand == 0 || Node.Priority != Priority))
			{
				Unlink(Id);
			}

			Node.Demand = Demand;
			Node.Priority = Priority;
			if (Node.Dispatch != 0)
			{
				Node.Replaced = true;
			}
			else if (Demand > 0 && !Node.Queued)
			{
				Link(Id);
			}
			return true;
		}

		bool Pop(FReadyWork& Out)
		{
			for (size_t Attempt = 0; Attempt < Order.size() && NextDispatch != 0; ++Attempt)
			{
				const size_t LaneIndex = static_cast<size_t>(Order[NextLane]);
				NextLane = (NextLane + 1) % Order.size();
				const size_t Id = Lanes[LaneIndex].Head;
				if (Id == None)
				{
					continue;
				}
				Unlink(Id);
				auto& Node = Nodes[Id];
				Node.Dispatch = NextDispatch++;
				Node.Replaced = false;
				Out = {static_cast<uint32_t>(Id / Kinds + 1), static_cast<EWork>(Id % Kinds), Node.Demand, Node.Dispatch};
				return true;
			}
			return false;
		}

		bool Complete(FReadyWork Work, bool Consumed)
		{
			if (!Valid(Work.Pool, Work.Kind) || Work.Dispatch == 0)
			{
				return false;
			}
			const size_t Id = IdFor(Work.Pool, Work.Kind);
			auto& Node = Nodes[Id];
			if (Node.Dispatch != Work.Dispatch)
			{
				return false;
			}

			Node.Dispatch = 0;
			if (Consumed && !Node.Replaced && Node.Demand > 0)
			{
				--Node.Demand;
			}
			if (Node.Demand > 0)
			{
				Link(Id);
			}
			return true;
		}

		size_t Count() const
		{
			return QueuedCount;
		}

	private:
		static constexpr size_t None = std::numeric_limits<size_t>::max();
		static constexpr size_t Kinds = static_cast<size_t>(EWork::Retire) + 1;
		static constexpr std::array Order{
			EPriority::High, EPriority::Normal, EPriority::High,
			EPriority::Low, EPriority::High, EPriority::Normal, EPriority::High
		};

		struct FNode
		{
			size_t Previous = None;
			size_t Next = None;
			uint64_t Dispatch = 0;
			uint32_t Demand = 0;
			EPriority Priority = EPriority::Normal;
			bool Queued = false;
			bool Replaced = false;
		};

		struct FLane
		{
			size_t Head = None;
			size_t Tail = None;
		};

		bool Valid(uint32_t Pool, EWork Kind) const
		{
			return Pool > 0 && Pool <= Nodes.size() / Kinds && static_cast<size_t>(Kind) < Kinds;
		}

		static size_t IdFor(uint32_t Pool, EWork Kind)
		{
			return static_cast<size_t>(Pool - 1) * Kinds + static_cast<size_t>(Kind);
		}

		void Link(size_t Id)
		{
			auto& Node = Nodes[Id];
			auto& Lane = Lanes[static_cast<size_t>(Node.Priority)];
			Node.Previous = Lane.Tail;
			Node.Next = None;
			Node.Queued = true;
			if (Lane.Tail != None)
			{
				Nodes[Lane.Tail].Next = Id;
			}
			else
			{
				Lane.Head = Id;
			}
			Lane.Tail = Id;
			++QueuedCount;
		}

		void Unlink(size_t Id)
		{
			auto& Node = Nodes[Id];
			auto& Lane = Lanes[static_cast<size_t>(Node.Priority)];
			if (Node.Previous == None)
			{
				Lane.Head = Node.Next;
			}
			else
			{
				Nodes[Node.Previous].Next = Node.Next;
			}
			if (Node.Next == None)
			{
				Lane.Tail = Node.Previous;
			}
			else
			{
				Nodes[Node.Next].Previous = Node.Previous;
			}
			Node.Queued = false;
			--QueuedCount;
		}

		std::vector<FNode> Nodes;
		std::array<FLane, 3> Lanes;
		size_t NextLane = 0;
		size_t QueuedCount = 0;
		uint64_t NextDispatch = 1;
	};
}
