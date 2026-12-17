#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolProfile.h"
	#include "ActorPoolSettings.h"
	#include "GameFramework/PlayerState.h"
	#include "HAL/PlatformTime.h"
	#include "Templates/UnrealTemplate.h"
	#include "UObject/UObjectGlobals.h"

using ActorPool::Tests::FActorPoolTestWorld;
using ActorPool::Tests::MakeDefinition;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolPausedExpiryTest, "ActorPool.Engine.Scheduler.PauseAndDilation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolPausedExpiryTest::RunTest(const FString& Parameters)
{
	TGuardValue SpawnLimit(GetMutableDefault<UActorPoolSettings>()->MaxSpawnsPerFrame, 2);
	const TSharedRef<FActorPoolTestWorld> Fixture = MakeShared<FActorPoolTestWorld>();
	UActorPoolSubsystem* Pool = Fixture->GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}
	UWorld* World = Pool->GetWorld();
	AWorldSettings* WorldSettings = World->GetWorldSettings();
	APlayerState* Pauser = World->SpawnActor<APlayerState>();
	if (!TestNotNull(TEXT("Pause has a valid player-state owner"), Pauser))
	{
		return false;
	}

	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.MaxCapacity = 2;
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(Definition);
	if (!TestTrue(TEXT("Pool registers"), Registration.Succeeded())
		|| !TestEqual(TEXT("Two actors prewarm"), Pool->PrewarmImmediate(Registration.Id, 2), 2))
	{
		return false;
	}
	const FActorPoolAcquireResult Game = Pool->Acquire(Registration.Id, {});
	const FActorPoolAcquireResult Real = Pool->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Both leases acquired"), Game.Succeeded() && Real.Succeeded())
		|| !TestTrue(TEXT("Game clock deadline is accepted"), Pool->SetLifetime(Game.Handle, 0.06, false)))
	{
		return false;
	}

	WorldSettings->SetPauserPlayerState(Pauser);
	TestTrue(TEXT("Transient world is paused through Unreal's pauser"), World->IsPaused());
	const double PausedTime = World->GetTimeSeconds();
	World->Tick(LEVELTICK_All, 0.10f);
	TestEqual(TEXT("Paused world clock did not advance"), World->GetTimeSeconds(), PausedTime);
	TestTrue(TEXT("Game-time lease survives the paused tick"), Pool->IsLeaseActive(Game.Handle));
	if (!TestTrue(TEXT("Real clock deadline is accepted"), Pool->SetLifetime(Real.Handle, 0.02, true)))
	{
		return false;
	}

	const double ReadyAt = FPlatformTime::Seconds() + 0.03;
	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, Fixture, GameHandle = Game.Handle, RealHandle = Real.Handle, PausedTime, ReadyAt] {
		if (FPlatformTime::Seconds() < ReadyAt)
		{
			return false;
		}

		UActorPoolSubsystem* Service = Fixture->GetPoolSubsystem();
		if (!TestNotNull(TEXT("Transient pool survives the latent wait"), Service))
		{
			return true;
		}
		UWorld* TestWorld = Service->GetWorld();
		AWorldSettings* TestSettings = TestWorld->GetWorldSettings();
		TestWorld->Tick(LEVELTICK_All, 0.10f);
		TestTrue(TEXT("World stays paused while real clock expires"), TestWorld->IsPaused());
		TestEqual(TEXT("Game clock is still frozen"), TestWorld->GetTimeSeconds(), PausedTime);
		TestFalse(TEXT("Real-time lease expires on a paused world tick"), Service->IsLeaseActive(RealHandle));
		TestTrue(TEXT("Game-time lease remains active"), Service->IsLeaseActive(GameHandle));

		TestSettings->SetPauserPlayerState(nullptr);
		TestSettings->SetTimeDilation(0.10f);
		TestWorld->Tick(LEVELTICK_All, 0.10f);
		const double DilatedElapsed = TestWorld->GetTimeSeconds() - PausedTime;
		TestTrue(TEXT("Dilation advances game time by less than the game deadline"),
			DilatedElapsed > 0.0 && DilatedElapsed < 0.06);
		TestTrue(TEXT("Game-time lease survives the dilated tick"), Service->IsLeaseActive(GameHandle));

		TestSettings->SetTimeDilation(1.0f);
		TestWorld->Tick(LEVELTICK_All, 0.10f);
		TestTrue(TEXT("Resumed game clock passed its deadline"), TestWorld->GetTimeSeconds() - PausedTime >= 0.06);
		TestFalse(TEXT("Game-time lease expires when dilated game time reaches its deadline"), Service->IsLeaseActive(GameHandle));
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolProfileRetentionGcTest, "ActorPool.Engine.World.ProfileRetentionGc",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolProfileRetentionGcTest::RunTest(const FString& Parameters)
{
	TGuardValue Budget(GetMutableDefault<UActorPoolSettings>()->SchedulerBudgetMs, 1000.0);
	FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Pool = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Pool subsystem"), Pool))
	{
		return false;
	}

	UActorPoolProfile* Profile = NewObject<UActorPoolProfile>(GetTransientPackage());
	Profile->ActorClass = ATargetPoint::StaticClass();
	Profile->Options.MaxCapacity = 1;
	const TWeakObjectPtr<UActorPoolProfile> WeakProfile(Profile);
	const FActorPoolRegistrationResult Registration = Pool->RegisterPool(*Profile);
	Profile = nullptr;
	if (!TestTrue(TEXT("Transient profile registers"), Registration.Succeeded())
		|| !TestEqual(TEXT("Profile prewarms one actor"), Pool->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	CollectGarbage(RF_NoFlags, true);
	TestTrue(TEXT("Registered profile is retained across full GC"), WeakProfile.IsValid());
	const FActorPoolAcquireResult Lease = Pool->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Pool resolves its configuration after full GC"), Lease.Succeeded())
		|| !TestTrue(TEXT("Request drain with a live lease"), Pool->UnregisterPool(Registration.Id)))
	{
		return false;
	}

	Pool->Tick(0.0f);
	CollectGarbage(RF_NoFlags, true);
	TestTrue(TEXT("An outstanding lease keeps the draining pool registered"), Pool->EnumeratePools().Contains(Registration.Id));
	TestTrue(TEXT("Draining pool retains the profile until last lease retires"), WeakProfile.IsValid());
	TestTrue(TEXT("Physical actor survives GC while the lease is active"), Pool->IsLeaseActive(Lease.Handle));

	TestEqual(TEXT("Returning final lease retires the draining actor"),
		Pool->Release(Lease.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Retired);
	Pool->Tick(0.0f);
	TestFalse(TEXT("Finished drain removes the registration"), Pool->EnumeratePools().Contains(Registration.Id));
	CollectGarbage(RF_NoFlags, true);
	TestFalse(TEXT("Unreferenced profile is collectable after drain"), WeakProfile.IsValid());
	return true;
}

#endif
