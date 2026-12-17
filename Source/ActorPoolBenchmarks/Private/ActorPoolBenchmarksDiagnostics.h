#pragma once

#include "Engine/World.h"

namespace ActorPool::Benchmarks
{
	inline constexpr int32 DiagnosticsPairs = 256;
	inline constexpr SIZE_T CanarySizes[]{ 44219, 44221, 44223, 44225 };
	inline constexpr const TCHAR* CanaryNames[]{ TEXT("off_start"), TEXT("off_end"), TEXT("on_start"), TEXT("on_end") };

	void AnalyzeDiagnostics();
} // namespace ActorPool::Benchmarks

class FActorPoolBenchmarksDiagnostics
{
public:
	bool StartIfRequested();
	void Stop();

private:
	void OnWorldTick(UWorld* World, ELevelTick, float);

	FDelegateHandle WorldTick;
	FDelegateHandle EngineInit;
	bool bCompleted = false;
};
