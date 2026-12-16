#include "Misc/AutomationTest.h"

#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolAdapter.h"
	#include "ActorPoolAutomationFixture.h"
	#include "Editor.h"
	#include "GameFramework/GameModeBase.h"
	#include "HAL/PlatformTime.h"
	#include "Modules/ModuleManager.h"
	#include "PlayInEditorDataTypes.h"
	#include "Settings/LevelEditorPlaySettings.h"
	#include "Tests/AutomationEditorCommon.h"
	#include "UObject/StrongObjectPtr.h"

namespace ActorPool::Tests
{
	namespace
	{
		const FName TestProviderName(TEXT("PIEProviderPolicyAutomation"));
		const FName RuntimeModuleName(TEXT("ActorPool"));
		constexpr double StageTimeoutSeconds = 30.0;

		enum class EPIEProviderStage : uint8
		{
			WaitForFirstGame,
			WaitForFirstEnd,
			WaitForRestart,
			WaitForRestartEnd,
			WaitForAbortedEnd
		};

		class FPIEPolicyProvider final : public IActorPoolAdapter
		{
		public:
			bool Supports(const AActor& Actor) const override { return Actor.IsA<ATargetPoint>(); }
		};

		struct FPIEProviderState
		{
			explicit FPIEProviderState(FAutomationTestBase& InTest)
				: Test(InTest)
				, PlaySettings(NewObject<ULevelEditorPlaySettings>())
			{
				PlaySettings->SetPlayNetMode(PIE_Standalone);
				PlaySettings->SetRunUnderOneProcess(true);
				PlaySettings->SetPlayNumberOfClients(1);
				PlaySettings->bLaunchSeparateServer = false;
			}

			void Watch(EPIEProviderStage NextStage)
			{
				Stage = NextStage;
				Deadline = FPlatformTime::Seconds() + StageTimeoutSeconds;
			}

			void Start(EPIEProviderStage NextStage)
			{
				FRequestPlaySessionParams Request;
				Request.EditorPlaySettings = PlaySettings.Get();
				Request.bAllowOnlineSubsystem = false;
				Request.GameModeOverride = AGameModeBase::StaticClass();
				Request.StartLocation = FVector(0.0, 0.0, 500.0);
				GEditor->RequestPlaySession(Request);
				Watch(NextStage);
			}

			void End(EPIEProviderStage NextStage)
			{
				FEndPlayMapCommand().Update();
				Watch(NextStage);
			}

			FAutomationTestBase& Test;
			TStrongObjectPtr<ULevelEditorPlaySettings> PlaySettings;
			TWeakPtr<FPIEPolicyProvider> OldProvider;
			TWeakObjectPtr<UWorld> OldWorld;
			FActorPoolHandle OldLease;
			EPIEProviderStage Stage = EPIEProviderStage::WaitForFirstGame;
			double Deadline = 0.0;
		};

		UWorld* FindPlayingPIEWorld()
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				if (Context.WorldType == EWorldType::PIE)
				{
					return Context.World();
				}
			}
			return nullptr;
		}

		FActorPoolRegistrationResult RegisterProbePool(UActorPoolSubsystem& Service, FPIEProviderState& State,
			const TSharedRef<FPIEPolicyProvider>& Provider)
		{
			if (!State.Test.TestTrue(TEXT("Register provider for current PIE world"), Service.RegisterAdapter(TestProviderName, Provider)))
			{
				return {};
			}
			FActorPoolDefinition Definition = MakeDefinition();
			Definition.Options.Lifecycle = EActorPoolLifecycleTier::Managed;
			Definition.Options.AdapterName = TestProviderName;
			return Service.RegisterPool(Definition);
		}

		void ExercisePIEWorld(FPIEProviderState& State, UWorld& World, bool bRestart)
		{
			UActorPoolSubsystem* Service = World.GetSubsystem<UActorPoolSubsystem>();
			if (!State.Test.TestNotNull(TEXT("Real PIE world has ActorPool runtime subsystem"), Service))
			{
				return;
			}

			IModuleInterface* Runtime = FModuleManager::Get().GetModule(RuntimeModuleName);
			if (State.Test.TestNotNull(TEXT("ActorPool module stays loaded during PIE"), Runtime))
			{
				State.Test.TestFalse(TEXT("ActorPool disallows dynamic module unload/reload"), Runtime->SupportsDynamicReloading());
			}

			TSharedRef<FPIEPolicyProvider> Provider = MakeShared<FPIEPolicyProvider>();
			const FActorPoolRegistrationResult Pool = RegisterProbePool(*Service, State, Provider);
			if (!State.Test.TestTrue(TEXT("Register PIE adapter pool"), Pool.Succeeded())
				|| !State.Test.TestEqual(TEXT("Compile one actor activation plan"), Service->PrewarmImmediate(Pool.Id, 1), 1))
			{
				return;
			}

			const FActorPoolAcquireResult Acquire = Service->Acquire(Pool.Id, {});
			if (!State.Test.TestTrue(TEXT("A real PIE world issues a provider-backed lease"), Acquire.Succeeded()))
			{
				return;
			}
			State.Test.TestTrue(TEXT("Newly issued lease resolves in the current PIE world"), Service->Resolve(Acquire.Handle) == Acquire.Actor);
			State.Test.TestFalse(TEXT("Provider cannot unregister while a compiled plan is live"), Service->UnregisterAdapter(TestProviderName));
			if (!bRestart)
			{
				State.OldLease = Acquire.Handle;
				State.OldWorld = &World;
				State.OldProvider = Provider;
				return;
			}

			State.Test.TestTrue(TEXT("Restart creates a different PIE world"), State.OldWorld != TWeakObjectPtr<UWorld>(&World));
			State.Test.TestNotEqual(TEXT("Restart allocates a different world epoch"), State.OldLease.WorldEpoch, Acquire.Handle.WorldEpoch);
			State.Test.TestNull(TEXT("Old PIE lease cannot resolve in the restarted world"), Service->Resolve(State.OldLease));
			State.Test.TestEqual(TEXT("Old PIE lease release reports WrongWorld"),
				Service->Release(State.OldLease, EActorPoolReleaseReason::Completed), EActorPoolReleaseResult::WrongWorld);
			State.Test.TestTrue(TEXT("Old lease rejection leaves the new lease active"), Service->Resolve(Acquire.Handle) == Acquire.Actor);
		}
	} // namespace

	DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FActorPoolWaitForPIERestart, TSharedPtr<FPIEProviderState>, State);

	bool FActorPoolWaitForPIERestart::Update()
	{
		UWorld* World = FindPlayingPIEWorld();
		switch (State->Stage)
		{
			case EPIEProviderStage::WaitForFirstGame:
				if (World && World->HasBegunPlay())
				{
					ExercisePIEWorld(*State, *World, false);
					if (State->OldLease.IsSet())
					{
						State->Test.TestTrue(TEXT("PIE registry and compiled plan retain provider after the local reference drops"),
							State->OldProvider.IsValid());
					}
					State->End(EPIEProviderStage::WaitForFirstEnd);
					return false;
				}
				break;
			case EPIEProviderStage::WaitForFirstEnd:
				if (!World && !GEditor->IsPlaySessionInProgress())
				{
					State->Test.TestFalse(TEXT("Actual PIE teardown releases the provider"), State->OldProvider.IsValid());
					if (!State->OldLease.IsSet())
					{
						return true;
					}
					State->Start(EPIEProviderStage::WaitForRestart);
					return false;
				}
				break;
			case EPIEProviderStage::WaitForRestart:
				if (World && World->HasBegunPlay())
				{
					ExercisePIEWorld(*State, *World, true);
					State->End(EPIEProviderStage::WaitForRestartEnd);
					return false;
				}
				break;
			case EPIEProviderStage::WaitForRestartEnd:
			case EPIEProviderStage::WaitForAbortedEnd:
				if (!World && !GEditor->IsPlaySessionInProgress())
				{
					return true;
				}
				break;
		}
		if (FPlatformTime::Seconds() < State->Deadline)
		{
			return false;
		}

		State->Test.AddError(FString::Printf(TEXT("PIE provider lifecycle automation timed out in stage %d."),
			static_cast<int32>(State->Stage)));
		GEditor->CancelRequestPlaySession();
		if (GEditor->IsPlayingSessionInEditor() && State->Stage != EPIEProviderStage::WaitForAbortedEnd)
		{
			State->End(EPIEProviderStage::WaitForAbortedEnd);
			return false;
		}
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolPIEProviderPolicyTest, "ActorPool.Engine.World.PIEProviderRestart",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolPIEProviderPolicyTest::RunTest(const FString& Parameters)
	{
		if (!TestTrue(TEXT("The editor has a map open and no existing PIE session"),
				GEditor && GEngine && GEditor->GetEditorWorldContext().World() && !GEditor->IsPlaySessionInProgress() && !FindPlayingPIEWorld()))
		{
			return false;
		}

		TSharedPtr<FPIEProviderState> State = MakeShared<FPIEProviderState>(*this);
		State->Start(EPIEProviderStage::WaitForFirstGame);
		ADD_LATENT_AUTOMATION_COMMAND(FActorPoolWaitForPIERestart(State));
		return true;
	}
} // namespace ActorPool::Tests

#endif
