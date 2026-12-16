#pragma once

#include "ActorPoolStats.h"
#include "Layout/Visibility.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

class UActorPoolSubsystem;
class UWorld;
template <typename OptionType> class SComboBox;

namespace ActorPool::Editor
{
	struct FPieInstance
	{
		TWeakObjectPtr<UWorld> World;
		FString Label;
	};

	struct FPoolRow
	{
		FActorPoolId Id;
		FActorPoolStats Snapshot;
		FString Identity;
	};

	// Only live, separately identified PIE worlds are eligible for maintenance commands.
	TArray<TSharedPtr<FPieInstance>> GetPieInstances();
	UActorPoolSubsystem* ResolveService(const TSharedPtr<FPieInstance>& Instance);
	FString BuildSnapshotCsv(TConstArrayView<TSharedPtr<FPoolRow>> Rows);

	class SActorPoolInspector final : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SActorPoolInspector) {}
		SLATE_END_ARGS()

		void Construct(const FArguments& Arguments);
		void Tick(const FGeometry& AllottedGeometry, double CurrentTime, float DeltaTime) override;

	private:
		enum class EAction : uint8 { Validate, Prewarm, Trim, Drain };
		enum class ESort : uint8 { PoolId, Misses, Utilization, Metadata };

		void RefreshWorlds();
		void RefreshRows();
		void SelectWorld(TSharedPtr<FPieInstance> World, ESelectInfo::Type SelectInfo);
		void SelectPool(TSharedPtr<FPoolRow> Row, ESelectInfo::Type SelectInfo);
		void FilterChanged(const FText& Search);
		FReply Apply(EAction Action);
		FReply CycleSort();
		FReply ExportCsv();
		bool CanAct() const;
		FText WorldLabel() const;
		FText SortLabel() const;
		FText GetStatus() const { return Status; }

		TArray<TSharedPtr<FPieInstance>> Worlds;
		TSharedPtr<FPieInstance> SelectedWorld;
		TSharedPtr<SComboBox<TSharedPtr<FPieInstance>>> WorldPicker;
		TArray<TSharedPtr<FPoolRow>> Rows;
		TSharedPtr<SListView<TSharedPtr<FPoolRow>>> PoolList;
		FActorPoolId SelectedPool;
		FString Filter;
		FText Status;
		ESort Sort = ESort::PoolId;
		int32 RequestedCount = 1;
		double NextRefresh = 0.0;
	};
}
