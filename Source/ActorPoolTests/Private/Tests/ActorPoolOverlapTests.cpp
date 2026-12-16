#include "ActorPoolOverlapProbe.h"

#include "ActorPoolSubsystem.h"
#include "Engine/World.h"

void AActorPoolOverlapProbe::NotifyActorBeginOverlap(AActor* OtherActor)
{
	Super::NotifyActorBeginOverlap(OtherActor);
	if (UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>())
	{
		BegunLease = Service->GetHandleForActor(*this);
		++BeginCount;
	}
}

void AActorPoolOverlapProbe::NotifyActorEndOverlap(AActor* OtherActor)
{
	Super::NotifyActorEndOverlap(OtherActor);
	if (UActorPoolSubsystem* Service = GetWorld()->GetSubsystem<UActorPoolSubsystem>())
	{
		EndedLease = Service->GetHandleForActor(*this);
		++EndCount;
	}
}

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolOverlapLeaseTest, "ActorPool.Engine.Lifecycle.OverlapCallbacks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolOverlapLeaseTest::RunTest(const FString& Parameters)
{
	ActorPool::Tests::FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}

	const FVector OverlapLocation(1000.0, 0.0, 0.0);
	ATriggerBox* Target = Service->GetWorld()->SpawnActor<ATriggerBox>(OverlapLocation, FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Overlap target spawns"), Target))
	{
		return false;
	}
	FActorPoolDefinition Definition = ActorPool::Tests::MakeDefinition();
	Definition.ActorClass = AActorPoolOverlapProbe::StaticClass();
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Registered probe pool"), Registration.Succeeded()) || !TestEqual(TEXT("Prewarmed probe away from the target"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	FActorPoolAcquireParams Params;
	Params.Transform.SetLocation(OverlapLocation);
	const FActorPoolAcquireResult First = Service->AcquireInitialized<AActorPoolOverlapProbe>(Registration.Id, Params,
		[this](AActorPoolOverlapProbe& Actor) {
			return TestEqual(TEXT("Placement and prepare emit no begin overlap before publication"), Actor.BeginCount, 0);
		});
	if (!TestTrue(TEXT("First acquisition succeeds"), First.Succeeded()))
	{
		return false;
	}

	AActorPoolOverlapProbe* Probe = CastChecked<AActorPoolOverlapProbe>(First.Actor);
	TestEqual(TEXT("Enabling interaction emits one begin overlap"), Probe->BeginCount, 1);
	TestTrue(TEXT("Begin callback observes the first committed lease"), Probe->BegunLease == First.Handle);
	TestTrue(TEXT("The real overlap is registered on both sides"), Probe->IsOverlappingActor(Target) && Target->IsOverlappingActor(Probe));
	TestEqual(TEXT("First release succeeds"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestEqual(TEXT("Disabling interaction emits one end overlap"), Probe->EndCount, 1);
	TestFalse(TEXT("End callback sees the lease already invalidated"), Probe->EndedLease.IsSet());
	TestFalse(TEXT("Release clears both sides of the overlap"), Probe->IsOverlappingActor(Target) || Target->IsOverlappingActor(Probe));

	const auto Second = Service->Acquire<AActorPoolOverlapProbe>(Registration.Id, Params);
	if (!TestTrue(TEXT("Reacquire at the same transform"), Second.Succeeded()))
	{
		return false;
	}
	TestTrue(TEXT("Overlap begins again on the same physical actor"), Second.Actor == Probe && Probe->BeginCount == 2);
	TestTrue(TEXT("New begin callback sees only the new generation"), Probe->BegunLease == Second.Handle && Second.Handle != First.Handle);
	TestEqual(TEXT("Second release succeeds"), Service->Release(Second.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestEqual(TEXT("Second release emits one more end overlap"), Probe->EndCount, 2);
	TestFalse(TEXT("Second end callback also sees an invalidated lease"), Probe->EndedLease.IsSet());
	return true;
}

#endif
