#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAutomationFixture.h"
	#include "Components/BoxComponent.h"
	#include "Engine/TriggerBox.h"

namespace ActorPool::Tests
{
	namespace
	{
		UBoxComponent* AddRuntimeBox(AActor& Actor, ECollisionEnabled::Type Collision, bool bOverlaps, bool bVisible)
		{
			UBoxComponent* Box = NewObject<UBoxComponent>(&Actor);
			Actor.AddInstanceComponent(Box);
			Box->SetupAttachment(Actor.GetRootComponent());
			Box->SetBoxExtent(FVector(10.0));
			Box->SetCollisionEnabled(Collision);
			Box->SetGenerateOverlapEvents(bOverlaps);
			Box->SetVisibility(bVisible);
			Box->SetHiddenInGame(!bVisible);
			Box->RegisterComponent();
			return Box;
		}
	} // namespace

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolDynamicComponentPlanTest, "ActorPool.Engine.Lifecycle.DynamicComponentPlan",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolDynamicComponentPlanTest::RunTest(const FString& Parameters)
	{
		FActorPoolTestWorld Fixture;
		UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Game world subsystem"), Service))
		{
			return false;
		}

		FActorPoolDefinition Definition = MakeDefinition();
		Definition.ActorClass = ATriggerBox::StaticClass();
		Definition.Options.bAllowDynamicComponents = true;
		const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
		if (!TestTrue(TEXT("Register an opt-in dynamic-component pool"), Registration.Succeeded())
			|| !TestEqual(TEXT("Prewarm a trigger before modifying components"), Service->PrewarmImmediate(Registration.Id, 1), 1))
		{
			return false;
		}

		const FActorPoolId Id = Registration.Id;
		const FActorPoolAcquireResult First = Service->Acquire(Id, {});
		if (!TestTrue(TEXT("Acquire the original component layout"), First.Succeeded()))
		{
			return false;
		}

		ATriggerBox* Trigger = CastChecked<ATriggerBox>(First.Actor);
		UShapeComponent* Original = Trigger->GetCollisionComponent();
		const ECollisionEnabled::Type OriginalCollision = Original->GetCollisionEnabled();
		const bool bOriginalOverlaps = Original->GetGenerateOverlapEvents();
		const bool bOriginalVisible = Original->GetVisibleFlag();
		Original->SetCollisionEnabled(OriginalCollision == ECollisionEnabled::NoCollision ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
		Original->SetGenerateOverlapEvents(!bOriginalOverlaps);
		Original->SetVisibility(!bOriginalVisible);

		UBoxComponent* Added = AddRuntimeBox(*Trigger, ECollisionEnabled::QueryOnly, true, true);
		if (!TestTrue(TEXT("Register a new primitive while the lease is active"), Added->IsRegistered())
			|| !TestTrue(TEXT("Invalidate the dynamic plan using the current lease"), Service->InvalidateComponentPlan(First.Handle))
			|| !TestEqual(TEXT("Release rebuilds and quiesces the modified plan"),
				Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released))
		{
			return false;
		}
		TestEqual(TEXT("The newly discovered primitive collision is disabled while free"), Added->BodyInstance.GetCollisionEnabled(false), ECollisionEnabled::NoCollision);
		TestFalse(TEXT("The newly discovered primitive does not generate overlaps while free"), Added->GetGenerateOverlapEvents());
		TestFalse(TEXT("The newly discovered primitive is invisible while free"), Added->GetVisibleFlag());

		const FActorPoolAcquireResult Second = Service->AcquireInitialized(Id, {}, [this, Added](AActor&) {
			TestEqual(TEXT("Recompiled plan still gates the new primitive during prepare"), Added->BodyInstance.GetCollisionEnabled(false), ECollisionEnabled::NoCollision);
			TestFalse(TEXT("Recompiled plan still gates visibility during prepare"), Added->GetVisibleFlag());
			return true;
		});
		if (!TestTrue(TEXT("Reacquire the same physical actor after recompilation"), Second.Succeeded() && Second.Actor == Trigger))
		{
			return false;
		}
		TestEqual(TEXT("The existing component retained its originally compiled collision baseline"), Original->GetCollisionEnabled(), OriginalCollision);
		TestEqual(TEXT("The existing component retained its initially compiled overlap baseline"), Original->GetGenerateOverlapEvents(), bOriginalOverlaps);
		TestEqual(TEXT("The existing component retained its initially compiled visibility baseline"), Original->GetVisibleFlag(), bOriginalVisible);
		TestEqual(TEXT("The added component restores its intended active collision"), Added->GetCollisionEnabled(), ECollisionEnabled::QueryOnly);
		TestTrue(TEXT("The added component restores intended overlaps"), Added->GetGenerateOverlapEvents());
		TestTrue(TEXT("The added component restores intended visibility"), Added->GetVisibleFlag());

		const int32 ComponentCount = Trigger->GetComponents().Num();
		Added->DestroyComponent();
		UBoxComponent* Replacement = AddRuntimeBox(*Trigger, ECollisionEnabled::QueryAndPhysics, false, false);
		TestEqual(TEXT("Replacement changes identity while keeping component count constant"), Trigger->GetComponents().Num(), ComponentCount);
		TestFalse(TEXT("Old generation cannot invalidate the current plan"), Service->InvalidateComponentPlan(First.Handle));
		if (!TestTrue(TEXT("Invalidate the plan after replacing a component"), Service->InvalidateComponentPlan(Second.Handle))
			|| !TestEqual(TEXT("Release drops the removed component from the plan"),
				Service->Release(Second.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released))
		{
			return false;
		}
		TestEqual(TEXT("Replacement is also quiescent while free"), Replacement->BodyInstance.GetCollisionEnabled(false), ECollisionEnabled::NoCollision);

		const FActorPoolAcquireResult Third = Service->Acquire(Id, {});
		if (!TestTrue(TEXT("Reacquire with the replacement component and no stale component references"), Third.Succeeded() && Third.Actor == Trigger))
		{
			return false;
		}
		TestEqual(TEXT("Replacement restores its own collision baseline"), Replacement->GetCollisionEnabled(), ECollisionEnabled::QueryAndPhysics);
		TestFalse(TEXT("Replacement keeps intended overlaps disabled"), Replacement->GetGenerateOverlapEvents());
		TestFalse(TEXT("Replacement stays invisible"), Replacement->GetVisibleFlag());
		TestTrue(TEXT("Replacement stays hidden in game"), Replacement->bHiddenInGame);
		TestNull(TEXT("Second lease remains invalid after identity and generation change"), Service->Resolve(Second.Handle));
		TestEqual(TEXT("Final release succeeds"), Service->Release(Third.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::Released);
		TestTrue(TEXT("Rebuilds preserve pool invariants"), Service->ValidatePool(Id));
		return true;
	}
} // namespace ActorPool::Tests

#endif
