#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolInspector.h"
	#include "ActorPoolProfile.h"
	#include "ActorPoolProfileValidator.h"
	#include "ActorPoolSubsystem.h"
	#include "AssetRegistry/AssetData.h"
	#include "Engine/TriggerBox.h"
	#include "Misc/DataValidation.h"
	#include "Engine/Engine.h"
	#include "Engine/World.h"

namespace ActorPool::Editor
{
	namespace
	{
		class FInspectorTestWorld
		{
		public:
			explicit FInspectorTestWorld(EWorldType::Type Type, int32 Instance = INDEX_NONE)
			{
				World = UWorld::CreateWorld(Type, false);
				if (World)
				{
					FWorldContext& Context = GEngine->CreateNewWorldContext(Type);
					Context.PIEInstance = Instance;
					Context.SetCurrentWorld(World);
				}
			}

			~FInspectorTestWorld()
			{
				if (World)
				{
					World->BeginTearingDown();
					World->DestroyWorld(false);
					GEngine->DestroyWorldContext(World);
				}
			}

			UWorld* World = nullptr;
		};
	} // namespace

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolInspectorWorldTest, "ActorPool.Editor.Inspector.WorldIsolation",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolInspectorWorldTest::RunTest(const FString& Parameters)
	{
		FInspectorTestWorld Game(EWorldType::Game);
		FInspectorTestWorld First(EWorldType::PIE, 101);
		FInspectorTestWorld Second(EWorldType::PIE, 102);
		if (!Game.World || !First.World || !Second.World)
		{
			AddError(TEXT("Fixture could not create game and PIE worlds."));
			return false;
		}

		const TArray<TSharedPtr<FPieInstance>> Worlds = GetPieInstances();
		const auto Find = [&Worlds](UWorld* World) {
			const TSharedPtr<FPieInstance>* Item = Worlds.FindByPredicate([World](const TSharedPtr<FPieInstance>& Choice) {
				return Choice->World.Get() == World;
			});
			return Item ? *Item : TSharedPtr<FPieInstance>();
		};

		TestFalse(TEXT("Game world is never offered as a PIE choice"), Find(Game.World).IsValid());
		const TSharedPtr<FPieInstance> FirstChoice = Find(First.World);
		const TSharedPtr<FPieInstance> SecondChoice = Find(Second.World);
		if (!TestTrue(TEXT("Both PIE instances are individually selectable"), FirstChoice && SecondChoice))
		{
			return false;
		}

		TestTrue(TEXT("First choice contains explicit instance ID"), FirstChoice->Label.Contains(TEXT("101")));
		TestTrue(TEXT("Second choice contains explicit instance ID"), SecondChoice->Label.Contains(TEXT("102")));
		TestTrue(TEXT("Commands on first choice target only its service"),
			ResolveService(FirstChoice) && ResolveService(FirstChoice) == First.World->GetSubsystem<UActorPoolSubsystem>());
		TestTrue(TEXT("Commands on second choice target only its service"),
			ResolveService(SecondChoice) && ResolveService(SecondChoice) == Second.World->GetSubsystem<UActorPoolSubsystem>());

		First.World->BeginTearingDown();
		TestNull(TEXT("Closing world refuses actions despite a previously selected item"), ResolveService(FirstChoice));
		TestNotNull(TEXT("Second world remains independently actionable"), ResolveService(SecondChoice));
		return true;
	}

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolInspectorExportTest, "ActorPool.Editor.Inspector.SnapshotCsv",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolInspectorExportTest::RunTest(const FString& Parameters)
	{
		TSharedPtr<FPoolRow> Row = MakeShared<FPoolRow>();
		Row->Id.WorldEpoch = 5;
		Row->Id.Value = 7;
		Row->Snapshot.ActorClassName = TEXT("TestActor");
		Row->Snapshot.ProfileName = TEXT("Profile,\"Quoted\"");
		Row->Snapshot.Active = 2;
		Row->Snapshot.MaxCapacity = 8;
		const TArray<TSharedPtr<FPoolRow>> Rows{ Row };
		const FString Csv = BuildSnapshotCsv(Rows);
		TestTrue(TEXT("CSV includes identifiers and reports counts"), Csv.Contains(TEXT("world_epoch,pool_id,class,profile")) && Csv.Contains(TEXT("5,7,\"TestActor\",\"Profile,\"\"Quoted\"\"\"")));
		TestTrue(TEXT("CSV includes the active and configured capacity snapshot"), Csv.Contains(TEXT("\",2,0,0,0,8,")));
		return true;
	}
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolProfileValidationTest, "ActorPool.Editor.Inspector.ProfileValidation",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

	bool FActorPoolProfileValidationTest::RunTest(const FString& Parameters)
	{
		UActorPoolProfile* Profile = NewObject<UActorPoolProfile>();
		Profile->ActorClass = TSoftClassPtr<AActor>(ATriggerBox::StaticClass());
		UActorPoolProfileValidator* Validator = NewObject<UActorPoolProfileValidator>();
		FDataValidationContext ValidContext;
		const FAssetData AssetData(Profile);
		TestTrue(TEXT("Profile validator accepts the Actor Pool Profile asset type"),
			Validator->CanValidateAsset_Implementation(AssetData, Profile, ValidContext));
		TestEqual(TEXT("Valid bounded local profile passes"), Validator->ValidateLoadedAsset(AssetData, Profile, ValidContext),
			EDataValidationResult::Valid);

		Profile->Options.MinCapacity = 3;
		Profile->Options.MaxCapacity = 1;
		FDataValidationContext LimitsContext;
		TestEqual(TEXT("Impossible min/max caps fail validation"), Validator->ValidateLoadedAsset(AssetData, Profile, LimitsContext),
			EDataValidationResult::Invalid);

		Profile->Options.MinCapacity = 0;
		Profile->Options.Lifecycle = EActorPoolLifecycleTier::StrictCustom;
		FDataValidationContext AdapterContext;
		TestEqual(TEXT("Strict custom lifecycle requires an adapter"), Validator->ValidateLoadedAsset(AssetData, Profile, AdapterContext),
			EDataValidationResult::Invalid);
		return true;
	}
} // namespace ActorPool::Editor

#endif
