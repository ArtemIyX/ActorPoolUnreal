#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

	#include "ActorPoolSubsystem.h"
	#include "Editor.h"
	#include "Engine/Engine.h"
	#include "Engine/TargetPoint.h"
	#include "Engine/World.h"
	#include "Framework/Application/SlateApplication.h"
	#include "Framework/Docking/TabManager.h"
	#include "GameFramework/GameModeBase.h"
	#include "HAL/PlatformTime.h"
	#include "Input/Events.h"
	#include "InputCoreTypes.h"
	#include "Layout/Children.h"
	#include "Misc/App.h"
	#include "PlayInEditorDataTypes.h"
	#include "Settings/LevelEditorPlaySettings.h"
	#include "Tests/AutomationEditorCommon.h"
	#include "UObject/StrongObjectPtr.h"
	#include "Widgets/Docking/SDockTab.h"
	#include "Widgets/Text/STextBlock.h"

namespace
{
	const FName InspectorTabId = TEXT("ActorPoolInspector");
	const FName ProbeProfile = TEXT("SlatePIEPoolProbe");
	constexpr double StageTimeoutSeconds = 30.0;

	enum class EStage : uint8
	{
		WaitForPIE,
		OpenPicker,
		SelectWorld,
		CheckPoolRow,
		WaitForPIEEnd,
	};

	TSharedPtr<SWidget> FindWidget(const TSharedRef<SWidget>& Root, TFunctionRef<bool(const SWidget&)> Matches)
	{
		if (Matches(Root.Get()))
		{
			return Root;
		}
		FChildren* Children = Root->GetChildren();
		for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
		{
			if (TSharedPtr<SWidget> Result = FindWidget(Children->GetChildAt(Index), Matches))
			{
				return Result;
			}
		}
		return nullptr;
	}

	bool HasText(const TSharedRef<SWidget>& Root, const FString& Needle)
	{
		return FindWidget(Root, [&Needle](const SWidget& Widget) {
			return Widget.GetType() == TEXT("STextBlock")
				&& static_cast<const STextBlock&>(Widget).GetText().ToString().Contains(Needle);
		}).IsValid();
	}

	UWorld* FindPIEWorld()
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

	bool PressSlateKey(const FKey& Key)
	{
		const FKeyEvent Event(Key, FModifierKeysState(), 0, false, 0, 0);
		const bool bHandled = FSlateApplication::Get().ProcessKeyDownEvent(Event);
		FSlateApplication::Get().ProcessKeyUpEvent(Event);
		return bHandled;
	}

	struct FInspectorPIEState
	{
		FInspectorPIEState(FAutomationTestBase& InTest, TSharedRef<SDockTab> InTab)
			: Test(InTest)
			, Tab(MoveTemp(InTab))
			, Settings(NewObject<ULevelEditorPlaySettings>())
		{
		}

		void Watch(EStage Next)
		{
			Stage = Next;
			Deadline = FPlatformTime::Seconds() + StageTimeoutSeconds;
		}

		void StopPIE()
		{
			FEndPlayMapCommand().Update();
			Watch(EStage::WaitForPIEEnd);
		}

		FAutomationTestBase& Test;
		TSharedRef<SDockTab> Tab;
		TStrongObjectPtr<ULevelEditorPlaySettings> Settings;
		EStage Stage = EStage::WaitForPIE;
		double Deadline = 0.0;
		bool bSawPoolRow = false;
	};
} // namespace

DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FActorPoolInspectorPIECommand, TSharedPtr<FInspectorPIEState>, State);

bool FActorPoolInspectorPIECommand::Update()
{
	UWorld* World = FindPIEWorld();
	const TSharedRef<SWidget> Content = State->Tab->GetContent();

	switch (State->Stage)
	{
		case EStage::WaitForPIE:
			if (World && World->HasBegunPlay())
			{
				UActorPoolSubsystem* Pool = World->GetSubsystem<UActorPoolSubsystem>();
				FActorPoolDefinition Definition;
				Definition.ActorClass = ATargetPoint::StaticClass();
				Definition.ProfileName = ProbeProfile;
				Definition.Options.MaxCapacity = 1;
				if (!State->Test.TestTrue(TEXT("Register a pool in the real PIE game world"),
						Pool && Pool->RegisterPool(Definition).Succeeded()))
				{
					State->StopPIE();
					return false;
				}
				State->Watch(EStage::OpenPicker);
				return false;
			}
			break;
		case EStage::OpenPicker:
			if (HasText(Content, TEXT("Select PIE world")))
			{
				const TSharedPtr<SWidget> Picker = FindWidget(Content, [](const SWidget& Widget) {
					return Widget.GetTypeAsString().StartsWith(TEXT("SComboBox"));
				});
				if (!State->Test.TestTrue(TEXT("Open the inspector world picker via Slate focus and Enter"),
						Picker && FSlateApplication::Get().SetKeyboardFocus(Picker) && PressSlateKey(EKeys::Enter)))
				{
					State->StopPIE();
					return false;
				}
				State->Watch(EStage::SelectWorld);
				return false;
			}
			break;
		case EStage::SelectWorld:
			if (const TSharedPtr<SWidget> Focused = FSlateApplication::Get().GetUserFocusedWidget(0);
				Focused && (Focused->GetType() == TEXT("SComboListType") || Focused->GetTypeAsString().StartsWith(TEXT("SListView"))))
			{
				const bool bSelected = PressSlateKey(EKeys::Down) && PressSlateKey(EKeys::Enter);
				if (!State->Test.TestTrue(TEXT("Select the live PIE option through the menu list"), bSelected))
				{
					State->StopPIE();
					return false;
				}
				State->Watch(EStage::CheckPoolRow);
				return false;
			}
			break;
		case EStage::CheckPoolRow:
			if (HasText(Content, ProbeProfile.ToString()))
			{
				State->bSawPoolRow = true;
				State->Test.AddInfo(TEXT("The real inspector tab displayed its selected PIE pool row."));
				State->StopPIE();
				return false;
			}
			break;
		case EStage::WaitForPIEEnd:
			if (!World && !GEditor->IsPlaySessionInProgress()
				&& HasText(Content, TEXT("Start Play In Editor")) && !HasText(Content, ProbeProfile.ToString()))
			{
				if (State->bSawPoolRow)
				{
					State->Test.AddInfo(TEXT("The real inspector picker and pool row cleared after PIE teardown."));
				}
				State->Test.TestTrue(TEXT("Close the real inspector nomad tab"), State->Tab->RequestCloseTab());
				return true;
			}
			break;
	}

	if (FPlatformTime::Seconds() < State->Deadline)
	{
		return false;
	}
	const TSharedPtr<SWidget> Focused = FSlateApplication::Get().GetUserFocusedWidget(0);
	State->Test.AddError(FString::Printf(TEXT("Inspector PIE fixture timed out at stage %d with focus on %s."),
		static_cast<int32>(State->Stage), Focused ? *Focused->GetTypeAsString() : TEXT("nothing")));
	GEditor->CancelRequestPlaySession();
	if (State->Stage != EStage::WaitForPIEEnd && GEditor->IsPlaySessionInProgress())
	{
		State->StopPIE();
		return false;
	}
	State->Tab->RequestCloseTab();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FActorPoolInspectorSlatePIE, "InspectorSlate.PIEWorldSelection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter | EAutomationTestFlags::NonNullRHI)

bool FActorPoolInspectorSlatePIE::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("The real Slate tab requires a rendering-capable editor"), FApp::CanEverRender()))
	{
		return false;
	}
	if (!TestTrue(TEXT("Editor has a map, Slate, and no existing PIE session"),
			GEditor && GEngine && FSlateApplication::IsInitialized() && GEditor->GetEditorWorldContext().World()
				&& !GEditor->IsPlaySessionInProgress() && !FindPIEWorld()))
	{
		return false;
	}
	const TSharedRef<FGlobalTabmanager> Tabs = FGlobalTabmanager::Get();
	if (!TestFalse(TEXT("Inspector tab is initially closed"), Tabs->FindExistingLiveTab(InspectorTabId).IsValid()))
	{
		return false;
	}
	const TSharedPtr<SDockTab> Tab = Tabs->TryInvokeTab(InspectorTabId);
	if (!TestTrue(TEXT("Open normal ActorPool inspector nomad tab"), Tab && Tabs->FindExistingLiveTab(InspectorTabId) == Tab))
	{
		return false;
	}

	const TSharedPtr<FInspectorPIEState> State = MakeShared<FInspectorPIEState>(*this, Tab.ToSharedRef());
	State->Settings->SetPlayNetMode(PIE_Standalone);
	State->Settings->SetRunUnderOneProcess(true);
	State->Settings->SetPlayNumberOfClients(1);
	State->Settings->bLaunchSeparateServer = false;

	FRequestPlaySessionParams Request;
	Request.EditorPlaySettings = State->Settings.Get();
	Request.bAllowOnlineSubsystem = false;
	Request.GameModeOverride = AGameModeBase::StaticClass();
	Request.StartLocation = FVector(0.0, 0.0, 500.0);
	GEditor->RequestPlaySession(Request);
	State->Watch(EStage::WaitForPIE);
	ADD_LATENT_AUTOMATION_COMMAND(FActorPoolInspectorPIECommand(State));
	return true;
}

#endif
