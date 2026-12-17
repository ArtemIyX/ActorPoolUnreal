#include "ActorPoolBenchmarksDiagnostics.h"

#include "ActorPoolSubsystem.h"
#include "Dom/JsonObject.h"
#include "Engine/TargetPoint.h"
#include "Engine/World.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "ProfilingDebugging/MemoryTrace.h"
#include "ProfilingDebugging/TraceAuxiliary.h"
#include "Serialization/JsonSerializer.h"
#include "Trace/Trace.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolBenchmarkDiagnostics, Log, All);

namespace
{
	using namespace ActorPool::Benchmarks;

	void ExitDiagnostics(bool bSuccess, const TCHAR* Message)
	{
		if (bSuccess)
		{
			UE_LOG(LogActorPoolBenchmarkDiagnostics, Display, TEXT("%s"), Message);
		}
		else
		{
			UE_LOG(LogActorPoolBenchmarkDiagnostics, Error, TEXT("%s"), Message);
		}
		// Win64's graceful game exit does not propagate a nonzero status.
		FPlatformMisc::RequestExitWithStatus(!bSuccess, bSuccess ? 0 : 1, Message);
	}

#if UE_MEMORY_TRACE_ENABLED && CPUPROFILERTRACE_ENABLED
	bool RunPairs(UActorPoolSubsystem& Pool, FActorPoolId Id, int32 Count, AActor*& Physical)
	{
		const FActorPoolAcquireParams Params;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FActorPoolAcquireResult Result = Pool.Acquire(Id, Params);
			if (!Result.Succeeded() || (Physical && Result.Actor != Physical) || Pool.Resolve(Result.Handle) != Result.Actor)
			{
				return false;
			}
			Physical = Result.Actor;
			if (Pool.Release(Result.Handle, EActorPoolReleaseReason::Completed) != EActorPoolReleaseResult::Released
				|| Pool.Resolve(Result.Handle))
			{
				return false;
			}
		}
		return true;
	}

	bool CheckCounts(UActorPoolSubsystem& Pool, FActorPoolId Id, const FActorPoolStats& Before)
	{
		const FActorPoolStats After = Pool.GetStats(Id);
		return After.WarmAcquisitions - Before.WarmAcquisitions == DiagnosticsPairs
			&& After.ReleaseSuccesses - Before.ReleaseSuccesses == DiagnosticsPairs
			&& After.CreatedActors == Before.CreatedActors && After.Free == 1 && After.Active == 0
			&& Pool.ValidatePool(Id);
	}
#endif
} // namespace

bool FActorPoolBenchmarksDiagnostics::StartIfRequested()
{
	const TCHAR* CommandLine = FCommandLine::Get();
	if (FParse::Param(CommandLine, TEXT("ActorPoolDiagnosticsAnalyze")))
	{
#if WITH_EDITOR
		EngineInit = FCoreDelegates::OnPostEngineInit.AddStatic(&ActorPool::Benchmarks::AnalyzeDiagnostics);
#else
		ExitDiagnostics(false, TEXT("ActorPool allocation analysis requires an Editor build"));
#endif
		return true;
	}

	if (FParse::Param(CommandLine, TEXT("ActorPoolDiagnosticsProbe")))
	{
#if UE_MEMORY_TRACE_ENABLED && CPUPROFILERTRACE_ENABLED
		WorldTick = FWorldDelegates::OnWorldTickStart.AddRaw(this, &FActorPoolBenchmarksDiagnostics::OnWorldTick);
#else
		ExitDiagnostics(false, TEXT("ActorPool allocation probe requires memory and CPU tracing support"));
#endif
		return true;
	}
	return false;
}

void FActorPoolBenchmarksDiagnostics::Stop()
{
	FWorldDelegates::OnWorldTickStart.Remove(WorldTick);
	FCoreDelegates::OnPostEngineInit.Remove(EngineInit);
}

void FActorPoolBenchmarksDiagnostics::OnWorldTick(UWorld* World, ELevelTick, float)
{
#if UE_MEMORY_TRACE_ENABLED && CPUPROFILERTRACE_ENABLED
	if (bCompleted || !World || World->WorldType != EWorldType::Game || World->GetNetMode() != NM_Standalone || !World->HasBegunPlay())
	{
		return;
	}
	bCompleted = true;

	FString Output;
	bool bCsvCapturing = false;
	#if CSV_PROFILER
	bCsvCapturing = FCsvProfiler::Get()->IsCapturing();
	#endif
	if (!FParse::Value(FCommandLine::Get(), TEXT("ActorPoolDiagnosticsReport="), Output)
		|| !FTraceAuxiliary::IsConnected() || !MemAllocChannel || CpuChannel || bCsvCapturing)
	{
		ExitDiagnostics(false, TEXT("Probe requires an output path, memory capture, and CPU/CSV diagnostics off initially"));
		return;
	}

	UActorPoolSubsystem* Pool = World->GetSubsystem<UActorPoolSubsystem>();
	if (!Pool)
	{
		ExitDiagnostics(false, TEXT("ActorPool world subsystem unavailable"));
		return;
	}
	FActorPoolDefinition Definition;
	Definition.ActorClass = ATargetPoint::StaticClass();
	Definition.ProfileName = TEXT("AllocationDiagnostics");
	Definition.Options.MaxCapacity = 1;
	Definition.Options.ReserveSlots = 1;
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
	AActor* Physical = nullptr;
	if (!Registration.Succeeded() || Pool->PrewarmImmediate(Registration.Id, 1) != 1
		|| !RunPairs(*Pool, Registration.Id, 32, Physical))
	{
		ExitDiagnostics(false, TEXT("ActorPool diagnostics prewarm failed"));
		return;
	}

	const FActorPoolStats BeforeOff = Pool->GetStats(Registration.Id);
	void* Canaries[4]{};
	Canaries[0] = FMemory::Malloc(CanarySizes[0]);
	const bool bOffSucceeded = RunPairs(*Pool, Registration.Id, DiagnosticsPairs, Physical);
	Pool->Tick(0.0f);
	Canaries[1] = FMemory::Malloc(CanarySizes[1]);
	const bool bOffValid = bOffSucceeded && CheckCounts(*Pool, Registration.Id, BeforeOff);

	UE::Trace::ToggleChannel(TEXT("cpu"), true);
	const bool bCpuEnabled = !!CpuChannel;
	const bool bOnPrimed = RunPairs(*Pool, Registration.Id, 32, Physical);
	const FActorPoolStats BeforeOn = Pool->GetStats(Registration.Id);
	Canaries[2] = FMemory::Malloc(CanarySizes[2]);
	const bool bOnSucceeded = RunPairs(*Pool, Registration.Id, DiagnosticsPairs, Physical);
	Pool->Tick(0.0f);
	Canaries[3] = FMemory::Malloc(CanarySizes[3]);
	const bool bOnValid = bCpuEnabled && bOnPrimed && bOnSucceeded && CheckCounts(*Pool, Registration.Id, BeforeOn);
	UE::Trace::ToggleChannel(TEXT("cpu"), false);

	const bool bSuccess = bOffValid && bOnValid;
	const TSharedRef<FJsonObject> Values = MakeShared<FJsonObject>();
	Values->SetBoolField(TEXT("lease_semantics_passed"), bSuccess);
	Values->SetBoolField(TEXT("cpu_off_at_start"), true);
	Values->SetBoolField(TEXT("csv_capture"), bCsvCapturing);
	Values->SetBoolField(TEXT("cpu_on_control"), bCpuEnabled);
	Values->SetNumberField(TEXT("pairs_per_mode"), DiagnosticsPairs);
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Canaries); ++Index)
	{
		Values->SetStringField(CanaryNames[Index], FString::Printf(TEXT("%llu"), static_cast<unsigned long long>(reinterpret_cast<UPTRINT>(Canaries[Index]))));
		FMemory::Free(Canaries[Index]);
	}
	FString Json;
	const bool bSaved = FJsonSerializer::Serialize(Values, TJsonWriterFactory<>::Create(&Json)) && FFileHelper::SaveStringToFile(Json, *Output);
	FTraceAuxiliary::Stop();
	ExitDiagnostics(bSuccess && bSaved, bSuccess && bSaved ? TEXT("ActorPool diagnostics probe completed") : TEXT("ActorPool diagnostics probe failed"));
#endif
}
