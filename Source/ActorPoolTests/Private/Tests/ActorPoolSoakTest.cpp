#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "HAL/PlatformMemory.h"
	#include "HAL/PlatformTime.h"
	#include "Misc/CommandLine.h"
	#include "Misc/Parse.h"
	#include "UObject/UObjectGlobals.h"

using ActorPool::Tests::FActorPoolTestWorld;
using ActorPool::Tests::MakeDefinition;

namespace
{
	class FActorPoolStressCommand final : public IAutomationLatentCommand
	{
	public:
		FActorPoolStressCommand(FAutomationTestBase& InTest, int32 DurationSeconds)
			: Test(InTest), EndsAt(FPlatformTime::Seconds() + DurationSeconds), InitialPhysicalBytes(FPlatformMemory::GetStats().UsedPhysical)
		{
			Active.Reserve(BurstSize);
		}

		bool Update() override
		{
			if (Iteration > 0 && FPlatformTime::Seconds() >= EndsAt)
			{
				Test.AddInfo(FString::Printf(TEXT("ActorPool soak: iterations=%d acquisitions=%lld destructions=%d world_replacements=%d gc_cycles=%d process_physical_start=%llu process_physical_end=%llu"),
					Iteration, Acquisitions, Destructions, Replacements, GarbageCollections, InitialPhysicalBytes,
					FPlatformMemory::GetStats().UsedPhysical));
				return true;
			}

			const bool bReplace = Iteration > 0 && Iteration % ReplacementInterval == 0;
			const FActorPoolHandle Obsolete = bReplace && !Active.IsEmpty() ? Active[0] : FActorPoolHandle{};
			if (!World || bReplace)
			{
				Active.Reset();
				World.Reset();
				World = MakeUnique<FActorPoolTestWorld>();
				UActorPoolSubsystem* Pool = World->GetPoolSubsystem();
				if (!Test.TestNotNull(TEXT("Soak game world has a pool subsystem"), Pool))
				{
					return true;
				}
				FActorPoolDefinition Definition = MakeDefinition();
				Definition.Options.MinCapacity = IdleSize;
				Definition.Options.MaxCapacity = BurstSize;
				Definition.Options.ShrinkDelaySec = 0.0;
				const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
				if (!Test.TestTrue(TEXT("Soak pool registers"), Registration.Succeeded()))
				{
					return true;
				}
				Id = Registration.Id;
				if (bReplace)
				{
					++Replacements;
					if (Obsolete.IsSet() && !Test.TestEqual(TEXT("World replacement invalidates an outstanding lease"), Pool->Release(Obsolete, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::WrongWorld))
					{
						return true;
					}
				}
			}

			UActorPoolSubsystem& Pool = *World->GetPoolSubsystem();
			Pool.GetWorld()->Tick(LEVELTICK_All, 1.0f / 60.0f);
			if (Iteration % DestructionInterval == 0 && !Active.IsEmpty())
			{
				const FActorPoolHandle Victim = Active.Pop(EAllowShrinking::No);
				AActor* Actor = Pool.Resolve(Victim);
				if (!Test.TestTrue(TEXT("External actor destruction invalidates the active lease"),
						Actor && Actor->Destroy() && !Pool.IsLeaseActive(Victim)))
				{
					return true;
				}
				++Destructions;
			}
			for (const FActorPoolHandle& Handle : Active)
			{
				if (!Test.TestEqual(TEXT("Soak releases each outstanding lease once"),
						Pool.Release(Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released))
				{
					return true;
				}
			}
			Active.Reset();

			const bool bBurst = (Iteration / BurstInterval) % 2 == 0;
			const int32 Desired = bBurst ? BurstSize : IdleSize;
			if (!bBurst && Pool.GetStats(Id).Live > IdleSize)
			{
				Test.TestTrue(TEXT("Idle retention work scheduled"), Pool.TrimIdle(Id, Pool.GetStats(Id).Live - IdleSize));
			}
			static_cast<void>(Pool.PrewarmImmediate(Id, Desired));
			for (int32 Index = 0; Index < Desired; ++Index)
			{
				const FActorPoolAcquireResult Result = Pool.Acquire(Id, {});
				if (!Test.TestTrue(TEXT("Reacquire during scheduled burst"), Result.Succeeded()))
				{
					return true;
				}
				Active.Add(Result.Handle);
				++Acquisitions;
			}
			if (Iteration > 0 && Iteration % GarbageInterval == 0)
			{
				CollectGarbage(RF_NoFlags);
				++GarbageCollections;
			}

			if (!Test.TestTrue(TEXT("Soak storage invariants hold"), Pool.ValidatePool(Id)) || !Test.TestEqual(TEXT("Active count matches the independently tracked handles"), Pool.GetStats(Id).Active, Active.Num()) || !Test.TestTrue(TEXT("Physical capacity stays bounded"), Pool.GetStats(Id).Live <= BurstSize))
			{
				return true;
			}
			++Iteration;
			return false;
		}

	private:
		static constexpr int32 BurstSize = 24;
		static constexpr int32 IdleSize = 8;
		static constexpr int32 BurstInterval = 8;
		static constexpr int32 DestructionInterval = 11;
		static constexpr int32 GarbageInterval = 40;
		static constexpr int32 ReplacementInterval = 80;
		FAutomationTestBase& Test;
		const double EndsAt;
		const uint64 InitialPhysicalBytes;
		TUniquePtr<FActorPoolTestWorld> World;
		FActorPoolId Id;
		TArray<FActorPoolHandle> Active;
		int32 Iteration = 0;
		int32 Destructions = 0;
		int32 Replacements = 0;
		int32 GarbageCollections = 0;
		int64 Acquisitions = 0;
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolSoakTest, "StressPooling.BurstReuse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::PerfFilter)

bool FActorPoolSoakTest::RunTest(const FString& Parameters)
{
	int32 DurationSeconds = 3;
	FParse::Value(FCommandLine::Get(), TEXT("ActorPoolStressSeconds="), DurationSeconds);
	if (!TestTrue(TEXT("Soak duration is between 1 and 3600 seconds"), DurationSeconds >= 1 && DurationSeconds <= 3600))
	{
		return false;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FActorPoolStressCommand(*this, DurationSeconds));
	return true;
}

#endif
