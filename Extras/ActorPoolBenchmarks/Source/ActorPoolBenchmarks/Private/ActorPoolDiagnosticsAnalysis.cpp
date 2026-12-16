#include "ActorPoolBenchmarksDiagnostics.h"

#if WITH_EDITOR
	#include "Dom/JsonObject.h"
	#include "HAL/PlatformMisc.h"
	#include "HAL/PlatformProcess.h"
	#include "HAL/PlatformTime.h"
	#include "Misc/CommandLine.h"
	#include "Misc/FileHelper.h"
	#include "Misc/Parse.h"
	#include "Modules/ModuleManager.h"
	#include "Serialization/JsonSerializer.h"
	#include "TraceServices/AnalysisService.h"
	#include "TraceServices/ITraceServicesModule.h"
	#include "TraceServices/Model/AllocationsProvider.h"
	#include "TraceServices/Model/AnalysisSession.h"

DEFINE_LOG_CATEGORY_STATIC(LogActorPoolDiagnosticsAnalysis, Log, All);

namespace ActorPool::Benchmarks
{
	namespace
	{
		using TraceServices::IAllocationsProvider;

		struct FAllocationEvent
		{
			uint64 Address;
			uint64 Size;
			uint32 Index;
			uint32 Thread;
			bool bWasFreed;
		};

		bool ReadEvents(const TraceServices::IAnalysisSession& Session, TArray<FAllocationEvent>& Events)
		{
			Session.BeginRead();
			const IAllocationsProvider* Provider = TraceServices::ReadAllocationsProvider(Session);
			const double EndTime = Session.GetDurationSeconds();
			Session.EndRead();
			if (!Provider)
			{
				return false;
			}

			const IAllocationsProvider::FQueryParams Query{ IAllocationsProvider::EQueryRule::AaB, 0.0, EndTime + 1.0, 0.0, 0.0 };
			const auto Handle = Provider->StartQuery(Query);
			if (!Handle)
			{
				return false;
			}

			const double Deadline = FPlatformTime::Seconds() + 30.0;
			while (FPlatformTime::Seconds() < Deadline)
			{
				const IAllocationsProvider::FQueryStatus Status = Provider->PollQuery(Handle);
				for (IAllocationsProvider::FQueryResult Result = Status.NextResult(); Result; Result = Status.NextResult())
				{
					for (uint32 Index = 0; Index < Result->Num(); ++Index)
					{
						const IAllocationsProvider::FAllocation* Event = Result->Get(Index);
						if (!Event->IsHeap() && !Event->IsSwap())
						{
							Events.Add({ Event->GetAddress(), Event->GetSize(), Event->GetStartEventIndex(), Event->GetAllocThreadId(), FMath::IsFinite(Event->GetEndTime()) });
						}
					}
				}
				if (Status.Status == IAllocationsProvider::EQueryStatus::Done)
				{
					return true;
				}
				if (Status.Status == IAllocationsProvider::EQueryStatus::Unknown)
				{
					return false;
				}
				if (Status.Status == IAllocationsProvider::EQueryStatus::Working)
				{
					FPlatformProcess::SleepNoStats(0.001f);
				}
			}
			Provider->CancelQuery(Handle);
			return false;
		}

		bool CountWindows(const TArray<FAllocationEvent>& Events, const FJsonObject& Probe, uint32& OffCount, uint32& OnCount)
		{
			const FAllocationEvent* Anchors[UE_ARRAY_COUNT(CanaryNames)]{};
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Anchors); ++Index)
			{
				FString Address;
				if (!Probe.TryGetStringField(CanaryNames[Index], Address))
				{
					return false;
				}
				const uint64 Pointer = FCString::Strtoui64(*Address, nullptr, 10);
				for (const FAllocationEvent& Event : Events)
				{
					if (Event.Address == Pointer && Event.Size == CanarySizes[Index] && Event.bWasFreed)
					{
						if (Anchors[Index])
						{
							return false;
						}
						Anchors[Index] = &Event;
					}
				}
				if (!Anchors[Index] || (Index > 0 && (Anchors[Index - 1]->Index >= Anchors[Index]->Index || Anchors[0]->Thread != Anchors[Index]->Thread)))
				{
					return false;
				}
			}

			for (const FAllocationEvent& Event : Events)
			{
				if (Event.Thread == Anchors[0]->Thread)
				{
					OffCount += Event.Index > Anchors[0]->Index && Event.Index < Anchors[1]->Index ? 1u : 0u;
					OnCount += Event.Index > Anchors[2]->Index && Event.Index < Anchors[3]->Index ? 1u : 0u;
				}
			}
			return true;
		}
	} // namespace

	void AnalyzeDiagnostics()
	{
		const TCHAR* CommandLine = FCommandLine::Get();
		FString Input, ProbePath, Output, ProbeText;
		TSharedPtr<FJsonObject> Probe;
		const bool bInputs = FParse::Value(CommandLine, TEXT("ActorPoolTraceInput="), Input)
			&& FParse::Value(CommandLine, TEXT("ActorPoolDiagnosticsReport="), ProbePath)
			&& FParse::Value(CommandLine, TEXT("ActorPoolDiagnosticsAnalysis="), Output)
			&& FFileHelper::LoadFileToString(ProbeText, *ProbePath)
			&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ProbeText), Probe) && Probe.IsValid();
		if (!bInputs)
		{
			UE_LOG(LogActorPoolDiagnosticsAnalysis, Error, TEXT("Allocation analysis requires trace, probe report, and output paths"));
			FPlatformMisc::RequestExitWithStatus(true, 1, TEXT("ActorPool diagnostics analysis arguments"));
			return;
		}

		ITraceServicesModule& TraceModule = FModuleManager::LoadModuleChecked<ITraceServicesModule>(TEXT("TraceServices"));
		const TSharedPtr<const TraceServices::IAnalysisSession> Session = TraceModule.GetAnalysisService()->StartAnalysis(*Input);
		if (Session)
		{
			Session->Wait();
		}
		TArray<FAllocationEvent> Events;
		uint32 OffCount = 0;
		uint32 OnCount = 0;
		const bool bCanaries = Session && ReadEvents(*Session, Events) && CountWindows(Events, *Probe, OffCount, OnCount);
		const bool bSemantics = Probe->GetBoolField(TEXT("lease_semantics_passed")) && Probe->GetBoolField(TEXT("cpu_off_at_start"))
			&& Probe->GetBoolField(TEXT("cpu_on_control")) && !Probe->GetBoolField(TEXT("csv_capture"))
			&& Probe->GetNumberField(TEXT("pairs_per_mode")) == DiagnosticsPairs;
		const bool bPassed = bCanaries && bSemantics && OffCount == 0;
		const TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
		Report->SetBoolField(TEXT("passed"), bPassed);
		Report->SetBoolField(TEXT("all_canaries_detected"), bCanaries);
		Report->SetBoolField(TEXT("lease_semantics_passed"), bSemantics);
		Report->SetNumberField(TEXT("off_game_thread_allocation_events"), OffCount);
		Report->SetNumberField(TEXT("on_game_thread_allocation_events"), OnCount);
		Report->SetNumberField(TEXT("pairs_per_mode"), DiagnosticsPairs);
		Report->SetNumberField(TEXT("trace_allocation_events"), Events.Num());
		FString Json;
		const bool bSaved = FJsonSerializer::Serialize(Report, TJsonWriterFactory<>::Create(&Json)) && FFileHelper::SaveStringToFile(Json, *Output);
		UE_LOG(LogActorPoolDiagnosticsAnalysis, Display, TEXT("ActorPool diagnostics analysis: canaries=%d semantics=%d off=%u on=%u"), bCanaries, bSemantics, OffCount, OnCount);
		// Win64's graceful game exit does not propagate a nonzero status.
		const bool bSuccess = bPassed && bSaved;
		FPlatformMisc::RequestExitWithStatus(!bSuccess, bSuccess ? 0 : 1, TEXT("ActorPool diagnostics analysis completed"));
	}
} // namespace ActorPool::Benchmarks

#endif
