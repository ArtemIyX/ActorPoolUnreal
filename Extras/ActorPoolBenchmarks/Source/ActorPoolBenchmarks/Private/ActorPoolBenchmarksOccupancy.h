#pragma once

#include "ActorPoolTypes.h"
#include "Engine/World.h"

class UActorPoolSubsystem;

namespace ActorPool::Benchmarks
{
	class FOccupancyRun
	{
	public:
		bool StartIfRequested();
		void Stop();

	private:
		enum class EPhase : uint8
		{
			Setup,
			Steady,
			Trim,
			Done
		};

		struct FFrame
		{
			double ExchangeMs = 0.0;
			double FrameMs = 0.0;
			int32 Collections = 0;
			bool bForcedGc = false;
		};

		struct FFootprint
		{
			const TCHAR* Stage;
			int32 Active;
			int32 Inactive;
			int32 Live;
			int64 MetadataBytes;
			uint64 ResidentBytes;
			uint64 PrivateBytes;
		};

		bool Acquire(UWorld& World, UActorPoolSubsystem& Pool, int32 Slot, int32 Frame);
		bool Release(UActorPoolSubsystem& Pool, int32 Slot);
		bool CheckSteadyState(UActorPoolSubsystem& Pool) const;
		void Snapshot(const TCHAR* Stage, UActorPoolSubsystem& Pool, int32 ActiveNative);
		void Tick(UWorld* World, ELevelTick, float);
		void Finish(const TCHAR* Error = nullptr);

		FDelegateHandle WorldTick;
		FDelegateHandle PostGc;
		FString OutputPath;
		TSubclassOf<AActor> ActorClass;
		FActorPoolId PoolId;
		TArray<AActor*> Actors;
		TArray<FActorPoolHandle> Leases;
		TArray<FFrame> Frames;
		TArray<FFootprint> Footprints;
		double FrameStart = 0.0;
		int32 GcCount = 0;
		int32 GcAtFrameStart = 0;
		int32 Seed = 5489;
		int32 OccupancyPercent = 0;
		int32 Population = 0;
		int32 TrimFrames = 0;
		int32 Exchanges = 0;
		EPhase Phase = EPhase::Setup;
		bool bWarm = false;
	};
} // namespace ActorPool::Benchmarks
