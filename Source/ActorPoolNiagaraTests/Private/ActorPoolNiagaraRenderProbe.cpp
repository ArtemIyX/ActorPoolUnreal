#include "ActorPoolNiagaraRenderProbe.h"

#include "NiagaraComponent.h"
#include "NiagaraSystem.h"

namespace
{
	UNiagaraSystem* LoadBurstSystem()
	{
		return LoadObject<UNiagaraSystem>(nullptr,
			TEXT("/Niagara/DefaultAssets/Templates/Systems/SimpleExplosion.SimpleExplosion"));
	}
} // namespace

void AActorPoolNiagaraRenderProbe::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	GetEffectComponent()->SetAsset(LoadBurstSystem());
}

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

	#include "ActorPoolNiagaraAdapter.h"
	#include "ActorPoolSubsystem.h"
	#include "Components/SceneCaptureComponent2D.h"
	#include "Engine/Engine.h"
	#include "Engine/SceneCapture2D.h"
	#include "Engine/TextureRenderTarget2D.h"
	#include "Engine/World.h"
	#include "GameFramework/WorldSettings.h"
	#include "Misc/App.h"
	#include "Misc/AutomationTest.h"
	#include "Misc/CommandLine.h"
	#include "Misc/Parse.h"
	#include "NiagaraSystemInstanceController.h"
	#include "RHIGlobals.h"

namespace
{
	class FRenderProbeFrames final : public IAutomationLatentCommand
	{
	public:
		explicit FRenderProbeFrames(TFunction<bool()>&& InUpdate) : UpdateFrame(MoveTemp(InUpdate)) {}
		bool Update() override { return UpdateFrame(); }

	private:
		TFunction<bool()> UpdateFrame;
	};
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolNiagaraRenderedReuseTest, "ActorPool.Niagara.RenderedReuse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolNiagaraRenderedReuseTest::RunTest(const FString& Parameters)
{
	if (!FParse::Param(FCommandLine::Get(), TEXT("ActorPoolRenderProbe")))
	{
		AddInfo(TEXT("Use -ActorPoolRenderProbe with a rendering RHI to run the scene-capture probe."));
		return true;
	}

	if (!TestTrue(TEXT("Process can render on a real RHI"), FApp::CanEverRender() && !GUsingNullRHI))
	{
		return false;
	}

	UNiagaraSystem* System = LoadBurstSystem();
	if (!TestNotNull(TEXT("Engine CPU Niagara burst fixture"), System))
	{
		return false;
	}
	System->WaitForCompilationComplete(false, false);
	if (!TestTrue(TEXT("Fixture is a compiled CPU system"), System->IsReadyToRun() && System->IsValid() && !System->HasAnyGPUEmitters()))
	{
		return false;
	}

	struct FFixture
	{
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);

		~FFixture()
		{
			if (World)
			{
				World->BeginTearingDown();
				World->EndPlay(EEndPlayReason::Quit);
				World->DestroyWorld(false);
				GEngine->DestroyWorldContext(World);
			}
		}
	};
	const TSharedRef<FFixture> Fixture = MakeShared<FFixture>();
	UWorld* World = Fixture->World;
	if (!TestNotNull(TEXT("Temporary rendering world"), World))
	{
		return false;
	}
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	World->GetWorldSettings()->NotifyBeginPlay();
	UActorPoolSubsystem* Service = World->GetSubsystem<UActorPoolSubsystem>();
	if (!TestNotNull(TEXT("Actor pool service"), Service)
		|| !TestTrue(TEXT("Niagara adapter registered"), ActorPoolNiagara::RegisterAdapter(*Service)))
	{
		return false;
	}

	FActorPoolDefinition Definition;
	Definition.ActorClass = AActorPoolNiagaraRenderProbe::StaticClass();
	Definition.ProfileName = TEXT("RenderedCpuBurst");
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::StrictCustom;
	Definition.Options.AdapterName = ActorPoolNiagara::GetAdapterName();
	Definition.Options.MaxCapacity = 1;
	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Register burst pool"), Registration.Succeeded())
		|| !TestEqual(TEXT("Prewarm one inactive burst"), Service->PrewarmImmediate(Registration.Id, 1), 1))
	{
		return false;
	}

	ASceneCapture2D* Camera = World->SpawnActor<ASceneCapture2D>(FVector(-1000.0, 0.0, 0.0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Scene capture camera"), Camera))
	{
		return false;
	}
	USceneCaptureComponent2D* Capture = Camera->GetCaptureComponent2D();
	Capture->FOVAngle = 40.0f;
	Capture->ShowFlags.SetParticles(true);
	Capture->TextureTarget = NewObject<UTextureRenderTarget2D>(Capture);
	Capture->TextureTarget->InitCustomFormat(128, 128, PF_FloatRGBA, true);
	Capture->CaptureSource = SCS_SceneColorHDR;
	Capture->bCaptureEveryFrame = false;
	Capture->bCaptureOnMovement = false;
	const auto ReadCapture = [Capture](TArray<FLinearColor>& Pixels) {
		Capture->CaptureScene();
		return Capture->TextureTarget->GameThread_GetRenderTargetResource()->ReadLinearColorPixels(Pixels);
	};
	TArray<FLinearColor> IdlePixels;
	if (!TestTrue(TEXT("Read blank capture before activation"), ReadCapture(IdlePixels)))
	{
		return false;
	}

	const auto First = Service->Acquire<AActorPoolNiagaraRenderProbe>(Registration.Id, {});
	if (!TestTrue(TEXT("First burst lease activates"), First.Succeeded()))
	{
		return false;
	}
	UNiagaraComponent* Effect = First.Actor->GetEffectComponent();
	ADD_LATENT_AUTOMATION_COMMAND(FRenderProbeFrames(
		[this, Fixture, Service, Pool = Registration.Id, First, Effect, ReadCapture, Frame = 0, FirstAge = 0.0f,
			bFirstVisible = false, IdlePixels = MoveTemp(IdlePixels), SecondHandle = FActorPoolHandle()]() mutable {
			Fixture->World->Tick(LEVELTICK_All, 1.0f / 30.0f);
			++Frame;
			if (!SecondHandle.IsSet())
			{
				if (Frame == 8)
				{
					const auto Controller = Effect->GetSystemInstanceController();
					if (!TestNotNull(TEXT("First lease has a Niagara system instance"), Controller.Get()))
					{
						return true;
					}
					FirstAge = Controller->GetAge();
					TestTrue(TEXT("The first simulation advanced"), FirstAge > 0.0f);
				}
				if (!bFirstVisible && Frame % 4 == 0 && !Effect->IsComplete())
				{
					TArray<FLinearColor> Pixels;
					bFirstVisible = ReadCapture(Pixels) && Pixels != IdlePixels;
				}
				if (Frame < 8 || (!Effect->IsComplete() && Frame < 300))
				{
					return false;
				}

				TestTrue(TEXT("CPU burst completes naturally"), Effect->IsComplete());
				TestEqual(TEXT("Completed lease releases"), Service->Release(First.Handle, EActorPoolReleaseReason::Completed),
					EActorPoolReleaseResult::Released);
				TestFalse(TEXT("Free component is inactive"), Effect->IsActive());
				TestFalse(TEXT("Free component suppresses rendering"), Effect->GetRenderingEnabled());
				TestTrue(TEXT("First burst contributed rendered pixels"), bFirstVisible);

				const auto Second = Service->Acquire<AActorPoolNiagaraRenderProbe>(Pool, {});
				if (!TestTrue(TEXT("Second burst lease activates"), Second.Succeeded()))
				{
					return true;
				}

				TestTrue(TEXT("Second lease reuses the physical actor"), Second.Actor == First.Actor);
				TestFalse(TEXT("First lease stays stale"), Service->IsLeaseActive(First.Handle));
				TestTrue(TEXT("Reacquire reenables rendering"), Effect->GetRenderingEnabled());
				const auto Controller = Effect->GetSystemInstanceController();
				if (!TestNotNull(TEXT("Second lease has a Niagara system instance"), Controller.Get()))
				{
					return true;
				}
				TestTrue(TEXT("Simulation age resets before reuse"), Controller->GetAge() < FirstAge);
				SecondHandle = Second.Handle;
				Frame = 0;
				return false;
			}

			if (Frame < 8)
			{
				return false;
			}
			TestTrue(TEXT("Reused effect is still simulating before early release"), Effect->IsActive() && !Effect->IsComplete());
			TArray<FLinearColor> SecondPixels;
			TestTrue(TEXT("Read pixels during reused lease"), ReadCapture(SecondPixels));
			TestTrue(TEXT("Reused effect contributes fresh rendered pixels"), SecondPixels != IdlePixels);
			TestEqual(TEXT("Active burst can release before natural completion"), Service->Release(SecondHandle, EActorPoolReleaseReason::Completed),
				EActorPoolReleaseResult::Released);
			TArray<FLinearColor> ResetPixels;
			TestTrue(TEXT("Read pixels after immediate release"), ReadCapture(ResetPixels));
			TestTrue(TEXT("Immediate release clears rendered output"), ResetPixels == IdlePixels);
			TestTrue(TEXT("Pool remains internally valid"), Service->ValidatePool(Pool));
			return true;
		}));
	return true;
}

#endif
