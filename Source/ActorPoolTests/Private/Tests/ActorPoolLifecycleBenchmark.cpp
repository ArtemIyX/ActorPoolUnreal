#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "ActorPoolAutomationFixture.h"
#include "ActorPoolSettings.h"
#include "HAL/PlatformTime.h"

using ActorPool::Tests::FActorPoolTestWorld;
using ActorPool::Tests::MakeDefinition;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolLifecycleBenchmark, "PerfPooling.EquivalentActorLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::PerfFilter)

bool FActorPoolLifecycleBenchmark::RunTest(const FString& Parameters)
{
	constexpr int32 Repeats = 8;
	constexpr int32 GroupCount = 16;
	constexpr int32 OperationsPerGroup = 64;
	constexpr int32 ColdActors = 32;
	TGuardValue SpawnLimit(GetMutableDefault<UActorPoolSettings>()->MaxSpawnsPerFrame, ColdActors * Repeats + 1);
	FActorPoolTestWorld TestWorld;
	UActorPoolSubsystem* Pool = TestWorld.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}
	UWorld& World = *Pool->GetWorld();

	const FActorPoolRegistrationResult Warm = Pool->RegisterPool(MakeDefinition());
	if (!TestTrue(TEXT("Warm pool registers"), Warm.Succeeded()) ||
		!TestEqual(TEXT("One actor is warmed for the sequential workload"), Pool->PrewarmImmediate(Warm.Id, 1), 1))
	{
		return false;
	}
	FActorSpawnParameters NativeSpawn;
	NativeSpawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	const auto Native = [&](const FTransform& Transform)
	{
		AActor* Actor = World.SpawnActor<ATargetPoint>(Transform.GetLocation(), Transform.Rotator(), NativeSpawn);
		return Actor && Actor->Destroy();
	};
	const auto Pooled = [&](const FTransform& Transform)
	{
		FActorPoolAcquireParams Params;
		Params.Transform = Transform;
		const FActorPoolAcquireResult Result = Pool->Acquire(Warm.Id, Params);
		return Result.Succeeded() && Pool->Release(Result.Handle, EActorPoolReleaseReason::Completed) == EActorPoolReleaseResult::Released;
	};
	const auto TransformFor = [](int32 Operation)
	{
		// Inert TargetPoints exercise the same placement sequence without overlap reactions.
		return FTransform(FVector(100.0 * (Operation % 8), 100.0 * ((Operation / 8) % 8), 100.0));
	};
	for (int32 Index = 0; Index < OperationsPerGroup; ++Index)
	{
		const FTransform Transform = TransformFor(Index);
		if (!TestTrue(TEXT("Both workload paths warm up successfully"), Native(Transform) && Pooled(Transform)))
		{
			return false;
		}
	}

	TArray<double> NativeSamples;
	TArray<double> WarmSamples;
	TArray<double> ColdSamples;
	NativeSamples.Reserve(Repeats * GroupCount);
	WarmSamples.Reserve(Repeats * GroupCount);
	ColdSamples.Reserve(Repeats);
	const auto Measure = [&](TFunctionRef<bool(const FTransform&)> RunActor, TArray<double>& Samples)
	{
		for (int32 Group = 0; Group < GroupCount; ++Group)
		{
			const double Start = FPlatformTime::Seconds();
			for (int32 Index = 0; Index < OperationsPerGroup; ++Index)
			{
				if (!RunActor(TransformFor(Group * OperationsPerGroup + Index)))
				{
					return false;
				}
			}
			Samples.Add((FPlatformTime::Seconds() - Start) * 1.0e6 / OperationsPerGroup);
		}
		return true;
	};

	for (int32 Repeat = 0; Repeat < Repeats; ++Repeat)
	{
		const bool bMeasured = Repeat % 2 == 0
			? Measure(Native, NativeSamples) && Measure(Pooled, WarmSamples)
			: Measure(Pooled, WarmSamples) && Measure(Native, NativeSamples);
		if (!TestTrue(TEXT("Both matched paths complete measured workload"), bMeasured))
		{
			return false;
		}

		FActorPoolDefinition ColdDefinition = MakeDefinition();
		ColdDefinition.ProfileName = FName(*FString::Printf(TEXT("BenchmarkCold%d"), Repeat));
		ColdDefinition.Options.MaxCapacity = ColdActors;
		ColdDefinition.Options.ReserveSlots = ColdActors;
		const FActorPoolRegistrationResult Cold = Pool->RegisterPool(ColdDefinition);
		if (!TestTrue(TEXT("Empty cold pool with reserved metadata"), Cold.Succeeded()))
		{
			return false;
		}
		const double Start = FPlatformTime::Seconds();
		const int32 Created = Pool->PrewarmImmediate(Cold.Id, ColdActors);
		ColdSamples.Add((FPlatformTime::Seconds() - Start) * 1.0e6 / ColdActors);
		if (!TestEqual(TEXT("Cold prewarm completed the requested batch"), Created, ColdActors))
		{
			return false;
		}
	}

	const auto Print = [this](const TCHAR* Mode, TArray<double>& Samples, int32 SampleOperations)
	{
		for (int32 Index = 0; Index < Samples.Num(); ++Index)
		{
			AddInfo(FString::Printf(TEXT("ActorPoolBenchmarkSample,%s,%d,%d,%.5f"),
				Mode, Index, SampleOperations, Samples[Index]));
		}
		Samples.Sort();
		const int32 P95 = FMath::CeilToInt(0.95 * Samples.Num()) - 1;
		AddInfo(FString::Printf(TEXT("ActorPoolBenchmarkSummary,%s,%d,p50_us=%.5f,p95_us=%.5f,max_us=%.5f"),
			Mode, Samples.Num(), Samples[Samples.Num() / 2], Samples[P95], Samples.Last()));
	};
	AddInfo(TEXT("ActorPoolBenchmarkSample,mode,sample,operations,microseconds_per_operation"));
	Print(TEXT("native_spawn_destroy"), NativeSamples, OperationsPerGroup);
	Print(TEXT("warm_acquire_release"), WarmSamples, OperationsPerGroup);
	Print(TEXT("cold_prewarm"), ColdSamples, ColdActors);
	return true;
}

#endif
