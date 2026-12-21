#pragma once

#include "Widgets/SCompoundWidget.h"

class FSpawnTabArgs;
class FTabManager;
class FToolBarBuilder;
class SDockTab;
class SWindow;

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	class FInsightsViewModel;
	class SSampleTimeline;

	class SMallocBinnedInsights : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SMallocBinnedInsights) {}
			SLATE_ARGUMENT(TSharedPtr<SDockTab>, MajorTab)
			SLATE_ARGUMENT(TSharedPtr<SWindow>, OwnerWindow)
		SLATE_END_ARGS()

		void Construct(const FArguments& Arguments);
		void CloseDockTabs();

	private:
		void AddNavigationButton(FToolBarBuilder& Toolbar, FName TabId, const FText& Label, FName Icon);
		void TogglePanel(FName TabId);
		bool IsPanelOpen(FName TabId) const;
		void OnOverviewRelocated();
		TSharedRef<SDockTab> SpawnPanel(const FSpawnTabArgs& Args, FName TabId);
		TSharedRef<SWidget> MakeOverview();
		TSharedRef<SWidget> MakeBinInspector();
		TSharedRef<SWidget> MakeCaches();
		TSharedRef<SWidget> MakeOptimizer();
		TSharedRef<SWidget> MakePlaceholder(const FText& Title, const FText& Description);
		TSharedRef<SWidget> MakeBinCard(int32 Index);

		TSharedPtr<FInsightsViewModel> ViewModel;
		TSharedPtr<FTabManager> TabManager;
		TSharedPtr<SSampleTimeline> SelectedTimeline;
		TWeakPtr<SDockTab> MajorTab;
		TWeakPtr<SDockTab> OverviewTab;
		TWeakPtr<SWindow> OverviewWindow;
	};
}
