#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAdapter.h"
	#include "ActorPoolAutomationFixture.h"

namespace ActorPool::Tests
{
	namespace
	{
		class FSelfReleasingTestAdapter final : public IActorPoolAdapter
		{
		public:
			bool Supports(const AActor& Actor) const override { return Actor.IsA<ATargetPoint>(); }

			EActorPoolStepResult Prepare(AActor& Actor, const FActorPoolBlueprintContext& Context) const override
			{
				if (bCancelPrepare)
				{
					CancelledActor = &Actor;
					CancelledHandle = Context.Handle.ToNative();
					UActorPoolSubsystem* Service = Actor.GetWorld()->GetSubsystem<UActorPoolSubsystem>();
					bAccepted = Service && Service->RequestSelfRelease(CancelledHandle, EActorPoolReleaseReason::Completed);
				}
				return EActorPoolStepResult::Ok;
			}

			EActorPoolStepResult Enable(AActor&, const FActorPoolBlueprintContext&) const override
			{
				++EnableCalls;
				return EActorPoolStepResult::Ok;
			}

			EActorPoolStepResult Reset(AActor& Actor, const FActorPoolBlueprintContext& Context) const override
			{
				const FActorPoolHandle Handle = Context.Handle.ToNative();
				if (Handle.IsSet() && Handle == CancelledHandle)
				{
					++CancelledResetCalls;
					const UActorPoolSubsystem* Service = Actor.GetWorld()->GetSubsystem<UActorPoolSubsystem>();
					bResetSawInvalidHandle = Service && !Service->Resolve(Handle);
				}
				return EActorPoolStepResult::Ok;
			}

			void Retire(AActor&, const FActorPoolBlueprintContext&) const override { ++RetireCalls; }

			bool bCancelPrepare = true;
			mutable bool bAccepted = false;
			mutable bool bResetSawInvalidHandle = false;
			mutable int32 EnableCalls = 0;
			mutable int32 CancelledResetCalls = 0;
			mutable int32 RetireCalls = 0;
			mutable FActorPoolHandle CancelledHandle;
			mutable TWeakObjectPtr<AActor> CancelledActor;
		};
	} // namespace

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolDeferredSelfReleaseTest, "ActorPool.Engine.Lifecycle.SelfReleaseAndProviderDrain",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolDeferredSelfReleaseTest::RunTest(const FString& Parameters)
	{
		FActorPoolTestWorld Fixture;
		UActorPoolSubsystem* Service = Fixture.GetPoolSubsystem();
		if (!TestNotNull(TEXT("Game world subsystem"), Service))
		{
			return false;
		}
		const FName AdapterName(TEXT("SelfReleasingAutomation"));
		TSharedRef<FSelfReleasingTestAdapter> Adapter = MakeShared<FSelfReleasingTestAdapter>();
		if (!TestTrue(TEXT("Register the self-releasing provider"), Service->RegisterAdapter(AdapterName, Adapter)))
		{
			return false;
		}

		FActorPoolDefinition Definition = MakeDefinition();
		Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
		Definition.Options.AdapterName = AdapterName;
		const FActorPoolRegistrationResult Pool = Service->RegisterPool(Definition);
		if (!TestTrue(TEXT("Register the provider-backed pool"), Pool.Succeeded())
			|| !TestEqual(TEXT("Compile one actor activation plan"), Service->PrewarmImmediate(Pool.Id, 1), 1))
		{
			return false;
		}
		TestFalse(TEXT("Live plan prevents the provider from unregistering"), Service->UnregisterAdapter(AdapterName));

		int32 InitializeCalls = 0;
		const auto Initialize = [&InitializeCalls](AActor&) {
			++InitializeCalls;
			return true;
		};
		const FActorPoolAcquireResult Cancelled = Service->AcquireInitialized(Pool.Id, {}, Initialize);
		TestTrue(TEXT("Prepare requested deferred release of its own candidate lease"), Adapter->bAccepted);
		TestEqual(TEXT("Deferred release yields actor invalidated"), Cancelled.Error, EActorPoolAcquireError::ActorInvalidated);
		TestNull(TEXT("Cancelled acquire supplies no actor"), Cancelled.Actor);
		TestFalse(TEXT("Cancelled acquire supplies no lease"), Cancelled.Handle.IsSet());
		TestEqual(TEXT("Cancelled acquire skips its initializer"), InitializeCalls, 0);
		TestEqual(TEXT("Cancelled acquire skips enable"), Adapter->EnableCalls, 0);
		TestEqual(TEXT("Cleanup ran exactly once before Acquire returned"), Adapter->CancelledResetCalls, 1);
		TestTrue(TEXT("Reset could not resolve the cancelled lease"), Adapter->bResetSawInvalidHandle);
		TestEqual(TEXT("Cleanup returned the actor to free capacity"), Service->GetStats(Pool.Id).Free, 1);
		TestTrue(TEXT("Cancelled acquire preserved pool invariants"), Service->ValidatePool(Pool.Id));

		Adapter->bCancelPrepare = false;
		const FActorPoolAcquireResult Active = Service->AcquireInitialized(Pool.Id, {}, Initialize);
		if (!TestTrue(TEXT("Normal acquire can reuse the cleaned actor"), Active.Succeeded() && Active.Actor == Adapter->CancelledActor.Get()))
		{
			return false;
		}
		TestEqual(TEXT("Normal acquire invokes the initializer"), InitializeCalls, 1);
		TestEqual(TEXT("Normal acquire enables the actor"), Adapter->EnableCalls, 1);
		TestTrue(TEXT("Normal acquire advances the cancelled generation"), Active.Handle.Generation > Adapter->CancelledHandle.Generation);
		TestNull(TEXT("Cancelled generation stays invalid after reuse"), Service->Resolve(Adapter->CancelledHandle));

		TestTrue(TEXT("Start draining the pool"), Service->UnregisterPool(Pool.Id, EActorPoolRemovalPolicy::Drain));
		Service->Tick(0.0f);
		TestTrue(TEXT("Drain preserves the outstanding lease"), Service->Resolve(Active.Handle) == Active.Actor);
		TestFalse(TEXT("Draining pool still retains the provider"), Service->UnregisterAdapter(AdapterName));
		TestEqual(TEXT("Final release retires the draining actor"), Service->Release(Active.Handle, EActorPoolReleaseReason::Completed),
			EActorPoolReleaseResult::Retired);
		for (int32 Visit = 0; Visit < 8 && Service->EnumeratePools().Contains(Pool.Id); ++Visit)
		{
			Service->Tick(0.0f);
		}
		TestEqual(TEXT("Retirement invoked the adapter before removing its plan"), Adapter->RetireCalls, 1);
		TestFalse(TEXT("Drain removed the pool"), Service->EnumeratePools().Contains(Pool.Id));
		TestTrue(TEXT("Provider can unregister after all compiled plans retire"), Service->UnregisterAdapter(AdapterName));
		return true;
	}
} // namespace ActorPool::Tests

#endif
