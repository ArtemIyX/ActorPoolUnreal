#include "LegacyBenchmarkActors.h"

#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, ActorPoolLegacyBench)

void ALegacyBenchmarkTarget::ActivatePoolActor_Implementation(AAbstractActorPool*)
{
	if (USceneComponent* Root = GetRootComponent())
	{
		Root->SetHiddenInGame(false);
	}
	SetActorEnableCollision(GetDefault<ATargetPoint>()->GetActorEnableCollision());
	SetActorHiddenInGame(false);
}

void ALegacyBenchmarkTarget::DeActivePoolActor_Implementation()
{
	SetActorEnableCollision(false);
	SetActorHiddenInGame(true);
	if (USceneComponent* Root = GetRootComponent())
	{
		Root->SetHiddenInGame(true);
	}
}

void ALegacyBenchmarkTarget::RequestReturn_Implementation()
{
}

ALegacyBenchmarkPool::ALegacyBenchmarkPool()
{
	bInitializePool = false;
}

void ALegacyBenchmarkPool::Prewarm(int32 Count)
{
	PoolSize = Count;
	InitializePool();
}

AActor* ALegacyBenchmarkPool::MakeActor_Implementation()
{
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	return GetWorld()->SpawnActor<ALegacyBenchmarkTarget>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
}

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLegacyActorLifecycleBenchmark, "PerfPooling.LegacyActorLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::PerfFilter)

bool FLegacyActorLifecycleBenchmark::RunTest(const FString&)
{
	constexpr int32 Repeats = 8;
	constexpr int32 GroupCount = 16;
	constexpr int32 OperationsPerGroup = 64;
	constexpr int32 ColdActors = 32;

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World))
	{
		return false;
	}
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT
	{
		World->EndPlay(EEndPlayReason::Quit);
		World->BeginTearingDown();
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	World->GetWorldSettings()->NotifyBeginPlay();

	ALegacyBenchmarkPool* Warm = World->SpawnActor<ALegacyBenchmarkPool>();
	if (!TestNotNull(TEXT("Legacy manager"), Warm))
	{
		return false;
	}
	Warm->Prewarm(1);
	if (!TestEqual(TEXT("One actor is warmed for the sequential workload"), Warm->GetPoolNum(), 1))
	{
		return false;
	}

	FActorSpawnParameters NativeSpawn;
	NativeSpawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	const auto Native = [&](const FTransform& Transform) {
		AActor* Actor = World->SpawnActor<ALegacyBenchmarkTarget>(Transform.GetLocation(), Transform.Rotator(), NativeSpawn);
		return Actor && Actor->Destroy();
	};
	const auto Pooled = [&](const FTransform& Transform) {
		AActor* Actor = Warm->GetActorFromPool();
		if (!IsValid(Actor))
		{
			return false;
		}
		const bool bPlaced = Actor->SetActorTransform(Transform, false, nullptr, ETeleportType::TeleportPhysics);
		Warm->ReturnActor(Actor);
		return bPlaced;
	};
	const auto TransformFor = [](int32 Operation) {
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
	const auto Measure = [&](TFunctionRef<bool(const FTransform&)> RunActor, TArray<double>& Samples) {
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

		ALegacyBenchmarkPool* Cold = World->SpawnActor<ALegacyBenchmarkPool>();
		if (!TestNotNull(TEXT("Empty cold legacy manager"), Cold))
		{
			return false;
		}
		const double Start = FPlatformTime::Seconds();
		Cold->Prewarm(ColdActors);
		ColdSamples.Add((FPlatformTime::Seconds() - Start) * 1.0e6 / ColdActors);
		if (!TestEqual(TEXT("Cold prewarm completed the requested batch"), Cold->GetPoolNum(), ColdActors))
		{
			return false;
		}
	}
	TestEqual(TEXT("Warm manager retained exactly one physical actor"), Warm->GetPoolNum(), 1);
	TestEqual(TEXT("No active legacy actors remained"), Warm->GetActiveNum(), 0);

	const auto Print = [this](const TCHAR* Mode, const TArray<double>& Samples, int32 SampleOperations) {
		for (int32 Index = 0; Index < Samples.Num(); ++Index)
		{
			AddInfo(FString::Printf(TEXT("ActorPoolBenchmarkSample,%s,%d,%d,%.5f"),
				Mode, Index, SampleOperations, Samples[Index]));
		}
	};
	Print(TEXT("legacy_native_spawn_destroy"), NativeSamples, OperationsPerGroup);
	Print(TEXT("legacy_warm_acquire_release"), WarmSamples, OperationsPerGroup);
	Print(TEXT("legacy_cold_prewarm"), ColdSamples, ColdActors);
	return true;
}

#endif
