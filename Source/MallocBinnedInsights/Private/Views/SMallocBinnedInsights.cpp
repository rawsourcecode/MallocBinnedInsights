#include "SMallocBinnedInsights.h"

#include "Algo/MaxElement.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Commands/UIAction.h"
#include "Framework/Docking/TabManager.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "MallocBinnedInsightsStyle.h"
#include "ViewModels/MallocBinnedInsightsViewModel.h"
#include "Rendering/DrawElements.h"
#include "Styling/AppStyle.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "SMallocBinnedInsights"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	namespace
	{
		const FName OverviewTabId(TEXT("MallocBinnedInsights.Overview"));
		const FName InspectorTabId(TEXT("MallocBinnedInsights.BinInspector"));
		const FName CachesTabId(TEXT("MallocBinnedInsights.Caches"));
		const FName OptimizerTabId(TEXT("MallocBinnedInsights.Optimizer"));
		const FName OverviewIcon(TEXT("Icons.Layout"));
		const FName InspectorIcon(TEXT("Icons.Search"));
		const FName CachesIcon(TEXT("Icons.Server"));
		const FName OptimizerIcon(TEXT("Icons.Settings"));
		constexpr float BinCardWidth = 250.0f;
		constexpr float OverviewWindowExtraWidth = 50.0f;
	}

	class SBinMetric : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SBinMetric) {}
			SLATE_ARGUMENT(FText, Text)
			SLATE_ARGUMENT(FSlateFontInfo, Font)
		SLATE_END_ARGS()

		void Construct(const FArguments& Arguments)
		{
			ChildSlot
			[
				SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
				.BorderBackgroundColor_Lambda([this]()
				{
					return IsHovered() ? FLinearColor(1.0f, 1.0f, 1.0f, 0.12f) : FLinearColor::Transparent;
				})
				.Padding(FMargin(3.0f, 4.0f))
				[
					SNew(STextBlock).Text(Arguments._Text).Font(Arguments._Font).AutoWrapText(true)
				]
			];
		}

		virtual void OnMouseEnter(const FGeometry& Geometry, const FPointerEvent& MouseEvent) override
		{
			SCompoundWidget::OnMouseEnter(Geometry, MouseEvent);
			Invalidate(EInvalidateWidgetReason::Paint);
		}

		virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override
		{
			SCompoundWidget::OnMouseLeave(MouseEvent);
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	};

	class SSampleTimeline : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SSampleTimeline) {}
			SLATE_ARGUMENT(TSharedPtr<FInsightsViewModel>, ViewModel)
			SLATE_ARGUMENT(bool, bSelectedBin)
		SLATE_END_ARGS()

		void Construct(const FArguments& Arguments)
		{
			ViewModel = Arguments._ViewModel;
			bSelectedBin = Arguments._bSelectedBin;
		}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(240.0, 130.0);
		}

		virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& Geometry, const FSlateRect& CullingRect,
			FSlateWindowElementList& Elements, int32 LayerId, const FWidgetStyle& WidgetStyle, bool bParentEnabled) const override
		{
			const TArray<double>& Values = bSelectedBin
				? ViewModel->GetSelectedBin().FootprintMiB
				: ViewModel->GetModel().GlobalFootprintMiB;
			if (Values.Num() < 2)
			{
				return LayerId;
			}

			const FVector2D Size = Geometry.GetLocalSize();
			const double Maximum = FMath::Max(1.0, *Algo::MaxElement(Values));
			TArray<FVector2D> Points;
			Points.Reserve(Values.Num());
			for (int32 Index = 0; Index < Values.Num(); ++Index)
			{
				const double X = Size.X * Index / (Values.Num() - 1);
				const double Y = Size.Y - (Size.Y - 8.0) * Values[Index] / Maximum;
				Points.Emplace(X, Y);
			}
			FSlateDrawElement::MakeLines(Elements, LayerId, Geometry.ToPaintGeometry(), Points,
				ESlateDrawEffect::None, FLinearColor(0.12f, 0.62f, 1.0f), true, 2.0f);
			return LayerId;
		}

	private:
		TSharedPtr<FInsightsViewModel> ViewModel;
		bool bSelectedBin = false;
	};

	void SMallocBinnedInsights::Construct(const FArguments& Arguments)
	{
		ViewModel = MakeShared<FInsightsViewModel>();
		check(Arguments._MajorTab.IsValid());
		MajorTab = Arguments._MajorTab;
		TabManager = FGlobalTabmanager::Get()->NewTabManager(Arguments._MajorTab.ToSharedRef());

		TabManager->RegisterTabSpawner(OverviewTabId, FOnSpawnTab::CreateSP(this, &SMallocBinnedInsights::SpawnPanel, OverviewTabId))
			.SetDisplayName(LOCTEXT("OverviewTab", "Overview"))
			.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), OverviewIcon));
		TabManager->RegisterTabSpawner(InspectorTabId, FOnSpawnTab::CreateSP(this, &SMallocBinnedInsights::SpawnPanel, InspectorTabId))
			.SetDisplayName(LOCTEXT("InspectorTab", "Bin Inspector"))
			.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), InspectorIcon));
		TabManager->RegisterTabSpawner(CachesTabId, FOnSpawnTab::CreateSP(this, &SMallocBinnedInsights::SpawnPanel, CachesTabId))
			.SetDisplayName(LOCTEXT("CachesTab", "Caches"))
			.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), CachesIcon));
		TabManager->RegisterTabSpawner(OptimizerTabId, FOnSpawnTab::CreateSP(this, &SMallocBinnedInsights::SpawnPanel, OptimizerTabId))
			.SetDisplayName(LOCTEXT("OptimizerTab", "Optimizer"))
			.SetIcon(FSlateIcon(FAppStyle::GetAppStyleSetName(), OptimizerIcon));

		const TSharedRef<FTabManager::FLayout> Layout = FTabManager::NewLayout("MallocBinnedInsightsLayout_v1")
			->AddArea
			(
				FTabManager::NewPrimaryArea()->SetOrientation(Orient_Horizontal)
				->Split(FTabManager::NewStack()->SetSizeCoefficient(0.65f)->AddTab(OverviewTabId, ETabState::OpenedTab))
				->Split(FTabManager::NewStack()->SetSizeCoefficient(0.35f)
					->AddTab(InspectorTabId, ETabState::OpenedTab)
					->AddTab(CachesTabId, ETabState::OpenedTab)
					->AddTab(OptimizerTabId, ETabState::OpenedTab)
					->SetForegroundTab(InspectorTabId))
			);
		const TSharedPtr<SWidget> DockLayout = TabManager->RestoreFrom(Layout, Arguments._OwnerWindow);
		check(DockLayout.IsValid());

		FSlimHorizontalToolBarBuilder Toolbar(nullptr, FMultiBoxCustomization::None);
		Toolbar.SetStyle(&FAppStyle::Get(), "SlimToolBar");
		Toolbar.BeginSection("View");
		AddNavigationButton(Toolbar, OverviewTabId, LOCTEXT("Overview", "Overview"), OverviewIcon);
		AddNavigationButton(Toolbar, InspectorTabId, LOCTEXT("BinInspector", "Bin Inspector"), InspectorIcon);
		AddNavigationButton(Toolbar, CachesTabId, LOCTEXT("Caches", "Caches"), CachesIcon);
		AddNavigationButton(Toolbar, OptimizerTabId, LOCTEXT("Optimizer", "Optimizer"), OptimizerIcon);
		Toolbar.EndSection();

		ChildSlot
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				Toolbar.MakeWidget()
			]
			+ SVerticalBox::Slot().FillHeight(1.0f).Padding(8.0f)
			[
				DockLayout.ToSharedRef()
			]
		];
	}

	void SMallocBinnedInsights::CloseDockTabs()
	{
		for (const FName TabId : { OverviewTabId, InspectorTabId, CachesTabId, OptimizerTabId })
		{
			if (TSharedPtr<SDockTab> Tab = TabManager->FindExistingLiveTab(TabId))
			{
				Tab->RequestCloseTab();
			}
		}
		SelectedTimeline.Reset();
		TabManager->UnregisterAllTabSpawners();
	}

	TSharedRef<SDockTab> SMallocBinnedInsights::SpawnPanel(const FSpawnTabArgs& Args, FName TabId)
	{
		TSharedRef<SWidget> Content = SNullWidget::NullWidget;
		FText Title;
		if (TabId == OverviewTabId)
		{
			Title = LOCTEXT("OverviewTab", "Overview");
			Content = MakeOverview();
		}
		else if (TabId == InspectorTabId)
		{
			Title = LOCTEXT("InspectorTab", "Bin Inspector");
			Content = MakeBinInspector();
		}
		else if (TabId == CachesTabId)
		{
			Title = LOCTEXT("CachesTab", "Caches");
			Content = MakeCaches();
		}
		else
		{
			check(TabId == OptimizerTabId);
			Title = LOCTEXT("OptimizerTab", "Optimizer");
			Content = MakeOptimizer();
		}
		TSharedRef<SDockTab> DockTab = SNew(SDockTab).TabRole(ETabRole::PanelTab).Label(Title)[Content];
		if (TabId == OverviewTabId)
		{
			OverviewTab = DockTab;
			OverviewWindow.Reset();
			DockTab->SetOnTabRelocated(FSimpleDelegate::CreateSP(this, &SMallocBinnedInsights::OnOverviewRelocated));
		}
		return DockTab;
	}

	void SMallocBinnedInsights::AddNavigationButton(FToolBarBuilder& Toolbar, FName TabId, const FText& Label, FName Icon)
	{
		Toolbar.AddToolBarButton(
			FUIAction(
				FExecuteAction::CreateSP(this, &SMallocBinnedInsights::TogglePanel, TabId),
				FCanExecuteAction(),
				FIsActionChecked::CreateSP(this, &SMallocBinnedInsights::IsPanelOpen, TabId)),
			NAME_None, Label, FText::GetEmpty(), FSlateIcon(FAppStyle::GetAppStyleSetName(), Icon),
			EUserInterfaceActionType::ToggleButton);
	}

	void SMallocBinnedInsights::TogglePanel(FName TabId)
	{
		if (TSharedPtr<SDockTab> Tab = TabManager->FindExistingLiveTab(TabId))
		{
			Tab->RequestCloseTab();
		}
		else
		{
			TabManager->TryInvokeTab(TabId);
		}
	}

	bool SMallocBinnedInsights::IsPanelOpen(FName TabId) const
	{
		return TabManager->FindExistingLiveTab(TabId).IsValid();
	}

	void SMallocBinnedInsights::OnOverviewRelocated()
	{
		const TSharedPtr<SDockTab> Tab = OverviewTab.Pin();
		const TSharedPtr<SDockTab> ParentTab = MajorTab.Pin();
		if (!Tab.IsValid() || !ParentTab.IsValid())
		{
			return;
		}

		const TSharedPtr<SWindow> Window = Tab->GetParentWindow();
		const bool bNewWindow = Window.IsValid() && Window != OverviewWindow.Pin() && Window != ParentTab->GetParentWindow();
		OverviewWindow = Window;
		if (!bNewWindow)
		{
			return;
		}

		for (const FName TabId : { InspectorTabId, CachesTabId, OptimizerTabId })
		{
			const TSharedPtr<SDockTab> OtherTab = TabManager->FindExistingLiveTab(TabId);
			if (OtherTab.IsValid() && OtherTab->GetParentWindow() == Window)
			{
				return;
			}
		}

		FVector2D ClientSize = Window->GetClientSizeInScreen();
		const float Scale = FSlateApplication::Get().GetApplicationScale() * Window->GetDPIScaleFactor();
		const float DefaultWidth = (3.0f * BinCardWidth + OverviewWindowExtraWidth) * Scale;
		if (ClientSize.X < DefaultWidth)
		{
			ClientSize.X = DefaultWidth;
			Window->Resize(ClientSize);
		}
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakeBinCard(int32 Index)
	{
		const FBinSample& Bin = ViewModel->GetModel().Bins[Index];
		FSlateFontInfo ValueFont = FAppStyle::GetFontStyle("BoldFont");
		ValueFont.Size = 16;
		const uint64 UnusedBins = Bin.UnusedPoolBins + Bin.UnusedThreadCacheBins + Bin.UnusedRecyclerBins;
		const double UnusedMiB = static_cast<double>(UnusedBins * Bin.BinSize) / (1024.0 * 1024.0);

		return SNew(SBox)
			.WidthOverride(BinCardWidth)
			.Padding(4.0f)
			[
				SNew(SButton)
				.ContentPadding(FMargin(2.0f, 5.0f))
				.ButtonColorAndOpacity_Lambda([Model = ViewModel, Index]()
				{
					return Model->GetSelectedBinIndex() == Index ? FLinearColor(0.20f, 0.50f, 0.78f) : FLinearColor::White;
				})
				.OnClicked_Lambda([this, Index]()
				{
					ViewModel->SelectBin(Index);
					if (SelectedTimeline.IsValid())
					{
						SelectedTimeline->Invalidate(EInvalidateWidgetReason::Paint);
					}
					return FReply::Handled();
				})
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(2.0f, 4.0f, 2.0f, 8.0f)
					[
						SNew(SBorder)
						.BorderImage(FSlateStyle::Get().GetBrush("MallocBinnedInsights.BinBadge"))
						.Padding(FMargin(10.0f, 4.0f))
						[
							SNew(STextBlock)
							.Text(FInsightsViewModel::BinName(Bin))
							.Font(FAppStyle::GetFontStyle("BoldFont"))
						]
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBinMetric)
						.Font(ValueFont)
						.Text(FText::Format(LOCTEXT("BinCardCapacity", "{0} / {1}"),
							FInsightsViewModel::FormatMiB(Bin.LiveRequestedMiB), FInsightsViewModel::FormatMiB(Bin.LiveCapacityMiB + UnusedMiB)))
						.ToolTipText(Bin.bLargeAllocations
							? LOCTEXT("LargeCardCapacityTooltip", "Left: bytes requested by live large allocations.\nRight: total capacity of those allocations.")
							: LOCTEXT("BinCardTotalCapacityTooltip", "Left: bytes requested by live allocations.\nRight: capacity of live and unused bins.\nPage headers and leftover space are excluded."))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBinMetric)
						.Font(FAppStyle::GetFontStyle("NormalFont"))
						.Text(FText::Format(Bin.bLargeAllocations
							? LOCTEXT("LargeCardOverhead", "Capacity overhead: {0}")
							: LOCTEXT("BinCardFragmentation", "Internal fragmentation: {0}"),
							FInsightsViewModel::FormatMiB(Bin.LiveCapacityMiB - Bin.LiveRequestedMiB)))
						.ToolTipText(Bin.bLargeAllocations
							? LOCTEXT("LargeCardOverheadTooltip", "Capacity of live large allocations\nminus their requested bytes.\nThis is not small-bin fragmentation.")
							: LOCTEXT("BinCardFragmentationTooltip", "Bytes unused inside live allocations\nwhen requests are smaller than their bins.\nCompletely unused bins are excluded."))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBinMetric)
						.Font(FAppStyle::GetFontStyle("NormalFont"))
						.Text(Bin.bLargeAllocations
							? LOCTEXT("LargeCardUnused", "Total unused: Not applicable")
							: FText::Format(LOCTEXT("BinCardUnusedBytes", "Total unused: {0}"), FText::AsMemory(UnusedBins * Bin.BinSize)))
						.ToolTipText(Bin.bLargeAllocations
							? LOCTEXT("LargeCardUnusedTooltip", "Large allocations are not served\nfrom small-bin pools or caches.")
							: LOCTEXT("BinCardUnusedTooltip", "Bytes in unused bins across the pool,\nthread-local caches, and shared recycler.\nEach bin is counted once.\nExcludes page slack and live allocation waste."))
					]
				]
			];
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakeOverview()
	{
		TSharedRef<SWrapBox> Cards = SNew(SWrapBox).UseAllottedSize(true);
		for (int32 Index = 0; Index < ViewModel->GetModel().Bins.Num(); ++Index)
		{
			Cards->AddSlot()[MakeBinCard(Index)];
		}

		return SNew(SScrollBox)
			+ SScrollBox::Slot()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(4.0f)
				[
					SNew(STextBlock).Text(LOCTEXT("GlobalTimeline", "Sample allocator footprint over time (MiB)"))
						.Font(FAppStyle::GetFontStyle("BoldFont"))
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBorder).BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder")).Padding(10.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SSampleTimeline).ViewModel(ViewModel).bSelectedBin(false)
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(STextBlock)
							.Text(FText::Format(LOCTEXT("GlobalScale", "0-60 s | Vertical scale: 0-{0}"),
								ViewModel->GlobalPeak()))
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.0f, 12.0f, 4.0f, 4.0f)
				[
					SNew(STextBlock).Text(LOCTEXT("BinsHeading", "Bins at end of sample")).Font(FAppStyle::GetFontStyle("BoldFont"))
				]
				+ SVerticalBox::Slot().AutoHeight()[Cards]
			];
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakeBinInspector()
	{
		return SNew(SScrollBox)
			+ SScrollBox::Slot().Padding(12.0f)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text_Lambda([Model = ViewModel]() { return Model->SelectedBinName(); })
						.Font(FAppStyle::GetFontStyle("BoldFont"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f)
				[
					SNew(STextBlock).Text(LOCTEXT("InspectorNotice", "Sample selection from Overview. Detailed allocator analysis is not available yet."))
						.AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(STextBlock)
					.Text_Lambda([Model = ViewModel]()
					{
						return FText::Format(LOCTEXT("BinTimeline", "Sample footprint | Vertical scale: 0-{0}"),
							FInsightsViewModel::FormatMiB(*Algo::MaxElement(Model->GetSelectedBin().FootprintMiB)));
					})
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 12.0f)
				[
					SAssignNew(SelectedTimeline, SSampleTimeline).ViewModel(ViewModel).bSelectedBin(true)
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(STextBlock).Text_Lambda([Model = ViewModel]() { return Model->SelectedBinSummary(); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f)
				[
					SNew(STextBlock).Text_Lambda([Model = ViewModel]() { return Model->SelectedBinDetails(); })
				]
			];
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakeCaches()
	{
		return SNew(SScrollBox)
			+ SScrollBox::Slot()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()
				[
					MakePlaceholder(LOCTEXT("CachesTitle", "Caches"),
						LOCTEXT("CachesDescription", "Thread caches, the global recycler and backend cache will be explored here. Cache behavior is not simulated in this prototype."))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(12.0f, 16.0f, 12.0f, 4.0f)
				[
					SNew(STextBlock).Text(LOCTEXT("CachesTimeline", "Sample global allocator footprint (0-60 s)"))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(12.0f, 0.0f)
				[
					SNew(SSampleTimeline).ViewModel(ViewModel).bSelectedBin(false)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(12.0f, 4.0f)
				[
					SNew(STextBlock).Text(FText::Format(LOCTEXT("CachesScale", "Vertical scale: 0-{0}"), ViewModel->GlobalPeak()))
				]
			];
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakeOptimizer()
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				MakePlaceholder(LOCTEXT("OptimizerTitle", "Optimizer"),
					LOCTEXT("OptimizerDescription", "Compare peak allocator footprint, average memory and backend calls across hypothetical configurations. Scenario simulation is not available yet."))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(12.0f)
			[
				SNew(STextBlock).Text(FText::Format(LOCTEXT("SampleBaseline", "Sample baseline peak: {0}"), ViewModel->GlobalPeak()))
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(12.0f)
			[
				SNew(SButton).Text(LOCTEXT("RunOptimization", "Run optimization")).IsEnabled(false)
			];
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakePlaceholder(const FText& Title, const FText& Description)
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(12.0f)
			[
				SNew(STextBlock).Text(Title).Font(FAppStyle::GetFontStyle("BoldFont"))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(12.0f, 0.0f)
			[
				SNew(STextBlock).Text(Description).AutoWrapText(true)
			];
	}
}

#undef LOCTEXT_NAMESPACE
