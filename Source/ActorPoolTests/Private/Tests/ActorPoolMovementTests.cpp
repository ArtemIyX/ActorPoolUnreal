#include "ActorPoolMovementProbe.h"

#include "GameFramework/ProjectileMovementComponent.h"

AActorPoolMovementProbe::AActorPoolMovementProbe()
{
	Movement = CreateDefaultSubobject<UProjectileMovementComponent>(TEXT("Movement"));
	Movement->bAutoUpdateTickRegistration = false;
	Movement->ProjectileGravityScale = 0.f;
}

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAdapter.h"
	#include "ActorPoolAutomationFixture.h"
	#include "Misc/AutomationTest.h"

namespace
{
	constexpr double MovementSpeed = 300.0;

	class FMovementProbeAdapter final : public IActorPoolAdapter
	{
	public:
		bool Supports(const AActor& Actor) const override { return Actor.IsA<AActorPoolMovementProbe>(); }

		EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext& Context) const override
		{
			auto& Probe = *CastChecked<AActorPoolMovementProbe>(&Actor);
			Probe.Movement->SetUpdatedComponent(Probe.GetRootComponent());
			Probe.Movement->Velocity = Context.Transform.GetRotation().GetForwardVector() * MovementSpeed;
			return EActorPoolStepResult::Ok;
		}

		EActorPoolStepResult Reset(AActor& Actor, const FActorPoolBlueprintContext&) const override
		{
			auto& Probe = *CastChecked<AActorPoolMovementProbe>(&Actor);
			Probe.Movement->StopMovementImmediately();
			Probe.Movement->SetUpdatedComponent(nullptr);
			return EActorPoolStepResult::Ok;
		}
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolMovementReuseTest, "ActorPool.Engine.Lifecycle.MovementReuse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolMovementReuseTest::RunTest(const FString& Parameters)
{
	ActorPool::Tests::FActorPoolTestWorld Fixture;
	UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
	if (!TestNotNull(TEXT("World has the pool subsystem"), Service))
	{
		return false;
	}

	FActorPoolDefinition Definition = ActorPool::Tests::MakeDefinition();
	Definition.ActorClass = AActorPoolMovementProbe::StaticClass();
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
	Definition.Options.AdapterName = TEXT("MovementProbe");
	if (!TestTrue(TEXT("Register managed movement adapter"), Service->RegisterAdapter(Definition.Options.AdapterName, MakeShared<FMovementProbeAdapter>())))
	{
		return false;
	}
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register movement pool"), Registration.Succeeded()) || !TestEqual(TEXT("Prewarm physical movement probe"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	const auto First = Service->Acquire<AActorPoolMovementProbe>(Registration.Id, {});
	if (!TestTrue(TEXT("First movement lease"), First.Succeeded()))
	{
		return false;
	}

	auto& Probe = *First.Actor;
	TestTrue(TEXT("First lease initializes updated component"), Probe.Movement->UpdatedComponent == Probe.GetRootComponent());
	TestEqual(TEXT("First lease sets velocity"), Probe.Movement->Velocity, FVector(MovementSpeed, 0.0, 0.0));
	Probe.Movement->TickComponent(0.1f, LEVELTICK_All, &Probe.Movement->PrimaryComponentTick);
	TestTrue(TEXT("First lease moves along X"), Probe.GetActorLocation().X > 1.0);

	Probe.Movement->StopSimulating(FHitResult());
	TestNull(TEXT("Engine stop clears the updated component"), Probe.Movement->UpdatedComponent.Get());
	TestEqual(TEXT("Release after movement stops"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestFalse(TEXT("Idle movement tick is gated"), Probe.Movement->IsComponentTickEnabled());

	FActorPoolAcquireParams Params;
	Params.Transform = FTransform(FRotator(0.0, 90.0, 0.0), FVector(500.0, 0.0, 0.0));
	const auto Second = Service->Acquire<AActorPoolMovementProbe>(Registration.Id, Params);
	if (!TestTrue(TEXT("Warm reuse leases the same physical actor"), Second.Succeeded() && Second.Actor == &Probe))
	{
		return false;
	}
	TestTrue(TEXT("Second lease restores movement ticking"), Probe.Movement->IsComponentTickEnabled());
	TestTrue(TEXT("Second lease reinitializes the updated component"), Probe.Movement->UpdatedComponent == Probe.GetRootComponent());
	TestTrue(TEXT("Second lease replaces prior velocity"), Probe.Movement->Velocity.Equals(FVector(0.0, MovementSpeed, 0.0)));
	Probe.Movement->TickComponent(0.1f, LEVELTICK_All, &Probe.Movement->PrimaryComponentTick);
	TestTrue(TEXT("Reused mover travels along Y"), Probe.GetActorLocation().Y > 1.0);
	TestEqual(TEXT("Release a still-moving actor"), Service->Release(Second.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
	TestEqual(TEXT("Release clears velocity"), Probe.Movement->Velocity, FVector::ZeroVector);
	TestNull(TEXT("Release clears updated component"), Probe.Movement->UpdatedComponent.Get());
	return true;
}

#endif
