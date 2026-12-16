#include "ActorPoolBenchmarksOccupancy.h"

#include "ActorPoolBenchmarkMesh.h"
#include "ActorPoolSubsystem.h"
#include "Camera/CameraActor.h"
#include "Components/LightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "DynamicRHI.h"
#include "Engine/DirectionalLight.h"
#include "Engine/GameViewportClient.h"
#include "Engine/TargetPoint.h"
#include "Engine/TriggerBox.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "ImageUtils.h"
#include "Math/RandomStream.h"
#include "Misc/App.h"
#include "Misc/Build.h"
#include "Misc/CommandLine.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "RHIGlobals.h"
#include "RenderTimer.h"
#include "Serialization/JsonSerializer.h"
#include "UnrealClient.h"
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolOccupancyBenchmark, Log, All);

namespace ActorPool::Benchmarks
{
	namespace
	{
		constexpr int32 Capacity = 512;
		constexpr int32 ExchangesPerFrame = 8;
		constexpr int32 SampleFrames = 240;
		constexpr int32 GcInterval = 60;
		constexpr int32 MaxTrimFrames = 1200;
		constexpr int32 RenderWarmupFrames = 30;
	} // namespace

	bool FOccupancyRun::StartIfRequested()
	{
		const TCHAR* CommandLine = FCommandLine::Get();
		if (!FParse::Param(CommandLine, TEXT("ActorPoolOccupancyBenchmark")))
		{
			return false;
		}

		FString Actor;
		FString Mode;
		FParse::Value(CommandLine, TEXT("ActorPoolOccupancyActor="), Actor);
		FParse::Value(CommandLine, TEXT("ActorPoolOccupancyMode="), Mode);
		FParse::Value(CommandLine, TEXT("ActorPoolOccupancyPercent="), OccupancyPercent);
		FParse::Value(CommandLine, TEXT("ActorPoolOccupancySeed="), Seed);
		FParse::Value(CommandLine, TEXT("ActorPoolOccupancyOut="), OutputPath);
		if (Actor == TEXT("target"))
		{
			ActorClass = ATargetPoint::StaticClass();
		}
		else if (Actor == TEXT("trigger"))
		{
			ActorClass = ATriggerBox::StaticClass();
		}
		else if (Actor == TEXT("mesh"))
		{
			ActorClass = AActorPoolBenchmarkMesh::StaticClass();
			bRendered = true;
		}
		bWarm = Mode == TEXT("warm");
		if (!ActorClass || (!bWarm && Mode != TEXT("native")) || OutputPath.IsEmpty()
			|| (OccupancyPercent != 10 && OccupancyPercent != 50 && OccupancyPercent != 90 && OccupancyPercent != 100))
		{
			Finish(TEXT("Invalid occupancy benchmark actor, mode, occupancy, or output path"));
			return true;
		}
		OutputPath = FPaths::ConvertRelativePathToFull(OutputPath);
		Population = Capacity * OccupancyPercent / 100;
		Actors.SetNumZeroed(Population);
		Leases.SetNum(Population);
		Frames.Reserve(SampleFrames);
		Footprints.Reserve(4);
		WorldTick = FWorldDelegates::OnWorldTickStart.AddRaw(this, &FOccupancyRun::Tick);
		PostGc = FCoreUObjectDelegates::GetPostGarbageCollect().AddLambda([this] { ++GcCount; });
		return true;
	}

	void FOccupancyRun::Stop()
	{
		FWorldDelegates::OnWorldTickStart.Remove(WorldTick);
		FCoreUObjectDelegates::GetPostGarbageCollect().Remove(PostGc);
		UGameViewportClient::OnViewportRendered().Remove(ViewportRendered);
	}

	bool FOccupancyRun::Acquire(UWorld& World, UActorPoolSubsystem& Pool, int32 Slot, int32 Frame)
	{
		FRandomStream Random(static_cast<int32>(HashCombineFast(GetTypeHash(Seed), HashCombineFast(GetTypeHash(Slot), GetTypeHash(Frame)))));
		const FVector Position(200.0 * (Slot % 32) + Random.RandRange(0, 32),
			200.0 * (Slot / 32) + Random.RandRange(0, 32), 1000.0);
		const FTransform Transform(FRotator(0.0, Random.RandRange(0, 359), 0.0), Position);
		if (bWarm)
		{
			FActorPoolAcquireParams Params;
			Params.Transform = Transform;
			const FActorPoolAcquireResult Result = Pool.Acquire(PoolId, Params);
			if (!Result.Succeeded() || Pool.Resolve(Result.Handle) != Result.Actor)
			{
				return false;
			}
			Actors[Slot] = Result.Actor;
			Leases[Slot] = Result.Handle;
		}
		else
		{
			FActorSpawnParameters Spawn;
			Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Actors[Slot] = World.SpawnActor<AActor>(ActorClass, Transform, Spawn);
		}
		return Actors[Slot] && Actors[Slot]->GetActorTransform().Equals(Transform);
	}

	bool FOccupancyRun::Release(UActorPoolSubsystem& Pool, int32 Slot)
	{
		const bool bReleased = bWarm
			? Pool.Release(Leases[Slot], EActorPoolReleaseReason::Completed) == EActorPoolReleaseResult::Released && !Pool.Resolve(Leases[Slot])
			: Actors[Slot]->Destroy();
		Actors[Slot] = nullptr;
		return bReleased;
	}

	bool FOccupancyRun::CheckSteadyState(UActorPoolSubsystem& Pool) const
	{
		if (!bWarm)
		{
			return true;
		}
		const FActorPoolStats Stats = Pool.GetStats(PoolId);
		return Stats.Active == Population && Stats.Live == Capacity && Stats.Free == Capacity - Population && Stats.CreatedActors == Capacity
			&& Pool.ValidatePool(PoolId);
	}

	bool FOccupancyRun::SetUpRenderView(UWorld& World)
	{
		const AActorPoolBenchmarkMesh* Defaults = GetDefault<AActorPoolBenchmarkMesh>();
		const UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Defaults->GetRootComponent());
		APlayerController* Controller = World.GetFirstPlayerController();
		if (GUsingNullRHI || !GDynamicRHI || !Controller || !Mesh || !Mesh->GetStaticMesh())
		{
			return false;
		}

		ACameraActor* Camera = World.SpawnActor<ACameraActor>(FVector(3100.0, 1500.0, 5200.0), FRotator(-90.0, -90.0, 0.0));
		ADirectionalLight* Light = World.SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator(-70.0, -120.0, 0.0));
		if (!Camera || !Light)
		{
			return false;
		}
		Light->GetLightComponent()->SetMobility(EComponentMobility::Movable);
		Light->GetLightComponent()->SetIntensity(5000.0f);
		Controller->SetViewTarget(Camera);
		ViewportRendered = UGameViewportClient::OnViewportRendered().AddRaw(this, &FOccupancyRun::OnViewportRendered);
		return true;
	}

	void FOccupancyRun::OnViewportRendered(FViewport* Viewport)
	{
		if (bCaptureReceived || !Viewport || RenderSettleFrames <= RenderWarmupFrames
			|| (Phase != EPhase::Setup && Phase != EPhase::RenderWarmup))
		{
			return;
		}
		bCaptureReceived = true;
		bCaptureSucceeded = Phase == EPhase::Setup
			? CaptureRenderView(*Viewport, TEXT("baseline.png"), BaselineLitPixels)
			: CaptureRenderView(*Viewport, TEXT("active.png"), ActiveLitPixels);
	}

	bool FOccupancyRun::CaptureRenderView(FViewport& Viewport, const TCHAR* Filename, int32& LitPixels)
	{
		const FIntPoint Size = Viewport.GetSizeXY();
		TArray<FColor> Pixels;
		if (Size.X <= 0 || Size.Y <= 0 || !Viewport.ReadPixels(Pixels) || Pixels.Num() != Size.X * Size.Y
			|| (RenderSize != FIntPoint::ZeroValue && RenderSize != Size))
		{
			return false;
		}
		RenderSize = Size;
		for (FColor& Pixel : Pixels)
		{
			Pixel.A = 255;
			LitPixels += Pixel.R > 24 || Pixel.G > 24 || Pixel.B > 24 ? 1 : 0;
		}

		IFileManager::Get().MakeDirectory(*OutputPath, true);
		TArray64<uint8> Encoded;
		FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, Encoded);
		return !Encoded.IsEmpty() && FFileHelper::SaveArrayToFile(Encoded, *FPaths::Combine(OutputPath, Filename));
	}

	void FOccupancyRun::Snapshot(const TCHAR* Stage, UActorPoolSubsystem& Pool, int32 ActiveNative)
	{
		CollectGarbage(RF_NoFlags, true);
		const FActorPoolStats Stats = PoolId.IsSet() ? Pool.GetStats(PoolId) : FActorPoolStats{};
		const FPlatformMemoryStats Memory = FPlatformMemory::GetStats();
		Footprints.Add({ Stage, bWarm ? Stats.Active : ActiveNative, Stats.Free,
			bWarm ? Stats.Live : ActiveNative, Stats.EstimatedMetadataBytes, Memory.UsedPhysical, Memory.UsedVirtual });
	}

	void FOccupancyRun::Tick(UWorld* World, ELevelTick, float)
	{
		if (Phase == EPhase::Done || !World || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Standalone || !World->HasBegunPlay())
		{
			return;
		}
		UActorPoolSubsystem* Pool = World->GetSubsystem<UActorPoolSubsystem>();
		if (!Pool)
		{
			Finish(TEXT("ActorPool world subsystem unavailable"));
			return;
		}

		if (Phase == EPhase::Setup)
		{
			if (bRendered)
			{
				if (RenderSettleFrames == 0 && !SetUpRenderView(*World))
				{
					Finish(TEXT("Rendered occupancy requires a live RHI, camera, light and cooked mesh"));
					return;
				}
				++RenderSettleFrames;
				if (!bCaptureReceived)
				{
					return;
				}
				if (!bCaptureSucceeded)
				{
					Finish(TEXT("Could not read the initial rendered viewport"));
					return;
				}
			}
			Snapshot(TEXT("baseline"), *Pool, 0);
			if (bWarm)
			{
				FActorPoolDefinition Definition;
				Definition.ActorClass = ActorClass;
				Definition.ProfileName = TEXT("Benchmark.Occupancy");
				Definition.Options.MaxCapacity = Capacity;
				Definition.Options.ReserveSlots = Capacity;
				Definition.Options.ShrinkStep = Capacity;
				Definition.Options.ShrinkDelaySec = 0.0;
				Definition.Options.bAdaptiveTrim = false;
				PoolId = Pool->RegisterPool(Definition).Id;
				if (!PoolId.IsSet() || Pool->PrewarmImmediate(PoolId, Capacity, true, EActorPoolCreationBudget::LoadingOverride) != Capacity)
				{
					Finish(TEXT("Occupancy pool setup failed"));
					return;
				}
			}

			for (int32 Slot = 0; Slot < Population; ++Slot)
			{
				if (!Acquire(*World, *Pool, Slot, -1))
				{
					Finish(TEXT("Initial occupancy acquisition failed"));
					return;
				}
			}
			if (!CheckSteadyState(*Pool))
			{
				Finish(TEXT("Occupancy setup left invalid pool state"));
				return;
			}
			RenderSettleFrames = 0;
			bCaptureReceived = false;
			Phase = bRendered ? EPhase::RenderWarmup : EPhase::Steady;
			return;
		}

		if (Phase == EPhase::RenderWarmup)
		{
			++RenderSettleFrames;
			if (!bCaptureReceived)
			{
				return;
			}
			if (!bCaptureSucceeded || ActiveLitPixels - BaselineLitPixels < 100)
			{
				Finish(TEXT("Active mesh viewport did not show visible geometry"));
				return;
			}
			UGameViewportClient::OnViewportRendered().Remove(ViewportRendered);
			Phase = EPhase::Steady;
			return;
		}

		if (Phase == EPhase::Trim)
		{
			if (Pool->GetStats(PoolId).Live == 0)
			{
				Snapshot(TEXT("trimmed"), *Pool, 0);
				Finish();
			}
			else if (++TrimFrames > MaxTrimFrames)
			{
				Finish(TEXT("Occupancy pool could not trim all actors"));
			}
			return;
		}

		const double Now = FPlatformTime::Seconds();
		if (!Frames.IsEmpty())
		{
			Frames.Last().FrameMs = (Now - FrameStart) * 1000.0;
			Frames.Last().Collections = GcCount - GcAtFrameStart;
			if (bRendered)
			{
				Frames.Last().GameThreadMs = FPlatformTime::ToMilliseconds(GGameThreadTime);
				Frames.Last().RenderThreadMs = FPlatformTime::ToMilliseconds(GRenderThreadTime);
				Frames.Last().GpuMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
			}
		}
		if (Frames.Num() == SampleFrames)
		{
			if (!CheckSteadyState(*Pool))
			{
				Finish(TEXT("Occupancy exchanges left invalid pool state"));
				return;
			}
			Snapshot(TEXT("steady"), *Pool, Population);
			for (int32 Slot = 0; Slot < Population; ++Slot)
			{
				if (!Release(*Pool, Slot))
				{
					Finish(TEXT("Occupancy teardown release failed"));
					return;
				}
			}
			if (bWarm && (Pool->GetStats(PoolId).Free != Capacity || !Pool->ValidatePool(PoolId)))
			{
				Finish(TEXT("Occupancy release left invalid pool state"));
				return;
			}
			Snapshot(TEXT("released"), *Pool, 0);
			if (bWarm)
			{
				if (!Pool->TrimIdle(PoolId, Capacity))
				{
					Finish(TEXT("Occupancy pool trim could not be scheduled"));
					return;
				}
				Phase = EPhase::Trim;
			}
			else
			{
				Finish();
			}
			return;
		}

		const int32 Frame = Frames.Num();
		FrameStart = Now;
		GcAtFrameStart = GcCount;
		const int32 FirstSlot = (Frame * ExchangesPerFrame) % Population;
		for (int32 Index = 0; Index < ExchangesPerFrame; ++Index)
		{
			if (!Release(*Pool, (FirstSlot + Index) % Population))
			{
				Finish(TEXT("Occupancy exchange release failed"));
				return;
			}
		}
		for (int32 Index = 0; Index < ExchangesPerFrame; ++Index)
		{
			if (!Acquire(*World, *Pool, (FirstSlot + Index) % Population, Frame))
			{
				Finish(TEXT("Occupancy exchange acquire failed"));
				return;
			}
		}
		Exchanges += ExchangesPerFrame;
		FFrame& Sample = Frames.AddDefaulted_GetRef();
		Sample.ExchangeMs = (FPlatformTime::Seconds() - Now) * 1000.0;
		Sample.bForcedGc = (Frame + 1) % GcInterval == 0;
		if (Sample.bForcedGc)
		{
			CollectGarbage(RF_NoFlags, true);
		}
	}

	void FOccupancyRun::Finish(const TCHAR* Error)
	{
		Phase = EPhase::Done;
		bool bSuccess = Error == nullptr;
		if (!OutputPath.IsEmpty())
		{
			IFileManager::Get().MakeDirectory(*OutputPath, true);
			FString FrameCsv(TEXT("frame,exchanges,exchange_wall_ms,frame_wall_ms,gc_count,forced_gc,engine_game_thread_ms,engine_render_thread_ms,gpu_busy_ms\n"));
			for (int32 Index = 0; Index < Frames.Num(); ++Index)
			{
				const FFrame& Frame = Frames[Index];
				FrameCsv.Appendf(TEXT("%d,%d,%.7f,%.7f,%d,%d,%.7f,%.7f,%.7f\n"), Index, ExchangesPerFrame,
					Frame.ExchangeMs, Frame.FrameMs, Frame.Collections, Frame.bForcedGc ? 1 : 0,
					Frame.GameThreadMs, Frame.RenderThreadMs, Frame.GpuMs);
			}
			FString MemoryCsv(TEXT("stage,active,inactive,live,estimated_metadata_bytes,resident_bytes,private_commit_bytes\n"));
			for (const FFootprint& Footprint : Footprints)
			{
				MemoryCsv.Appendf(TEXT("%s,%d,%d,%d,%lld,%llu,%llu\n"), Footprint.Stage, Footprint.Active, Footprint.Inactive, Footprint.Live,
					static_cast<long long>(Footprint.MetadataBytes), static_cast<unsigned long long>(Footprint.ResidentBytes), static_cast<unsigned long long>(Footprint.PrivateBytes));
			}
			bSuccess &= FFileHelper::SaveStringToFile(FrameCsv, *FPaths::Combine(OutputPath, TEXT("frames.csv")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)
				&& FFileHelper::SaveStringToFile(MemoryCsv, *FPaths::Combine(OutputPath, TEXT("memory.csv")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
			const TSharedRef<FJsonObject> Metadata = MakeShared<FJsonObject>();
			Metadata->SetBoolField(TEXT("success"), bSuccess);
			Metadata->SetStringField(TEXT("error"), Error ? Error : TEXT(""));
			Metadata->SetStringField(TEXT("actor"), ActorClass ? ActorClass->GetName() : FString());
			Metadata->SetStringField(TEXT("mode"), bWarm ? TEXT("warm") : TEXT("native"));
			Metadata->SetStringField(TEXT("engine"), FEngineVersion::Current().ToString());
			Metadata->SetStringField(TEXT("configuration"), LexToString(FApp::GetBuildConfiguration()));
			Metadata->SetStringField(TEXT("cpu"), FPlatformMisc::GetCPUBrand());
			Metadata->SetStringField(TEXT("os"), FPlatformMisc::GetOSVersion());
			Metadata->SetNumberField(TEXT("capacity"), Capacity);
			Metadata->SetNumberField(TEXT("occupancy_percent"), OccupancyPercent);
			Metadata->SetNumberField(TEXT("active_population"), Population);
			Metadata->SetNumberField(TEXT("seed"), Seed);
			Metadata->SetNumberField(TEXT("frame_count"), Frames.Num());
			Metadata->SetNumberField(TEXT("exchanges"), Exchanges);
			if (bRendered)
			{
				Metadata->SetStringField(TEXT("rhi"), GDynamicRHI ? GDynamicRHI->GetName() : TEXT(""));
				Metadata->SetStringField(TEXT("gpu"), GRHIAdapterName);
				Metadata->SetNumberField(TEXT("viewport_width"), RenderSize.X);
				Metadata->SetNumberField(TEXT("viewport_height"), RenderSize.Y);
				Metadata->SetNumberField(TEXT("baseline_lit_pixels"), BaselineLitPixels);
				Metadata->SetNumberField(TEXT("active_lit_pixels"), ActiveLitPixels);
			}
			FString Json;
			bSuccess &= FJsonSerializer::Serialize(Metadata, TJsonWriterFactory<>::Create(&Json))
				&& FFileHelper::SaveStringToFile(Json, *FPaths::Combine(OutputPath, TEXT("metadata.json")));
		}
		if (bSuccess)
		{
			UE_LOG(LogActorPoolOccupancyBenchmark, Display, TEXT("Completed %d exchanges over %d frames"), Exchanges, Frames.Num());
		}
		else
		{
			UE_LOG(LogActorPoolOccupancyBenchmark, Error, TEXT("%s"), Error ? Error : TEXT("Could not write occupancy reports"));
		}
		FPlatformMisc::RequestExitWithStatus(!bSuccess, bSuccess ? 0 : 1, TEXT("ActorPool occupancy benchmark completed"));
	}
} // namespace ActorPool::Benchmarks
