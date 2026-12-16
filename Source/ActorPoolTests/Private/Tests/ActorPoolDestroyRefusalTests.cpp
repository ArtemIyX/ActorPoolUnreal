#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAdapter.h"
	#include "ActorPoolAutomationFixture.h"
	#include "ActorPoolSettings.h"
	#include "Misc/ScopeExit.h"

namespace ActorPool::Tests
{
	namespace
	{
		class FRetireOnReleaseTestAdapter final : public IActorPoolAdapter
		{
		public:
			bool Supports(const AActor& Actor) const override { return Actor.IsA<ATargetPoint>(); }

			EActorPoolStepResult Reset(AActor&, const FActorPoolBlueprintContext& Context) const override
			{
				return Context.Handle.ToNative().IsSet() ? EActorPoolStepResult::Failed : EActorPoolStepResult::Ok;
			}
		};
	} // namespace

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolDestroyRefusalTest, "ActorPool.Engine.Lifecycle.DestroyRefusal",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolDestroyRefusalTest::RunTest(const FString& Parameters)
	{
		TGuardValue<int32> WorldLimit(GetMutableDefault<UActorPoolSettings>()->MaxWorldLiveActors, 1);
		FActorPoolTestWorld Fixture;
		UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Game world subsystem"), Service))
		{
			return false;
		}

		const FName AdapterName(TEXT("DestroyRefusalAutomation"));
		if (!TestTrue(TEXT("Register the reset-failure adapter"),
				Service->RegisterAdapter(AdapterName, MakeShared<FRetireOnReleaseTestAdapter>())))
		{
			return false;
		}

		FActorPoolDefinition CompetitorDefinition = MakeDefinition();
		CompetitorDefinition.ProfileName = TEXT("CapacityControl");
		CompetitorDefinition.Options.Exhaustion = EActorPoolExhaustionPolicy::Expand;
		CompetitorDefinition.Options.bAllowSynchronousGrowth = true;
		FActorPoolDefinition Definition = CompetitorDefinition;
		Definition.ProfileName = TEXT("DestroyRefusal");
		Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
		Definition.Options.AdapterName = AdapterName;
		const FActorPoolRegistrationResult Pool = Service->RegisterPool(Definition);
		const FActorPoolRegistrationResult Competitor = Service->RegisterPool(CompetitorDefinition);
		if (!TestTrue(TEXT("Register both pools under a one-actor world cap"), Pool.Succeeded() && Competitor.Succeeded()))
		{
			return false;
		}

		const FActorPoolAcquireResult First = Service->Acquire(Pool.Id, {});
		if (!TestTrue(TEXT("Acquire the only admitted physical actor"), First.Succeeded()))
		{
			return false;
		}

		// UE refuses to destroy a simulated proxy without net force. Inject that role only on this fixture actor.
		First.Actor->SetReplicates(true);
		First.Actor->SwapRoles();
		const TWeakObjectPtr<AActor> RefusingActor(First.Actor);
		const auto RestoreAuthority = [&RefusingActor]() {
			if (AActor* Actor = RefusingActor.Get(); Actor && Actor->GetLocalRole() == ROLE_SimulatedProxy)
			{
				Actor->SwapRoles();
				Actor->SetReplicates(false);
			}
		};
		ON_SCOPE_EXIT
		{
			RestoreAuthority();
		};
		if (!TestEqual(TEXT("Fixture actor has a destroy-refusing local role"), First.Actor->GetLocalRole(), ROLE_SimulatedProxy))
		{
			return false;
		}
		AddExpectedMessagePlain(TEXT("ActorPool retained a retiring slot after Destroy refused it"), ELogVerbosity::Warning);
		TestEqual(TEXT("Reset failure reports failure and triggers retirement"),
			Service->Release(First.Handle, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::ResetFailed);
		TestTrue(TEXT("The engine refused destruction and the physical actor still exists"), RefusingActor.IsValid());
		TestNull(TEXT("Retiring actor is unavailable through the old lease"), Service->Resolve(First.Handle));

		const FActorPoolStats Refused = Service->GetStats(Pool.Id);
		TestEqual(TEXT("Destroy refusal retains the retiring slot"), Refused.Retiring, 1);
		TestEqual(TEXT("Destroy refusal retains the actor's live charge"), Refused.Live, 1);
		TestEqual(TEXT("Destroy refusal publishes no free actor"), Refused.Free, 0);
		TestEqual(TEXT("Destroy refusal publishes no active actor"), Refused.Active, 0);
		TestEqual(TEXT("Reset failure is counted once"), Refused.ResetFailures, int64(1));
		TestEqual(TEXT("The original pool cannot reissue or replace the refused actor"), Service->Acquire(Pool.Id, {}).Error,
			EActorPoolAcquireError::CapacityExhausted);
		TestEqual(TEXT("Another pool cannot spend the refused actor's world capacity"), Service->Acquire(Competitor.Id, {}).Error,
			EActorPoolAcquireError::CapacityExhausted);
		TestTrue(TEXT("Refusal leaves the pool internally consistent"), Service->ValidatePool(Pool.Id));

		AActor* Actor = RefusingActor.Get();
		if (!TestNotNull(TEXT("Refused actor still owns the world charge"), Actor))
		{
			return false;
		}
		RestoreAuthority();
		if (!TestTrue(TEXT("Engine can now confirm actor removal"), Actor->Destroy()))
		{
			return false;
		}

		const FActorPoolStats Removed = Service->GetStats(Pool.Id);
		TestEqual(TEXT("EndPlay removes the retiring record"), Removed.Retiring, 0);
		TestEqual(TEXT("EndPlay releases the physical admission charge"), Removed.Live, 0);
		const FActorPoolAcquireResult Replacement = Service->Acquire(Competitor.Id, {});
		TestTrue(TEXT("Another pool can acquire only after confirmed removal"), Replacement.Succeeded());
		TestNull(TEXT("Capacity recovery never resurrects the old lease"), Service->Resolve(First.Handle));
		TestTrue(TEXT("Confirmed removal leaves the original pool internally consistent"), Service->ValidatePool(Pool.Id));
		return true;
	}
} // namespace ActorPool::Tests

#endif
