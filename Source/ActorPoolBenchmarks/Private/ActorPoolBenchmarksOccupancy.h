#pragma once

#include "ActorPoolTypes.h"
#include "Engine/World.h"

class FViewport;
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
			RenderWarmup,
			Steady,
			Trim,
			Done
		};

		struct FFrame
		{
			double ExchangeMs = 0.0;
			double FrameMs = 0.0;
			double GameThreadMs = 0.0;
			double RenderThreadMs = 0.0;
			double GpuMs = 0.0;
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
		bool SetUpRenderView(UWorld& World);
		void OnViewportRendered(FViewport* Viewport);
		bool CaptureRenderView(FViewport& Viewport, const TCHAR* Filename, int32& LitPixels);
		void Snapshot(const TCHAR* Stage, UActorPoolSubsystem& Pool, int32 ActiveNative);
		void Tick(UWorld* World, ELevelTick, float);
		void Finish(const TCHAR* Error = nullptr);

		FDelegateHandle WorldTick;
		FDelegateHandle PostGc;
		FDelegateHandle ViewportRendered;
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
		bool bRendered = false;
		bool bCaptureReceived = false;
		bool bCaptureSucceeded = false;
		int32 RenderSettleFrames = 0;
		int32 BaselineLitPixels = 0;
		int32 ActiveLitPixels = 0;
		FIntPoint RenderSize = FIntPoint::ZeroValue;
	};
} // namespace ActorPool::Benchmarks
