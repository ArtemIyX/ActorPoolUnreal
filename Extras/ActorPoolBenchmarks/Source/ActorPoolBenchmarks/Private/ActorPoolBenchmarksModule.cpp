#include "ActorPoolBenchmarksDiagnostics.h"
#include "ActorPoolBenchmarksOccupancy.h"
#include "ActorPoolSubsystem.h"
#include "Dom/JsonObject.h"
#include "Engine/TargetPoint.h"
#include "Engine/TriggerBox.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Math/RandomStream.h"
#include "Misc/App.h"
#include "Misc/Build.h"
#include "Misc/CommandLine.h"
#include "Misc/EngineVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolBenchmarks, Log, All);

namespace
{
	constexpr int32 ModeCount = 3;
	constexpr int32 ArchetypeCount = 2;
	constexpr int32 MaxWaitFrames = 1200;

	enum class EMode : uint8
	{
		Native,
		Warm,
		Cold
	};

	const TCHAR* ModeName(EMode Mode)
	{
		switch (Mode)
		{
			case EMode::Native:
				return TEXT("native_spawn_destroy");
			case EMode::Warm:
				return TEXT("warm_acquire_release");
			case EMode::Cold:
				return TEXT("cold_prewarm");
		}
		return TEXT("invalid");
	}

	struct FSample
	{
		EMode Mode;
		int32 Archetype;
		int32 Repetition;
		int32 Order;
		int32 Group;
		double GameThreadMs;
		double FrameWallMs = 0.0;
		int32 GarbageCollections = 0;
	};

	struct FCase
	{
		TSubclassOf<AActor> ActorClass;
		FActorPoolId ColdPool;
		FActorPoolId WarmPool;
	};
} // namespace

class FActorPoolBenchmarksModule final : public IModuleInterface
{
public:
	void StartupModule() override
	{
		if (Diagnostics.StartIfRequested() || Occupancy.StartIfRequested())
		{
			return;
		}
		if (!FParse::Param(FCommandLine::Get(), TEXT("ActorPoolBenchmark")))
		{
			return;
		}
		FParse::Value(FCommandLine::Get(), TEXT("ActorPoolBenchmarkActors="), Actors);
		FParse::Value(FCommandLine::Get(), TEXT("ActorPoolBenchmarkGroups="), Groups);
		FParse::Value(FCommandLine::Get(), TEXT("ActorPoolBenchmarkRepetitions="), Repetitions);
		FParse::Value(FCommandLine::Get(), TEXT("ActorPoolBenchmarkSeed="), Seed);
		FParse::Value(FCommandLine::Get(), TEXT("ActorPoolBenchmarkOut="), OutputPath);
		if (Actors < 1 || Actors > 256 || Groups < 1 || Groups > 128 || Repetitions < 1 || Repetitions > 32)
		{
			Finish(TEXT("Invalid workload bounds"));
			return;
		}
		if (OutputPath.IsEmpty())
		{
			OutputPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ActorPoolBenchmarks"));
		}
		OutputPath = FPaths::ConvertRelativePathToFull(OutputPath);
		TickHandle = FWorldDelegates::OnWorldTickStart.AddRaw(this, &FActorPoolBenchmarksModule::Tick);
		GcHandle = FCoreUObjectDelegates::GetPostGarbageCollect().AddLambda([this] { ++GarbageCollections; });
	}

	void ShutdownModule() override
	{
		Diagnostics.Stop();
		Occupancy.Stop();
		FWorldDelegates::OnWorldTickStart.Remove(TickHandle);
		FCoreUObjectDelegates::GetPostGarbageCollect().Remove(GcHandle);
	}

private:
	bool Initialize(UActorPoolSubsystem& Pool)
	{
		Cases[0].ActorClass = ATargetPoint::StaticClass();
		Cases[1].ActorClass = ATriggerBox::StaticClass();
		for (FCase& Case : Cases)
		{
			FActorPoolDefinition Definition;
			Definition.ActorClass = Case.ActorClass;
			Definition.Options.MaxCapacity = Actors;
			Definition.Options.ReserveSlots = Actors;
			Definition.Options.ShrinkDelaySec = 0.0;
			Definition.Options.ShrinkStep = Actors;
			Definition.ProfileName = TEXT("Benchmark.Warm");
			Case.WarmPool = Pool.RegisterPool(Definition).Id;
			Definition.ProfileName = TEXT("Benchmark.Cold");
			Case.ColdPool = Pool.RegisterPool(Definition).Id;
			if (!Case.ColdPool.IsSet() || !Case.WarmPool.IsSet()
				|| Pool.PrewarmImmediate(Case.WarmPool, Actors, true, EActorPoolCreationBudget::LoadingOverride) != Actors)
			{
				return false;
			}
		}

		Params.SetNum(Actors);
		NativeActors.SetNum(Actors);
		Leases.SetNum(Actors);
		Samples.Reserve(ArchetypeCount * ModeCount * Groups * Repetitions);
		InitialPhysicalBytes = FPlatformMemory::GetStats().UsedPhysical;
		return true;
	}

	void BuildTransforms()
	{
		FRandomStream Stream(static_cast<int32>(HashCombineFast(GetTypeHash(Seed), HashCombineFast(GetTypeHash(Repetition), GetTypeHash(Group)))));
		for (int32 Index = 0; Index < Actors; ++Index)
		{
			const FVector Position(200.0 * (Index % 16) + Stream.RandRange(0, 32),
				200.0 * (Index / 16) + Stream.RandRange(0, 32), 1000.0);
			Params[Index].Transform = FTransform(FRotator(0.0, Stream.RandRange(0, 359), 0.0), Position);
		}
	}

	bool RunNative(UWorld& World, TSubclassOf<AActor> Class)
	{
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		for (int32 Index = 0; Index < Actors; ++Index)
		{
			AActor* Actor = World.SpawnActor<AActor>(Class, Params[Index].Transform, Spawn);
			if (!Actor || !Actor->GetActorTransform().Equals(Params[Index].Transform))
			{
				return false;
			}
			NativeActors[Index] = Actor;
		}
		for (AActor*& Actor : NativeActors)
		{
			if (!Actor->Destroy())
			{
				return false;
			}
			Actor = nullptr;
		}
		return true;
	}

	bool RunWarm(UActorPoolSubsystem& Pool, FActorPoolId Id)
	{
		for (int32 Index = 0; Index < Actors; ++Index)
		{
			const FActorPoolAcquireResult Result = Pool.Acquire(Id, Params[Index]);
			if (!Result.Succeeded() || !Result.Actor->GetActorTransform().Equals(Params[Index].Transform))
			{
				return false;
			}
			Leases[Index] = Result.Handle;
		}
		for (const FActorPoolHandle& Lease : Leases)
		{
			if (Pool.Release(Lease, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released)
			{
				return false;
			}
		}
		return true;
	}

	void Tick(UWorld* World, ELevelTick, float)
	{
		if (bFinished || !World || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Standalone
			|| !World->HasBegunPlay() || (BenchmarkWorld.IsValid() && BenchmarkWorld.Get() != World))
		{
			return;
		}
		UActorPoolSubsystem* Pool = World->GetSubsystem<UActorPoolSubsystem>();
		if (!Pool)
		{
			Finish(TEXT("ActorPool world subsystem unavailable"));
			return;
		}
		if (!BenchmarkWorld.IsValid())
		{
			BenchmarkWorld = World;
			if (!Initialize(*Pool))
			{
				Finish(TEXT("Could not register or prewarm benchmark pools"));
			}
			return;
		}

		const double Now = FPlatformTime::Seconds();
		const int32 GcAtFrameStart = GarbageCollections;
		if (bPendingFrame)
		{
			Samples.Last().FrameWallMs = (Now - PreviousFrameTime) * 1000.0;
			Samples.Last().GarbageCollections = GarbageCollections - PreviousGcCount;
			bPendingFrame = false;
		}

		if (PendingTrim.IsSet() && Pool->GetStats(PendingTrim).Live != 0)
		{
			if (++WaitFrames > MaxWaitFrames)
			{
				Finish(TEXT("Cold pool failed to drain under the configured scheduler budget"));
			}
			return;
		}
		PendingTrim = {};
		WaitFrames = 0;

		if (Archetype == ArchetypeCount)
		{
			Finish(nullptr);
			return;
		}

		const FCase& Case = Cases[Archetype];
		const EMode Mode = Order == 2 ? EMode::Cold : (Order + Repetition) % 2 == 0 ? EMode::Native
																					: EMode::Warm;
		BuildTransforms();
		if (Mode == EMode::Cold && !Pool->ReserveMetadata(Case.ColdPool, Actors))
		{
			Finish(TEXT("Cold metadata reserve failed"));
			return;
		}

		const double Start = FPlatformTime::Seconds();
		bool bSuccess = false;
		switch (Mode)
		{
			case EMode::Native:
				bSuccess = RunNative(*World, Case.ActorClass);
				break;
			case EMode::Warm:
				bSuccess = RunWarm(*Pool, Case.WarmPool);
				break;
			case EMode::Cold:
				bSuccess = Pool->PrewarmImmediate(Case.ColdPool, Actors, true, EActorPoolCreationBudget::LoadingOverride) == Actors;
				break;
		}
		const double Elapsed = (FPlatformTime::Seconds() - Start) * 1000.0;
		if (!bSuccess)
		{
			Finish(FString::Printf(TEXT("Workload failed in mode %s, archetype %d, repetition %d, group %d"), ModeName(Mode), Archetype, Repetition, Group));
			return;
		}

		Samples.Add({ Mode, Archetype, Repetition, Order, Group, Elapsed });
		PreviousFrameTime = Now;
		PreviousGcCount = GcAtFrameStart;
		bPendingFrame = true;

		if (Mode == EMode::Cold)
		{
			if (!Pool->TrimIdle(Case.ColdPool, Actors))
			{
				Finish(TEXT("Cold retirement could not be scheduled"));
				return;
			}
			PendingTrim = Case.ColdPool;
		}
		else if (Mode == EMode::Warm && Group == Groups - 1
			&& (Pool->GetStats(Case.WarmPool).Free != Actors || !Pool->ValidatePool(Case.WarmPool)))
		{
			Finish(TEXT("Warm sample left invalid pool state"));
			return;
		}

		if (++Group == Groups)
		{
			Group = 0;
			if (++Order == ModeCount)
			{
				Order = 0;
				if (++Repetition == Repetitions)
				{
					Repetition = 0;
					++Archetype;
				}
			}
		}
	}

	void Finish(const TCHAR* Error)
	{
		bFinished = true;
		const bool bSuccess = Error == nullptr;
		const FString Message = bSuccess ? TEXT("") : FString(Error);
		if (!OutputPath.IsEmpty())
		{
			IFileManager::Get().MakeDirectory(*OutputPath, true);
			FString Csv(TEXT("actor,mode,seed,repetition,mode_order,group,actors,game_thread_wall_ms,frame_wall_ms,gc_count\n"));
			for (const FSample& Sample : Samples)
			{
				const FString ActorName = Cases[Sample.Archetype].ActorClass->GetName();
				Csv.Appendf(TEXT("%s,%s,%d,%d,%d,%d,%d,%.7f,%.7f,%d\n"), *ActorName, ModeName(Sample.Mode), Seed, Sample.Repetition,
					Sample.Order, Sample.Group, Actors, Sample.GameThreadMs, Sample.FrameWallMs, Sample.GarbageCollections);
			}
			bool bWritten = FFileHelper::SaveStringToFile(Csv, *FPaths::Combine(OutputPath, TEXT("samples.csv")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
			const TSharedRef<FJsonObject> Metadata = MakeShared<FJsonObject>();
			Metadata->SetBoolField(TEXT("success"), bSuccess && bWritten);
			Metadata->SetStringField(TEXT("error"), Message);
			Metadata->SetStringField(TEXT("engine"), FEngineVersion::Current().ToString());
			Metadata->SetStringField(TEXT("configuration"), LexToString(FApp::GetBuildConfiguration()));
			Metadata->SetStringField(TEXT("platform"), FPlatformProperties::PlatformName());
			Metadata->SetStringField(TEXT("cpu"), FPlatformMisc::GetCPUBrand());
			Metadata->SetStringField(TEXT("os"), FPlatformMisc::GetOSVersion());
			Metadata->SetNumberField(TEXT("seed"), Seed);
			Metadata->SetNumberField(TEXT("actors_per_group"), Actors);
			Metadata->SetNumberField(TEXT("groups_per_mode"), Groups);
			Metadata->SetNumberField(TEXT("repetitions"), Repetitions);
			Metadata->SetNumberField(TEXT("samples"), Samples.Num());
			Metadata->SetNumberField(TEXT("initial_physical_bytes"), static_cast<double>(InitialPhysicalBytes));
			Metadata->SetNumberField(TEXT("final_physical_bytes"), static_cast<double>(FPlatformMemory::GetStats().UsedPhysical));
			FString Json;
			bWritten = FJsonSerializer::Serialize(Metadata, TJsonWriterFactory<>::Create(&Json)) && FFileHelper::SaveStringToFile(Json, *FPaths::Combine(OutputPath, TEXT("metadata.json")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) && bWritten;
			if (!bWritten)
			{
				UE_LOG(LogActorPoolBenchmarks, Error, TEXT("Failed to save benchmark reports in %s"), *OutputPath);
				FPlatformMisc::RequestExitWithStatus(false, 2, TEXT("ActorPoolBenchmarks write failed"));
				return;
			}
		}
		if (!bSuccess)
		{
			UE_LOG(LogActorPoolBenchmarks, Error, TEXT("%s"), *Message);
		}
		else
		{
			UE_LOG(LogActorPoolBenchmarks, Display, TEXT("Completed %d samples in %s"), Samples.Num(), *OutputPath);
		}
		FPlatformMisc::RequestExitWithStatus(false, bSuccess ? 0 : 1, TEXT("ActorPoolBenchmarks completed"));
	}

	void Finish(const FString& Error) { Finish(*Error); }

	FActorPoolBenchmarksDiagnostics Diagnostics;
	ActorPool::Benchmarks::FOccupancyRun Occupancy;
	FDelegateHandle TickHandle;
	FDelegateHandle GcHandle;
	TWeakObjectPtr<UWorld> BenchmarkWorld;
	FString OutputPath;
	FCase Cases[ArchetypeCount];
	FActorPoolId PendingTrim;
	TArray<FActorPoolAcquireParams> Params;
	TArray<AActor*> NativeActors;
	TArray<FActorPoolHandle> Leases;
	TArray<FSample> Samples;
	int32 Actors = 64;
	int32 Groups = 16;
	int32 Repetitions = 8;
	int32 Seed = 5489;
	int32 Archetype = 0;
	int32 Repetition = 0;
	int32 Order = 0;
	int32 Group = 0;
	int32 WaitFrames = 0;
	int32 GarbageCollections = 0;
	int32 PreviousGcCount = 0;
	double PreviousFrameTime = 0.0;
	uint64 InitialPhysicalBytes = 0;
	bool bPendingFrame = false;
	bool bFinished = false;
};

IMPLEMENT_MODULE(FActorPoolBenchmarksModule, ActorPoolBenchmarks)
