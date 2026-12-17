#include "ActorPoolAutomationFixture.h"
#include "ActorPoolSettings.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

using namespace ActorPool::Tests;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolInvalidAdmissionTest, "ActorPool.Engine.Capacity.AdmissionSafety.InvalidInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolInvalidAdmissionTest::RunTest(const FString& Parameters)
{
	TGuardValue LiveBudget(GetMutableDefault<UActorPoolSettings>()->MaxWorldLiveActors, 1);
	FActorPoolTestWorld IssuingWorld;
	FActorPoolTestWorld ForeignWorld;
	UActorPoolSubsystem* Service = IssuingWorld.GetPoolSubsystem();
	UActorPoolSubsystem* ForeignService = ForeignWorld.GetPoolSubsystem();
	if (!TestNotNull(TEXT("Issuing world subsystem"), Service) || !TestNotNull(TEXT("Foreign world subsystem"), ForeignService))
	{
		return false;
	}

	FActorPoolDefinition InvalidDefinition = MakeDefinition();
	InvalidDefinition.ActorClass = nullptr;
	TestEqual(TEXT("Null class returns a structured registration error"), Service->RegisterPool(InvalidDefinition).Error,
		EActorPoolRegistrationError::InvalidClass);

	FActorPoolDefinition Definition = MakeDefinition();
	Definition.Options.Exhaustion = EActorPoolExhaustionPolicy::Expand;
	Definition.Options.bAllowSynchronousGrowth = true;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Valid class registers afterward"), Registration.Succeeded()))
	{
		return false;
	}

	FActorPoolAcquireParams InvalidTransform;
	InvalidTransform.Transform.SetRotation(FQuat(0.0, 0.0, 0.0, 2.0));
	TestFalse(TEXT("The test input has a non-unit rotation"), InvalidTransform.Transform.IsValid());
	const FActorPoolAcquireResult BadTransform = Service->Acquire(Registration.Id, InvalidTransform);
	TestEqual(TEXT("Invalid transform returns a structured acquire error"), BadTransform.Error, EActorPoolAcquireError::InvalidParameters);
	TestFalse(TEXT("Invalid transform issues no lease"), BadTransform.Handle.IsSet());

	AActor* ForeignOwner = ForeignService->GetWorld()->SpawnActor<ATargetPoint>();
	if (!TestNotNull(TEXT("Foreign owner exists in another world"), ForeignOwner))
	{
		return false;
	}
	FActorPoolAcquireParams CrossWorld;
	CrossWorld.Owner = ForeignOwner;
	const FActorPoolAcquireResult BadOwner = Service->Acquire(Registration.Id, CrossWorld);
	TestEqual(TEXT("Owner from another world is rejected"), BadOwner.Error, EActorPoolAcquireError::InvalidParameters);
	TestFalse(TEXT("Cross-world owner issues no lease"), BadOwner.Handle.IsSet());

	const FActorPoolStats Stats = Service->GetStats(Registration.Id);
	TestEqual(TEXT("Invalid work makes no creation reservation"), Stats.Reserved, 0);
	TestEqual(TEXT("Invalid work spawns no physical actor"), Stats.Live, 0);
	const FActorPoolAcquireResult Lease = Service->Acquire(Registration.Id, {});
	if (TestTrue(TEXT("A subsequent cold acquire can use the sole capacity"), Lease.Succeeded()))
	{
		TestEqual(TEXT("Release the valid lease"), Service->Release(Lease.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	}
	return TestTrue(TEXT("Invalid input preserved pool invariants"), Service->ValidatePool(Registration.Id));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolFreeDestructionTest, "ActorPool.Engine.Capacity.AdmissionSafety.FreeDestruction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolFreeDestructionTest::RunTest(const FString& Parameters)
{
	TGuardValue LiveBudget(GetMutableDefault<UActorPoolSettings>()->MaxWorldLiveActors, 1);
	FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(MakeDefinition());
	if (!TestTrue(TEXT("Pool registers"), Registration.Succeeded()) || !TestEqual(TEXT("Prepare one free actor"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}
	const FActorPoolAcquireResult First = Service->Acquire(Registration.Id, {});
	if (!TestTrue(TEXT("Acquire physical actor"), First.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Return physical actor to the free list"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed),
		EActorPoolReleaseResult::Released);
	TestEqual(TEXT("Free actor is still charged to capacity"), Service->GetStats(Registration.Id).Free, 1);
	TestTrue(TEXT("Engine destroys the actor while it is free"), First.Actor->Destroy());
	TestEqual(TEXT("Free membership is cleared"), Service->GetStats(Registration.Id).Free, 0);
	TestEqual(TEXT("Physical charge is cleared"), Service->GetStats(Registration.Id).Live, 0);
	TestFalse(TEXT("Warm acquire cannot return the removed actor"), Service->Acquire(Registration.Id, {}).Succeeded());
	TestTrue(TEXT("Free and reverse indexes validate after external removal"), Service->ValidatePool(Registration.Id));
	TestEqual(TEXT("A new actor can use the same world budget"), Service->PrewarmImmediate(Registration.Id, 1), 1);
	const FActorPoolAcquireResult Second = Service->Acquire(Registration.Id, {});
	if (TestTrue(TEXT("Replacement issues a new physical actor and lease"), Second.Succeeded()))
	{
		TestTrue(TEXT("Destroyed physical identity is never reissued"), Second.Actor != First.Actor && Second.Handle != First.Handle);
		TestEqual(TEXT("Replacement returns normally"), Service->Release(Second.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	}
	return true;
}

#endif
