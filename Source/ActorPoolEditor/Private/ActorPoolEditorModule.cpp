#include "ActorPoolInspector.h"

#include "Framework/Docking/TabManager.h"
#include "Modules/ModuleManager.h"
#include "Widgets/Docking/SDockTab.h"
#include "WorkspaceMenuStructure.h"
#include "WorkspaceMenuStructureModule.h"

#define LOCTEXT_NAMESPACE "ActorPoolEditorModule"

namespace ActorPool::Editor
{
	class FActorPoolEditorModule final : public IModuleInterface
	{
	public:
		void StartupModule() override
		{
			if (IsRunningCommandlet())
			{
				return;
			}
			FGlobalTabmanager::Get()->RegisterNomadTabSpawner(TabId, FOnSpawnTab::CreateRaw(this, &FActorPoolEditorModule::SpawnTab)).SetDisplayName(LOCTEXT("TabName", "Actor Pool Inspector")).SetTooltipText(LOCTEXT("TabTooltip", "Inspect and manage pools in a selected Play In Editor world")).SetGroup(WorkspaceMenu::GetMenuStructure().GetDeveloperToolsMiscCategory());
			bRegistered = true;
		}

		void ShutdownModule() override
		{
			if (bRegistered)
			{
				if (const TSharedPtr<SDockTab> Tab = InspectorTab.Pin())
				{
					Tab->RequestCloseTab();
				}
				FGlobalTabmanager::Get()->UnregisterNomadTabSpawner(TabId);
			}
		}

		bool SupportsDynamicReloading() override { return false; }

	private:
		TSharedRef<SDockTab> SpawnTab(const FSpawnTabArgs&)
		{
			TSharedRef<SDockTab> Tab = SNew(SDockTab).TabRole(NomadTab)
										   [SNew(SActorPoolInspector)];
			InspectorTab = Tab;
			return Tab;
		}

		const FName TabId = TEXT("ActorPoolInspector");
		TWeakPtr<SDockTab> InspectorTab;
		bool bRegistered = false;
	};
} // namespace ActorPool::Editor

IMPLEMENT_MODULE(ActorPool::Editor::FActorPoolEditorModule, ActorPoolEditor)

#undef LOCTEXT_NAMESPACE
