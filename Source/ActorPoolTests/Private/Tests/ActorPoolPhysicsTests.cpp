#include "ActorPoolPhysicsProbe.h"

#include "Components/BoxComponent.h"

AActorPoolPhysicsProbe::AActorPoolPhysicsProbe()
{
	UBoxComponent* Box = CreateDefaultSubobject<UBoxComponent>(TEXT("Body"));
	SetRootComponent(Box);
	Box->InitBoxExtent(FVector(20.0));
	Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Box->SetCollisionObjectType(ECC_PhysicsBody);
	Box->SetCollisionResponseToAllChannels(ECR_Block);
	Box->SetGenerateOverlapEvents(false);
	Box->SetEnableGravity(false);
	Box->SetSimulatePhysics(true);
}

UBoxComponent& AActorPoolPhysicsProbe::GetBody() const
{
	return *CastChecked<UBoxComponent>(GetRootComponent());
}

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAdapter.h"
	#include "ActorPoolAutomationFixture.h"
	#include "Misc/AutomationTest.h"

namespace
{
	class FPhysicsTestAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override { return Actor.IsA<AActorPoolPhysicsProbe>(); }

		EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			const UBoxComponent& Body = CastChecked<AActorPoolPhysicsProbe>(&Actor)->GetBody();
			return !Body.IsSimulatingPhysics() && Body.GetCollisionEnabled() == ECollisionEnabled::NoCollision
				? EActorPoolStepResult::Ok
				: EActorPoolStepResult::Failed;
		}

		EActorPoolStepResult Enable(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			UBoxComponent& Body = CastChecked<AActorPoolPhysicsProbe>(&Actor)->GetBody();
			Actor.SetActorHiddenInGame(false);
			Body.SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Body.SetSimulatePhysics(true);
			return Body.IsSimulatingPhysics() ? EActorPoolStepResult::Ok : EActorPoolStepResult::Failed;
		}

		EActorPoolStepResult Quiesce(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			UBoxComponent& Body = CastChecked<AActorPoolPhysicsProbe>(&Actor)->GetBody();
			if (Body.IsSimulatingPhysics())
			{
				Body.SetPhysicsLinearVelocity(FVector::ZeroVector);
				Body.SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
			}
			Body.SetSimulatePhysics(false);
			Body.SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Actor.SetActorHiddenInGame(true);
			return Body.IsSimulatingPhysics() ? EActorPoolStepResult::Failed : EActorPoolStepResult::Ok;
		}

		EActorPoolStepResult Reset(AActor&, const FActorPoolBlueprintContext& Context) const override
		{
			// Physical creation is synchronous. Active lease reset uses a caller-controlled readiness signal.
			return Context.Handle.ToNative().IsSet() ? EActorPoolStepResult::DeferredFence : EActorPoolStepResult::Ok;
		}

		bool IsFenceComplete(const AActor&) const override { return bFenceComplete; }

		bool bFenceComplete = false;
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolUnsafePhysicsTest, "ActorPool.Engine.Physics.UnmanagedSimulationRejected",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolUnsafePhysicsTest::RunTest(const FString& Parameters)
{
	ActorPool::Tests::FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}

	AActorPoolPhysicsProbe* Native = Service->GetWorld()->SpawnActor<AActorPoolPhysicsProbe>(FVector(1000.0, 0.0, 0.0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Native fixture spawns"), Native)
		|| !TestTrue(TEXT("Fixture is a real simulated body"), Native->GetBody().IsSimulatingPhysics()))
	{
		return false;
	}
	TestTrue(TEXT("Destroy native fixture"), Native->Destroy());

	FActorPoolDefinition Definition = ActorPool::Tests::MakeDefinition();
	Definition.ActorClass = AActorPoolPhysicsProbe::StaticClass();
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register profile for validation at physical creation"), Registration.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("SafeBasic refuses simulation without an adapter"), Service->PrewarmImmediate(Registration.Id, 1), 0);
	TestEqual(TEXT("Rejected actor releases the physical admission"), Service->GetStats(Registration.Id).Live, 0);
	TestTrue(TEXT("Rejected physics actor preserves invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolManagedPhysicsTest, "ActorPool.Engine.Physics.LeaseVelocityAndFence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolManagedPhysicsTest::RunTest(const FString& Parameters)
{
	ActorPool::Tests::FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}

	const FName AdapterName(TEXT("Automation.Physics"));
	const TSharedRef<FPhysicsTestAdapter> Adapter = MakeShared<FPhysicsTestAdapter>();
	FActorPoolDefinition Definition = ActorPool::Tests::MakeDefinition();
	Definition.ActorClass = AActorPoolPhysicsProbe::StaticClass();
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::StrictCustom;
	Definition.Options.AdapterName = AdapterName;
	if (!TestTrue(TEXT("Register physics adapter"), Service->RegisterAdapter(AdapterName, Adapter)))
	{
		return false;
	}

	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register strict custom physics profile"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm quiesces the rigid body"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const auto First = Service->Acquire<AActorPoolPhysicsProbe>(Registration.Id, {});
	if (!TestTrue(TEXT("Acquire physics actor"), First.Succeeded()))
	{
		return false;
	}
	UBoxComponent& Body = First.Actor->GetBody();
	if (!TestTrue(TEXT("Active lease simulates"), Body.IsSimulatingPhysics()))
	{
		return false;
	}

	const FVector LinearVelocity(150.0, 0.0, 0.0);
	const FVector AngularVelocity(0.0, 0.0, 3.0);
	Body.SetPhysicsLinearVelocity(LinearVelocity);
	Body.SetPhysicsAngularVelocityInRadians(AngularVelocity);
	TestTrue(TEXT("First lease stores nonzero linear velocity"), Body.GetPhysicsLinearVelocity().Equals(LinearVelocity));
	TestTrue(TEXT("First lease stores nonzero angular velocity"), Body.GetPhysicsAngularVelocityInRadians().Equals(AngularVelocity));

	if (!TestEqual(TEXT("Release waits for the adapter fence"),
			Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Quarantined))
	{
		return false;
	}
	TestNull(TEXT("First lease immediately stops resolving"), Service->Resolve(First.Handle));
	TestFalse(TEXT("Simulation stops before fence completion"), Body.IsSimulatingPhysics());
	TestEqual(TEXT("Quarantined rigid body cannot collide"), Body.GetCollisionEnabled(), ECollisionEnabled::NoCollision);
	Service->Tick(0.0f);
	TestFalse(TEXT("Quarantined body cannot be reissued"), Service->Acquire(Registration.Id, {}).Succeeded());

	Adapter->bFenceComplete = true;
	Service->Tick(0.0f);
	FActorPoolAcquireParams Params;
	Params.Transform.SetLocation(FVector(1200.0, 50.0, 0.0));
	const auto Second = Service->Acquire<AActorPoolPhysicsProbe>(Registration.Id, Params);
	if (!TestTrue(TEXT("Fence completion reissues the same physical actor"), Second.Succeeded() && Second.Actor == First.Actor))
	{
		return false;
	}
	TestTrue(TEXT("New lease enables simulation again"), Body.IsSimulatingPhysics());
	TestTrue(TEXT("New lease applies its transform"), Second.Actor->GetActorTransform().Equals(Params.Transform));
	TestTrue(TEXT("New lease has zero linear velocity"), Body.GetPhysicsLinearVelocity().IsNearlyZero());
	TestTrue(TEXT("New lease has zero angular velocity"), Body.GetPhysicsAngularVelocityInRadians().IsNearlyZero());
	TestNull(TEXT("Physics reset never restores the old lease"), Service->Resolve(First.Handle));
	TestTrue(TEXT("Physics transitions preserve invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

#endif
