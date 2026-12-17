#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, ActorPoolNiagaraTests)

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolNiagaraActor.h"
	#include "ActorPoolNiagaraAdapter.h"
	#include "ActorPoolSubsystem.h"
	#include "Engine/Engine.h"
	#include "Engine/World.h"
	#include "GameFramework/WorldSettings.h"
	#include "Misc/AutomationTest.h"
	#include "NiagaraComponent.h"
	#include "NiagaraComponentPoolMethodEnum.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolNiagaraContractTest, "ActorPool.Niagara.Contract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolNiagaraContractTest::RunTest(const FString& Parameters)
{
	const AActorPoolNiagaraActor* ClassDefaults = GetDefault<AActorPoolNiagaraActor>();
	const UNiagaraComponent* Effect = ClassDefaults->GetEffectComponent();
	if (!TestNotNull(TEXT("The companion owns an effect component"), Effect))
	{
		return false;
	}
	TestTrue(TEXT("The effect is the actor root"), Effect == ClassDefaults->GetRootComponent());
	TestFalse(TEXT("The effect starts inactive"), Effect->bAutoActivate);
	TestFalse(TEXT("The cosmetic actor does not collide"), ClassDefaults->GetActorEnableCollision());
	TestEqual(TEXT("Niagara component pooling does not share ownership"), Effect->PoolingMethod, ENCPoolMethod::None);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolNiagaraEligibilityTest, "ActorPool.Niagara.MissingSystem",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FActorPoolNiagaraEligibilityTest::RunTest(const FString& Parameters)
{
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
	} Fixture;
	if (!TestNotNull(TEXT("Temporary game world"), Fixture.World))
	{
		return false;
	}

	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(Fixture.World);
	Fixture.World->InitializeActorsForPlay(FURL());
	Fixture.World->BeginPlay();
	Fixture.World->GetWorldSettings()->NotifyBeginPlay();
	UActorPoolSubsystem* Service = Fixture.World->GetSubsystem<UActorPoolSubsystem>();
	if (!TestNotNull(TEXT("World actor pool service"), Service))
	{
		return false;
	}

	if (!TestTrue(TEXT("World opts into the Niagara adapter"), ActorPoolNiagara::RegisterAdapter(*Service)))
	{
		return false;
	}
	TestFalse(TEXT("Duplicate adapter registration is rejected"), ActorPoolNiagara::RegisterAdapter(*Service));
	TestTrue(TEXT("Unused adapter can be removed"), ActorPoolNiagara::UnregisterAdapter(*Service));
	TestTrue(TEXT("Removed adapter can be registered again"), ActorPoolNiagara::RegisterAdapter(*Service));

	FActorPoolDefinition Definition;
	Definition.ActorClass = AActorPoolNiagaraActor::StaticClass();
	Definition.ProfileName = TEXT("MissingNiagaraSystem");
	Definition.Options.Lifecycle = EActorPoolLifecycleTier::StrictCustom;
	Definition.Options.AdapterName = ActorPoolNiagara::GetAdapterName();
	Definition.Options.MaxCapacity = 1;

	const FActorPoolRegistrationResult Registration = Service->RegisterPool(Definition);
	if (!TestTrue(TEXT("Profile resolves its explicit adapter"), Registration.Succeeded()))
	{
		return false;
	}
	TestEqual(TEXT("Actor with no CPU system cannot prewarm"), Service->PrewarmImmediate(Registration.Id, 1), 0);
	TestEqual(TEXT("Rejected actor releases its physical admission"), Service->GetStats(Registration.Id).Live, 0);
	TestTrue(TEXT("Rejected effect preserves registry invariants"), Service->ValidatePool(Registration.Id));
	return true;
}

#endif
