#include "ActorPoolInspector.h"

#include "ActorPoolSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SHeaderRow.h"

#define LOCTEXT_NAMESPACE "ActorPoolInspector"

namespace ActorPool::Editor
{
	namespace
	{
		constexpr double RefreshIntervalSeconds = 0.4;
		const FName IdentityColumn(TEXT("Identity"));
		const FName OccupancyColumn(TEXT("Occupancy"));
		const FName ReuseColumn(TEXT("Reuse"));
		const FName WorkColumn(TEXT("Work"));

		const TCHAR* NetModeName(ENetMode Mode)
		{
			switch (Mode)
			{
				case NM_Standalone:
					return TEXT("Standalone");
				case NM_DedicatedServer:
					return TEXT("Dedicated server");
				case NM_ListenServer:
					return TEXT("Listen server");
				case NM_Client:
					return TEXT("Client");
				default:
					return TEXT("Unknown");
			}
		}

		FString PoolNetworkMode(EActorPoolNetworkMode Mode)
		{
			return StaticEnum<EActorPoolNetworkMode>()->GetNameStringByValue(static_cast<int64>(Mode));
		}

		double Utilization(const FActorPoolStats& Stats)
		{
			return Stats.MaxCapacity > 0 ? static_cast<double>(Stats.Active) / Stats.MaxCapacity : 0.0;
		}

		FString CsvString(FString Value)
		{
			Value.ReplaceInline(TEXT("\""), TEXT("\"\""));
			return TEXT("\"") + Value + TEXT("\"");
		}

		class SActorPoolRow final : public SMultiColumnTableRow<TSharedPtr<FPoolRow>>
		{
		public:
			SLATE_BEGIN_ARGS(SActorPoolRow) {}
			SLATE_ARGUMENT(TSharedPtr<FPoolRow>, Row)
			SLATE_END_ARGS()

			void Construct(const FArguments& Arguments, const TSharedRef<STableViewBase>& Owner)
			{
				Row = Arguments._Row;
				SMultiColumnTableRow<TSharedPtr<FPoolRow>>::Construct(FSuperRowType::FArguments(), Owner);
			}

			TSharedRef<SWidget> GenerateWidgetForColumn(const FName& Column) override
			{
				const FActorPoolStats& Stats = Row->Snapshot;
				FString Label;
				if (Column == IdentityColumn)
				{
					Label = Row->Identity;
				}
				else if (Column == OccupancyColumn)
				{
					Label = FString::Printf(TEXT("%d / %d / %d / %d / %d   (peak %d)"),
						Stats.Active, Stats.Free, Stats.Quarantined, Stats.Live, Stats.MaxCapacity, Stats.PeakLive);
				}
				else if (Column == ReuseColumn)
				{
					const double Hit = Stats.AcquireAttempts > 0
						? 100.0 * static_cast<double>(Stats.WarmAcquisitions) / Stats.AcquireAttempts
						: 0.0;
					Label = FString::Printf(TEXT("%.1f%% warm, %lld misses"), Hit, Stats.Misses);
				}
				else if (Column == WorkColumn)
				{
					Label = FString::Printf(TEXT("%d / %d / %d   %.2f ms"),
						Stats.PendingPrewarm, Stats.PendingCommands, Stats.OverdueExpiry, Stats.SchedulerTimeMs);
				}

				const FString Details = FString::Printf(TEXT("%s\nCreated %lld   Retired %lld   Reset failures %lld\nMetadata %lld bytes   Scheduler overrun %.3f ms"),
					*Row->Identity, Stats.CreatedActors, Stats.RetiredActors, Stats.ResetFailures,
					Stats.EstimatedMetadataBytes, Stats.SchedulerOverrunMs);
				return SNew(STextBlock).Text(FText::FromString(Label)).ToolTipText(FText::FromString(Details));
			}

		private:
			TSharedPtr<FPoolRow> Row;
		};
	} // namespace

	TArray<TSharedPtr<FPieInstance>> GetPieInstances()
	{
		TArray<TSharedPtr<FPieInstance>> Instances;
		if (GEngine)
		{
			for (const FWorldContext& Context : GEngine->GetWorldContexts())
			{
				UWorld* World = Context.World();
				if (Context.WorldType == EWorldType::PIE && IsValid(World) && !World->bIsTearingDown)
				{
					const FString Label = FString::Printf(TEXT("PIE %d | %s | %s"), Context.PIEInstance,
						NetModeName(World->GetNetMode()), *World->GetMapName());
					Instances.Add(MakeShared<FPieInstance>(FPieInstance{ World, Label }));
				}
			}
		}
		return Instances;
	}

	UActorPoolSubsystem* ResolveService(const TSharedPtr<FPieInstance>& Instance)
	{
		UWorld* World = Instance ? Instance->World.Get() : nullptr;
		if (World && GEngine && World->WorldType == EWorldType::PIE && !World->bIsTearingDown)
		{
			const FWorldContext* Context = GEngine->GetWorldContextFromWorld(World);
			if (Context && Context->WorldType == EWorldType::PIE)
			{
				return World->GetSubsystem<UActorPoolSubsystem>();
			}
		}
		return nullptr;
	}

	FString BuildSnapshotCsv(TConstArrayView<TSharedPtr<FPoolRow>> Rows)
	{
		FString Csv = TEXT("world_epoch,pool_id,class,profile,scope,network_mode,active,free,quarantined,live,max,peak_live,acquire_attempts,warm,cold,misses,pending_prewarm,pending_commands,overdue_expiry,created,retired,reset_failures,metadata_bytes,scheduler_ms,scheduler_overrun_ms,snapshot_seconds\n");
		for (const TSharedPtr<FPoolRow>& Row : Rows)
		{
			const FActorPoolStats& Stats = Row->Snapshot;
			Csv += FString::Printf(TEXT("%llu,%u,%s,%s,%s,%s,%d,%d,%d,%d,%d,%d,%lld,%lld,%lld,%lld,%d,%d,%d,%lld,%lld,%lld,%lld,%.6f,%.6f,%.6f\n"),
				Row->Id.WorldEpoch, Row->Id.Value, *CsvString(Stats.ActorClassName.ToString()), *CsvString(Stats.ProfileName.ToString()),
				*CsvString(Stats.Scope.ToString()), *CsvString(PoolNetworkMode(Stats.NetworkMode)), Stats.Active, Stats.Free,
				Stats.Quarantined, Stats.Live, Stats.MaxCapacity, Stats.PeakLive, Stats.AcquireAttempts, Stats.WarmAcquisitions,
				Stats.ColdAcquisitions, Stats.Misses, Stats.PendingPrewarm, Stats.PendingCommands, Stats.OverdueExpiry,
				Stats.CreatedActors, Stats.RetiredActors, Stats.ResetFailures, Stats.EstimatedMetadataBytes, Stats.SchedulerTimeMs,
				Stats.SchedulerOverrunMs, Stats.SnapshotTimeSeconds);
		}
		return Csv;
	}

	void SActorPoolInspector::Construct(const FArguments&)
	{
		ChildSlot
			[SNew(SBorder).Padding(8)
					[SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 6)
							[SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
									[SAssignNew(WorldPicker, SComboBox<TSharedPtr<FPieInstance>>)
											.OptionsSource(&Worlds)
											.OnSelectionChanged(this, &SActorPoolInspector::SelectWorld)
											.OnGenerateWidget_Lambda([](TSharedPtr<FPieInstance> Item) {
												return SNew(STextBlock).Text(FText::FromString(Item->Label));
											})
												[SNew(STextBlock).Text(this, &SActorPoolInspector::WorldLabel)]]
								+ SHorizontalBox::Slot().FillWidth(1)
									[SNew(SSearchBox)
											.HintText(LOCTEXT("FilterHint", "Filter by class, profile, scope or network mode"))
											.OnTextChanged(this, &SActorPoolInspector::FilterChanged)]
								+ SHorizontalBox::Slot().AutoWidth().Padding(8, 0, 0, 0)
									[SNew(SButton).Text(this, &SActorPoolInspector::SortLabel).OnClicked(this, &SActorPoolInspector::CycleSort)]]
						+ SVerticalBox::Slot().FillHeight(1)
							[SAssignNew(PoolList, SListView<TSharedPtr<FPoolRow>>)
									.ListItemsSource(&Rows)
									.SelectionMode(ESelectionMode::Single)
									.OnSelectionChanged(this, &SActorPoolInspector::SelectPool)
									.OnGenerateRow_Lambda([](TSharedPtr<FPoolRow> Row, const TSharedRef<STableViewBase>& Owner) {
										return SNew(SActorPoolRow, Owner).Row(Row);
									})
									.HeaderRow(
										SNew(SHeaderRow)
										+ SHeaderRow::Column(IdentityColumn).DefaultLabel(LOCTEXT("PoolColumn", "Pool")).FillWidth(2)
										+ SHeaderRow::Column(OccupancyColumn).DefaultLabel(LOCTEXT("OccupancyColumn", "Active / Free / Quarantined / Live / Max")).FillWidth(1.5f)
										+ SHeaderRow::Column(ReuseColumn).DefaultLabel(LOCTEXT("ReuseColumn", "Warm hit rate / Misses"))
										+ SHeaderRow::Column(WorkColumn).DefaultLabel(LOCTEXT("WorkColumn", "Prewarm / Commands / Overdue / Scheduler")).FillWidth(1.5f))]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
							[SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 8, 0)
									[SNew(SSpinBox<int32>).MinValue(1).MaxValue(100000).MinDesiredWidth(56).Value(1).ToolTipText(LOCTEXT("CountHint", "Target free actors for prewarm, or maximum actors to trim")).OnValueChanged_Lambda([this](int32 Count) { RequestedCount = Count; })]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
									[SNew(SButton).Text(LOCTEXT("Prewarm", "Schedule Prewarm")).IsEnabled(this, &SActorPoolInspector::CanAct).OnClicked(this, &SActorPoolInspector::Apply, EAction::Prewarm)]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
									[SNew(SButton).Text(LOCTEXT("Trim", "Trim Idle")).IsEnabled(this, &SActorPoolInspector::CanAct).OnClicked(this, &SActorPoolInspector::Apply, EAction::Trim)]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
									[SNew(SButton).Text(LOCTEXT("Drain", "Drain")).IsEnabled(this, &SActorPoolInspector::CanAct).ToolTipText(LOCTEXT("DrainHint", "Stop new acquisitions and retire idle actors. Outstanding leases retire when released.")).OnClicked(this, &SActorPoolInspector::Apply, EAction::Drain)]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0, 0, 4, 0)
									[SNew(SButton).Text(LOCTEXT("Validate", "Validate")).IsEnabled(this, &SActorPoolInspector::CanAct).OnClicked(this, &SActorPoolInspector::Apply, EAction::Validate)]
								+ SHorizontalBox::Slot().AutoWidth()
									[SNew(SButton).Text(LOCTEXT("Export", "Export CSV")).IsEnabled_Lambda([this] { return !Rows.IsEmpty(); }).OnClicked(this, &SActorPoolInspector::ExportCsv)]]
						+ SVerticalBox::Slot().AutoHeight().Padding(0, 6, 0, 0)
							[SNew(STextBlock).Text(this, &SActorPoolInspector::GetStatus).AutoWrapText(true)]]];
		RefreshWorlds();
	}

	void SActorPoolInspector::Tick(const FGeometry& AllottedGeometry, double CurrentTime, float DeltaTime)
	{
		SCompoundWidget::Tick(AllottedGeometry, CurrentTime, DeltaTime);
		if (CurrentTime >= NextRefresh)
		{
			NextRefresh = CurrentTime + RefreshIntervalSeconds;
			RefreshWorlds();
			RefreshRows();
		}
	}

	void SActorPoolInspector::RefreshWorlds()
	{
		TArray<TSharedPtr<FPieInstance>> Current = GetPieInstances();
		if (Current.Num() == Worlds.Num())
		{
			bool bUnchanged = true;
			for (int32 Index = 0; Index < Current.Num(); ++Index)
			{
				bUnchanged &= Current[Index]->World == Worlds[Index]->World && Current[Index]->Label == Worlds[Index]->Label;
			}
			if (bUnchanged)
			{
				return;
			}
		}

		const TWeakObjectPtr<UWorld> Previous = SelectedWorld ? SelectedWorld->World : nullptr;
		const TSharedPtr<FPieInstance>* Matching = Current.FindByPredicate([Previous](const TSharedPtr<FPieInstance>& Item) {
			return Item->World == Previous;
		});
		const TSharedPtr<FPieInstance> Next = Matching ? *Matching : nullptr;
		Worlds = MoveTemp(Current);
		WorldPicker->RefreshOptions();
		if (Next)
		{
			WorldPicker->SetSelectedItem(Next);
		}
		else
		{
			WorldPicker->ClearSelection();
			if (SelectedWorld)
			{
				SelectWorld(nullptr, ESelectInfo::Direct);
				Status = LOCTEXT("WorldEnded", "The selected PIE world ended. Select a current world.");
			}
		}
	}

	void SActorPoolInspector::RefreshRows()
	{
		const FActorPoolId Previous = SelectedPool;
		Rows.Reset();
		SelectedPool = {};
		if (const UActorPoolSubsystem* Service = ResolveService(SelectedWorld))
		{
			for (const FActorPoolId Id : Service->EnumeratePools())
			{
				FActorPoolStats Stats = Service->GetStats(Id);
				FString Identity = FString::Printf(TEXT("#%u  %s | %s | %s | %s"), Id.Value, *Stats.ActorClassName.ToString(),
					*Stats.ProfileName.ToString(), *Stats.Scope.ToString(), *PoolNetworkMode(Stats.NetworkMode));
				if (Filter.IsEmpty() || Identity.Contains(Filter))
				{
					Rows.Add(MakeShared<FPoolRow>(FPoolRow{ Id, MoveTemp(Stats), MoveTemp(Identity) }));
				}
			}

			Rows.Sort([this](const TSharedPtr<FPoolRow>& Left, const TSharedPtr<FPoolRow>& Right) {
				const FActorPoolStats& A = Left->Snapshot;
				const FActorPoolStats& B = Right->Snapshot;
				if (Sort == ESort::Misses && A.Misses != B.Misses)
				{
					return A.Misses > B.Misses;
				}
				if (Sort == ESort::Utilization && Utilization(A) != Utilization(B))
				{
					return Utilization(A) > Utilization(B);
				}
				if (Sort == ESort::Metadata && A.EstimatedMetadataBytes != B.EstimatedMetadataBytes)
				{
					return A.EstimatedMetadataBytes > B.EstimatedMetadataBytes;
				}
				return Left->Id.Value < Right->Id.Value;
			});
		}

		PoolList->RequestListRefresh();
		const TSharedPtr<FPoolRow>* Matching = Rows.FindByPredicate([Previous](const TSharedPtr<FPoolRow>& Item) {
			return Item->Id == Previous;
		});
		if (Matching)
		{
			PoolList->SetSelection(*Matching, ESelectInfo::Direct);
			SelectedPool = Previous;
		}
		else
		{
			PoolList->ClearSelection();
		}
	}

	void SActorPoolInspector::SelectWorld(TSharedPtr<FPieInstance> World, ESelectInfo::Type)
	{
		const bool bChanged = !SelectedWorld || !World || SelectedWorld->World != World->World;
		SelectedWorld = MoveTemp(World);
		if (bChanged)
		{
			SelectedPool = {};
			Status = FText::GetEmpty();
		}
		RefreshRows();
	}

	void SActorPoolInspector::SelectPool(TSharedPtr<FPoolRow> Row, ESelectInfo::Type)
	{
		SelectedPool = Row ? Row->Id : FActorPoolId{};
	}

	void SActorPoolInspector::FilterChanged(const FText& Search)
	{
		Filter = Search.ToString().TrimStartAndEnd();
		RefreshRows();
	}

	FReply SActorPoolInspector::Apply(EAction Action)
	{
		UActorPoolSubsystem* Service = ResolveService(SelectedWorld);
		if (!Service || !SelectedPool.IsSet())
		{
			Status = LOCTEXT("NoSelectedPool", "Select a pool in a live PIE world.");
			return FReply::Handled();
		}

		switch (Action)
		{
			case EAction::Validate:
				Status = Service->ValidatePool(SelectedPool) ? LOCTEXT("Valid", "Pool invariants passed.")
															 : LOCTEXT("Invalid", "Pool validation failed or the pool has closed.");
				break;
			case EAction::Prewarm:
				Status = Service->SchedulePrewarm(SelectedPool, RequestedCount) ? LOCTEXT("PrewarmQueued", "Prewarm scheduled.")
																				: LOCTEXT("PrewarmRejected", "Prewarm request rejected.");
				break;
			case EAction::Trim:
				Status = Service->TrimIdle(SelectedPool, RequestedCount) ? LOCTEXT("TrimQueued", "Idle trim scheduled.")
																		 : LOCTEXT("TrimRejected", "Idle trim request rejected.");
				break;
			case EAction::Drain:
				Status = Service->UnregisterPool(SelectedPool, EActorPoolRemovalPolicy::Drain) ? LOCTEXT("DrainQueued", "Pool is draining.")
																							   : LOCTEXT("DrainRejected", "Drain request rejected.");
				break;
		}
		RefreshRows();
		return FReply::Handled();
	}

	FReply SActorPoolInspector::CycleSort()
	{
		switch (Sort)
		{
			case ESort::PoolId:
				Sort = ESort::Misses;
				break;
			case ESort::Misses:
				Sort = ESort::Utilization;
				break;
			case ESort::Utilization:
				Sort = ESort::Metadata;
				break;
			case ESort::Metadata:
				Sort = ESort::PoolId;
				break;
		}
		RefreshRows();
		return FReply::Handled();
	}

	FReply SActorPoolInspector::ExportCsv()
	{
		RefreshRows();
		if (!Rows.IsEmpty())
		{
			const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("ActorPool"));
			const FString Name = FString::Printf(TEXT("Inspector-%s.csv"), *FGuid::NewGuid().ToString(EGuidFormats::Digits));
			const FString Path = FPaths::ConvertRelativePathToFull(FPaths::Combine(Directory, Name));
			if (IFileManager::Get().MakeDirectory(*Directory, true)
				&& FFileHelper::SaveStringToFile(BuildSnapshotCsv(Rows), *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				Status = FText::Format(LOCTEXT("Exported", "Exported {0}"), FText::FromString(Path));
			}
			else
			{
				Status = LOCTEXT("ExportFailed", "CSV export failed.");
			}
		}
		return FReply::Handled();
	}

	bool SActorPoolInspector::CanAct() const
	{
		return SelectedPool.IsSet() && ResolveService(SelectedWorld);
	}

	FText SActorPoolInspector::WorldLabel() const
	{
		if (SelectedWorld)
		{
			return FText::FromString(SelectedWorld->Label);
		}
		return Worlds.IsEmpty() ? LOCTEXT("NoWorlds", "Start Play In Editor") : LOCTEXT("SelectWorld", "Select PIE world");
	}

	FText SActorPoolInspector::SortLabel() const
	{
		switch (Sort)
		{
			case ESort::Misses:
				return LOCTEXT("SortMisses", "Sort by Misses");
			case ESort::Utilization:
				return LOCTEXT("SortUtilization", "Sort by Utilization");
			case ESort::Metadata:
				return LOCTEXT("SortMetadata", "Sort by Metadata");
			default:
				return LOCTEXT("SortPoolId", "Sort by Pool ID");
		}
	}
} // namespace ActorPool::Editor

#undef LOCTEXT_NAMESPACE
