#include "SMallocBinnedInsights.h"

#include "Algo/MaxElement.h"
#include "Async/Async.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Commands/UIAction.h"
#include "Framework/Docking/TabManager.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "MallocBinnedInsightsStyle.h"
#include "Insights/IUnrealInsightsModule.h"
#include "Modules/ModuleManager.h"
#include "ViewModels/MallocBinnedInsightsViewModel.h"
#include "Rendering/DrawElements.h"
#include "Styling/AppStyle.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SExpandableArea.h"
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

		TSharedRef<SWidget> MakeBinBadge(TAttribute<FText> Text)
		{
			return SNew(SBorder)
				.BorderImage(FSlateStyle::Get().GetBrush("MallocBinnedInsights.BinBadge"))
				.Padding(FMargin(10.0f, 4.0f))
				[
					SNew(STextBlock).Text(MoveTemp(Text))
					.Font(FAppStyle::GetFontStyle("BoldFont"))
				];
		}

		bool ParseUnsignedSetting(const FText& Text, uint32& Value)
		{
			const FString Input = Text.ToString().TrimStartAndEnd();
			if (Input.IsEmpty())
			{
				return false;
			}
			uint32 Result = 0;
			for (TCHAR Character : Input)
			{
				if (Character < TEXT('0') || Character > TEXT('9'))
				{
					return false;
				}
				const uint32 Digit = Character - TEXT('0');
				if (Result > (MAX_uint32 - Digit) / 10)
				{
					return false;
				}
				Result = Result * 10 + Digit;
			}
			Value = Result;
			return true;
		}

		TSharedPtr<const TraceServices::IAnalysisSession> GetCurrentSession()
		{
			const IUnrealInsightsModule* Insights = FModuleManager::GetModulePtr<IUnrealInsightsModule>(TEXT("TraceInsights"));
			return Insights ? Insights->GetAnalysisSession() : nullptr;
		}

		bool HasSameProfileSettings(const FAllocatorProfile& Left, const FAllocatorProfile& Right)
		{
			if (Left.Name != Right.Name || Left.MaxSmallPoolAlignment != Right.MaxSmallPoolAlignment ||
				Left.ThreadCachePrefillLimit != Right.ThreadCachePrefillLimit ||
				Left.bAggressive != Right.bAggressive || Left.Bins.Num() != Right.Bins.Num())
			{
				return false;
			}
			for (int32 Index = 0; Index < Left.Bins.Num(); ++Index)
			{
				if (Left.Bins[Index].Size != Right.Bins[Index].Size ||
					Left.Bins[Index].bDisableWhenAggressive != Right.Bins[Index].bDisableWhenAggressive)
				{
					return false;
				}
			}
			return true;
		}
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
			ViewEnd = ViewModel->GetModel().DurationSeconds;
		}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(240.0, bSelectedBin ? 130.0 : 210.0);
		}

		virtual FReply OnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (!bSelectedBin && Event.GetEffectingButton() == EKeys::LeftMouseButton)
			{
				SetMarker(Geometry, Event);
				return FReply::Handled().CaptureMouse(AsShared());
			}
			return FReply::Unhandled();
		}

		virtual FReply OnMouseMove(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (HasMouseCapture())
			{
				SetMarker(Geometry, Event);
				return FReply::Handled();
			}
			return FReply::Unhandled();
		}

		virtual FReply OnMouseButtonUp(const FGeometry&, const FPointerEvent& Event) override
		{
			return HasMouseCapture() && Event.GetEffectingButton() == EKeys::LeftMouseButton
				? FReply::Handled().ReleaseMouseCapture() : FReply::Unhandled();
		}

		virtual FReply OnMouseWheel(const FGeometry& Geometry, const FPointerEvent& Event) override
		{
			if (bSelectedBin)
			{
				return FReply::Unhandled();
			}
			const double Duration = ViewModel->GetModel().DurationSeconds;
			const double Ratio = MouseRatio(Geometry, Event);
			const double Anchor = ViewStart + Ratio * (ViewEnd - ViewStart);
			const double NewSpan = FMath::Clamp((ViewEnd - ViewStart) * FMath::Pow(0.8, Event.GetWheelDelta()), 1.0, Duration);
			ViewStart = FMath::Clamp(Anchor - Ratio * NewSpan, 0.0, Duration - NewSpan);
			ViewEnd = ViewStart + NewSpan;
			Invalidate(EInvalidateWidgetReason::Paint);
			return FReply::Handled();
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
			const double PlotLeft = 4.0;
			const double PlotRight = FMath::Max(PlotLeft + 1.0, Size.X - 70.0);
			const double PlotTop = 28.0;
			const double PlotBottom = FMath::Max(PlotTop + 1.0, Size.Y - 4.0);
			const FSlateFontInfo Font = FAppStyle::GetFontStyle("SmallFont");
			const FSlateBrush* WhiteBrush = FAppStyle::GetBrush("WhiteBrush");
			FSlateDrawElement::MakeBox(Elements, LayerId, Geometry.ToPaintGeometry(), WhiteBrush,
				ESlateDrawEffect::None, FLinearColor::FromSRGBColor(FColor(70, 70, 70)));
			FSlateDrawElement::MakeBox(Elements, LayerId + 1,
				Geometry.ToPaintGeometry(FVector2D(Size.X, PlotTop), FSlateLayoutTransform(FVector2D::ZeroVector)),
				WhiteBrush, ESlateDrawEffect::None, FLinearColor::FromSRGBColor(FColor(50, 50, 50)));
			for (int32 Index = 0; Index <= 20; ++Index)
			{
				const double X = FMath::Lerp(PlotLeft, PlotRight, Index / 20.0);
				const double TickHeight = Index % 5 == 0 ? 7.0 : 4.0;
				const TArray<FVector2D> Tick = { FVector2D(X, 0.0), FVector2D(X, TickHeight) };
				FSlateDrawElement::MakeLines(Elements, LayerId + 2, Geometry.ToPaintGeometry(), Tick,
					ESlateDrawEffect::None, FLinearColor(0.45f, 0.45f, 0.45f), false);
			}
			for (int32 Index = 0; Index <= 4; ++Index)
			{
				const double Ratio = Index / 4.0;
				const double X = FMath::Lerp(PlotLeft, PlotRight, Ratio);
				const double Y = FMath::Lerp(PlotBottom, PlotTop, Ratio);
				const TArray<FVector2D> Horizontal = { FVector2D(PlotLeft, Y), FVector2D(PlotRight, Y) };
				FSlateDrawElement::MakeLines(Elements, LayerId + 2, Geometry.ToPaintGeometry(), Horizontal, ESlateDrawEffect::None, FLinearColor(0.035f, 0.035f, 0.035f), false);
				FSlateDrawElement::MakeText(Elements, LayerId + 2, Geometry.ToPaintGeometry(FSlateLayoutTransform(FVector2D(PlotRight + 4.0, FMath::Clamp(Y - 7.0, PlotTop, FMath::Max(PlotTop, PlotBottom - 14.0))))),
					FString::Printf(TEXT("%.1f MiB"), Ratio * Maximum), Font, ESlateDrawEffect::None, FLinearColor::White);
				const int32 LabelStep = FMath::Max(1, FMath::CeilToInt(200.0 / (PlotRight - PlotLeft)));
				if (Index % LabelStep == 0)
				{
					FSlateDrawElement::MakeText(Elements, LayerId + 2, Geometry.ToPaintGeometry(FSlateLayoutTransform(FVector2D(FMath::Min(X, FMath::Max(PlotLeft, Size.X - 50.0)), 9.0))),
						FString::Printf(TEXT("%.1fs"), FMath::Lerp(ViewStart, ViewEnd, Ratio)), Font, ESlateDrawEffect::None, FLinearColor::White);
				}
			}
			const double Duration = ViewModel->GetModel().DurationSeconds;
			auto ValueAt = [&Values, Duration](double Time)
			{
				const double Position = FMath::Clamp(Time / Duration, 0.0, 1.0) * (Values.Num() - 1);
				const int32 Left = FMath::FloorToInt(Position);
				return FMath::Lerp(Values[Left], Values[FMath::Min(Left + 1, Values.Num() - 1)], Position - Left);
			};
			auto PointAt = [&](double Time)
			{
				return FVector2D(FMath::Lerp(PlotLeft, PlotRight, (Time - ViewStart) / (ViewEnd - ViewStart)),
					FMath::Lerp(PlotBottom, PlotTop, ValueAt(Time) / Maximum));
			};
			TArray<FVector2D> Points;
			Points.Add(PointAt(ViewStart));
			for (int32 Index = 1; Index < Values.Num() - 1; ++Index)
			{
				const double Time = Duration * Index / (Values.Num() - 1);
				if (Time > ViewStart && Time < ViewEnd) { Points.Add(PointAt(Time)); }
			}
			Points.Add(PointAt(ViewEnd));
			FSlateDrawElement::MakeLines(Elements, LayerId + 3, Geometry.ToPaintGeometry(), Points, ESlateDrawEffect::None, FLinearColor(0.12f, 0.62f, 1.0f), true, 2.0f);
			if (!bSelectedBin && MarkerTime >= ViewStart && MarkerTime <= ViewEnd)
			{
				const double X = FMath::Lerp(PlotLeft, PlotRight, (MarkerTime - ViewStart) / (ViewEnd - ViewStart));
				const TArray<FVector2D> Marker = { FVector2D(X, 0.0), FVector2D(X, PlotBottom) };
				FSlateDrawElement::MakeLines(Elements, LayerId + 4, Geometry.ToPaintGeometry(), Marker, ESlateDrawEffect::None, FLinearColor(1.0f, 0.2f, 0.2f), false, 1.0f);
				FSlateDrawElement::MakeBox(Elements, LayerId + 4,
					Geometry.ToPaintGeometry(FVector2D(12.0, 13.0), FSlateLayoutTransform(FVector2D(FMath::Clamp(X - 6.0, 0.0, FMath::Max(0.0, Size.X - 12.0)), 0.0))),
					WhiteBrush, ESlateDrawEffect::None, FLinearColor(1.0f, 0.3f, 0.3f));
				FSlateDrawElement::MakeText(Elements, LayerId + 5, Geometry.ToPaintGeometry(FSlateLayoutTransform(FVector2D(FMath::Clamp(X - 3.0, 3.0, FMath::Max(3.0, Size.X - 9.0)), 0.0))),
					TEXT("A"), Font, ESlateDrawEffect::None, FLinearColor::Black);
				FSlateDrawElement::MakeText(Elements, LayerId + 5, Geometry.ToPaintGeometry(FSlateLayoutTransform(FVector2D(FMath::Clamp(X + 4.0, PlotLeft, FMath::Max(PlotLeft, PlotRight - 50.0)), PlotTop))),
					FString::Printf(TEXT("%.2fs"), MarkerTime), Font, ESlateDrawEffect::None, FLinearColor(1.0f, 0.3f, 0.3f));
			}
			return LayerId + 5;
		}

	private:
		double MouseRatio(const FGeometry& Geometry, const FPointerEvent& Event) const
		{
			const double Width = FMath::Max(1.0, Geometry.GetLocalSize().X - 74.0);
			return FMath::Clamp((Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition()).X - 4.0) / Width, 0.0, 1.0);
		}
		void SetMarker(const FGeometry& Geometry, const FPointerEvent& Event)
		{
			MarkerTime = FMath::Lerp(ViewStart, ViewEnd, MouseRatio(Geometry, Event));
			Invalidate(EInvalidateWidgetReason::Paint);
		}
		TSharedPtr<FInsightsViewModel> ViewModel;
		bool bSelectedBin = false;
		double ViewStart = 0.0;
		double ViewEnd = 60.0;
		double MarkerTime = 0.0;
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

	void SMallocBinnedInsights::Tick(const FGeometry& AllottedGeometry, double InCurrentTime, float InDeltaTime)
	{
		SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
		bool bRefresh = false;
		if (bHasTraceContext && !bTraceReplayStale && !IsTraceReplayContextCurrent())
		{
			bTraceReplayStale = true;
			TraceReplayResult.Reset();
			TraceReplayMessage = LOCTEXT("ReplayStale", "Trace, profile, or memory setting changed. Run the simulation again.");
			bRefresh = true;
		}
		if (PendingReplay.IsValid() && PendingReplay.IsReady())
		{
			FTraceReplayOutput Output = PendingReplay.Consume();
			if (!bTraceReplayStale)
			{
				if (Output.bSuccess)
				{
					TraceReplayMessage = FText::Format(LOCTEXT("ReplayComplete", "Simulation completed: {0} allocation records, {1} replay events, {2} excluded records, {3} provider placeholders with unknown allocations."),
						FText::AsNumber(Output.AllocationRecords), FText::AsNumber(Output.EventCount),
						FText::AsNumber(Output.ExcludedRecords), FText::AsNumber(Output.MissingAllocationRecords));
					TraceReplayResult.Emplace(MoveTemp(Output));
				}
				else
				{
					TraceReplayMessage = Output.Error;
				}
			}
			bRefresh = true;
		}
		if (bRefresh)
		{
			RefreshTraceSimulation();
		}
	}

	bool SMallocBinnedInsights::IsTraceReplayContextCurrent() const
	{
		uint32 MemoryGiB = 0;
		const TSharedPtr<FAllocatorProfile> Profile = ViewModel->GetProfile();
		return TraceSession.Pin().IsValid() && TraceSession.Pin() == GetCurrentSession() &&
			TraceProfile.Pin() == Profile && Profile.IsValid() &&
			HasSameProfileSettings(*Profile, TraceProfileSnapshot) &&
			ParseUnsignedSetting(TraceMemoryGiB, MemoryGiB) && MemoryGiB == TraceMemoryGiBAtStart;
	}

	FReply SMallocBinnedInsights::StartTraceReplay()
	{
		if (PendingReplay.IsValid())
		{
			return FReply::Handled();
		}
		uint32 MemoryGiB = 0;
		if (!ParseUnsignedSetting(TraceMemoryGiB, MemoryGiB) || MemoryGiB == 0)
		{
			TraceReplayMessage = LOCTEXT("InvalidTargetMemory", "Enter a positive whole number of GiB.");
			TraceReplayResult.Reset();
			RefreshTraceSimulation();
			return FReply::Handled();
		}
		const TSharedPtr<const TraceServices::IAnalysisSession> Session = GetCurrentSession();
		if (!Session.IsValid())
		{
			TraceReplayMessage = LOCTEXT("NoActiveTrace", "Open a memory trace in Unreal Insights first.");
			TraceReplayResult.Reset();
			RefreshTraceSimulation();
			return FReply::Handled();
		}

		const TSharedPtr<FAllocatorProfile> Profile = ViewModel->GetProfile();
		auto Configuration = MakeTraceConfiguration(*Profile, MemoryGiB);

		TraceSession = Session;
		TraceProfile = Profile;
		TraceProfileSnapshot = *Profile;
		TraceMemoryGiBAtStart = MemoryGiB;
		bHasTraceContext = true;
		bTraceReplayStale = false;
		TraceReplayResult.Reset();
		TraceReplayMessage = LOCTEXT("ReplayRunning", "Reading allocation records and replaying on a background thread...");
		PendingReplay = Async(EAsyncExecution::ThreadPool,
			[SessionRef = Session.ToSharedRef(), Configuration = MoveTemp(Configuration)]() mutable
			{
				return ReplayTrace(SessionRef, MoveTemp(Configuration));
			});
		RefreshTraceSimulation();
		return FReply::Handled();
	}

	void SMallocBinnedInsights::RefreshTraceSimulation()
	{
		if (TraceSimulationContent.IsValid())
		{
			TraceSimulationContent->SetContent(MakeTraceSimulation());
		}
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
		OverviewContent.Reset();
		OptimizerContent.Reset();
		OptimizerScroll.Reset();
		TabManager->UnregisterAllTabSpawners();
	}

	TSharedRef<SDockTab> SMallocBinnedInsights::SpawnPanel(const FSpawnTabArgs& Args, FName TabId)
	{
		TSharedRef<SWidget> Content = SNullWidget::NullWidget;
		FText Title;
		if (TabId == OverviewTabId)
		{
			Title = LOCTEXT("OverviewTab", "Overview");
			Content = SAssignNew(OverviewContent, SBox)[MakeOverview()];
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
			Content = SAssignNew(OptimizerContent, SBox)[MakeOptimizer()];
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

	void SMallocBinnedInsights::RefreshProfileViews()
	{
		if (OverviewContent.IsValid())
		{
			OverviewContent->SetContent(MakeOverview());
		}
		RefreshOptimizerView();
		if (SelectedTimeline.IsValid())
		{
			SelectedTimeline->Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	void SMallocBinnedInsights::RefreshOptimizerView()
	{
		if (OptimizerContent.IsValid())
		{
			const float ScrollOffset = OptimizerScroll.IsValid() ? OptimizerScroll->GetScrollOffset() : 0.0f;
			OptimizerContent->SetContent(MakeOptimizer());
			OptimizerScroll->SetScrollOffset(ScrollOffset);
		}
	}

	void SMallocBinnedInsights::EditProfile(TFunction<void()> Edit)
	{
		if (ViewModel->GetProfile()->bReadOnly)
		{
			const TSharedPtr<FAllocatorProfile> OriginalProfile = ViewModel->GetProfile();
			ShowProfileDialog(MoveTemp(Edit));
			if (ViewModel->GetProfile() == OriginalProfile)
			{
				RefreshOptimizerView();
			}
		}
		else
		{
			Edit();
			RefreshProfileViews();
		}
	}

	void SMallocBinnedInsights::ShowProfileDialog(TFunction<void()> AfterCreate)
	{
		const TSharedRef<SEditableTextBox> Name = SNew(SEditableTextBox).Text(LOCTEXT("NewProfileDefaultName", "Custom MB2"));
		const TSharedRef<STextBlock> Error = SNew(STextBlock).ColorAndOpacity(FLinearColor(1.0f, 0.3f, 0.3f)).AutoWrapText(true);
		const TSharedRef<SWindow> Window = SNew(SWindow)
			.Title(LOCTEXT("CreateProfileTitle", "Create profile"))
			.ClientSize(FVector2D(420.0, 170.0))
			.SupportsMaximize(false).SupportsMinimize(false);
		const TWeakPtr<SWindow> WeakWindow = Window;
		Window->SetContent(
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(12.0f, 10.0f)
			[
				SNew(STextBlock).Text(LOCTEXT("CreateProfileDescription", "Create a named copy of the selected profile. The default profile is read-only.")).AutoWrapText(true)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(12.0f, 0.0f)[Name]
			+ SVerticalBox::Slot().AutoHeight().Padding(12.0f, 4.0f)[Error]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right).Padding(12.0f, 4.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 8.0f, 0.0f)
				[
					SNew(SButton).Text(LOCTEXT("CancelProfile", "Cancel"))
					.OnClicked_Lambda([WeakWindow]() { if (TSharedPtr<SWindow> Pinned = WeakWindow.Pin()) { Pinned->RequestDestroyWindow(); } return FReply::Handled(); })
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton).Text(LOCTEXT("CreateProfile", "Create profile"))
					.OnClicked_Lambda([this, Name, Error, WeakWindow, AfterCreate]()
					{
						FText Message;
						if (!ViewModel->CreateProfile(Name->GetText().ToString(), Message))
						{
							Error->SetText(Message);
							return FReply::Handled();
						}
						AfterCreate();
						RefreshProfileViews();
						if (TSharedPtr<SWindow> Pinned = WeakWindow.Pin()) { Pinned->RequestDestroyWindow(); }
						return FReply::Handled();
					})
				]
			]);
		FSlateApplication::Get().AddModalWindow(Window, FSlateApplication::Get().FindWidgetWindow(AsShared()), false);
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
						MakeBinBadge(FInsightsViewModel::BinName(Bin))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBinMetric)
						.Font(ValueFont)
						.Text(Bin.bHasSampleData
							? FText::Format(LOCTEXT("BinCardCapacity", "{0} / {1}"),
								FInsightsViewModel::FormatMiB(Bin.LiveRequestedMiB), FInsightsViewModel::FormatMiB(Bin.LiveCapacityMiB + UnusedMiB))
							: LOCTEXT("BinCardNoSample", "Sample data unavailable"))
						.ToolTipText(Bin.bLargeAllocations
							? LOCTEXT("LargeCardCapacityTooltip", "Left: bytes requested by live large allocations.\nRight: total capacity of those allocations.")
							: LOCTEXT("BinCardTotalCapacityTooltip", "Left: bytes requested by live allocations.\nRight: capacity of live and unused bins.\nPage headers and leftover space are excluded."))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBinMetric)
						.Font(FAppStyle::GetFontStyle("NormalFont"))
						.Text(Bin.bHasSampleData
							? FText::Format(Bin.bLargeAllocations
								? LOCTEXT("LargeCardOverhead", "Capacity overhead: {0}")
								: LOCTEXT("BinCardFragmentation", "Internal fragmentation: {0}"),
								FInsightsViewModel::FormatMiB(Bin.LiveCapacityMiB - Bin.LiveRequestedMiB))
							: LOCTEXT("BinCardFragmentationUnavailable", "Internal fragmentation: Not available"))
						.ToolTipText(Bin.bLargeAllocations
							? LOCTEXT("LargeCardOverheadTooltip", "Capacity of live large allocations\nminus their requested bytes.\nThis is not small-bin fragmentation.")
							: LOCTEXT("BinCardFragmentationTooltip", "Bytes unused inside live allocations\nwhen requests are smaller than their bins.\nCompletely unused bins are excluded."))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBinMetric)
						.Font(FAppStyle::GetFontStyle("NormalFont"))
						.Text(!Bin.bHasSampleData
							? LOCTEXT("BinCardUnusedUnavailable", "Total unused: Not available")
							: Bin.bLargeAllocations
							? LOCTEXT("LargeCardUnused", "Total unused: Not applicable")
							: FText::Format(LOCTEXT("BinCardUnusedBytes", "Total unused: {0}"), FText::AsMemory(UnusedBins * Bin.BinSize)))
						.ToolTipText(Bin.bLargeAllocations
							? LOCTEXT("LargeCardUnusedTooltip", "Large allocations are not served\nfrom small-bin pools or caches.")
							: LOCTEXT("BinCardUnusedTooltip", "Bytes in unused bins across the pool,\nthread-local caches, and shared recycler.\nEach bin is counted once.\nExcludes page slack and live allocation waste."))
					]
				]
			];
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakeTraceSimulation()
	{
		const TSharedRef<SVerticalBox> Content = SNew(SVerticalBox);
		Content->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
		[
			SNew(STextBlock).Text(LOCTEXT("TraceSimulationTitle", "Trace replay: modeled final snapshot"))
			.Font(FAppStyle::GetFontStyle("BoldFont"))
		];
		Content->AddSlot().AutoHeight()
		[
			SNew(STextBlock)
			.Text(LOCTEXT("TraceAssumptions",
				"Assumes UE 5.9.1 MallocBinned2 on Windows and the selected profile. "
				"Only system-memory allocation records are replayed; heap and swap records are excluded. "
				"Capture completeness, allocator configuration, and engine parity are not verified."))
			.AutoWrapText(true)
		];
		Content->AddSlot().AutoHeight().Padding(0.0f, 8.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 6.0f, 0.0f)
			[
				SNew(STextBlock).Text(LOCTEXT("TargetMemoryLabel", "Target physical memory (GiB):"))
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 12.0f, 0.0f)
			[
				SNew(SBox).WidthOverride(80.0f)
				[
					SNew(SEditableTextBox)
					.Text_Lambda([this]() { return TraceMemoryGiB; })
					.OnTextCommitted_Lambda([this](const FText& Text, ETextCommit::Type) { TraceMemoryGiB = Text; })
				]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton)
				.Text(LOCTEXT("RunTraceReplay", "Simulate active trace"))
				.IsEnabled_Lambda([this]() { return !PendingReplay.IsValid(); })
				.OnClicked(this, &SMallocBinnedInsights::StartTraceReplay)
			]
		];
		Content->AddSlot().AutoHeight()
		[
			SNew(STextBlock)
			.Text(TraceReplayMessage.IsEmpty()
				? LOCTEXT("TraceReplayReady", "Open a completed memory trace, then run the simulation.")
				: TraceReplayMessage)
			.AutoWrapText(true)
		];

		if (TraceReplayResult.IsSet())
		{
			using namespace MallocBinnedSimulation::V5_9_1;
			const FReplayResult& Result = TraceReplayResult->Result;
			Content->AddSlot().AutoHeight().Padding(0.0f, 8.0f)
			[
				SNew(STextBlock)
				.Text(FText::Format(LOCTEXT("TraceReplaySummary",
					"Live requested: {0} | Live capacity: {1} | Modeled metadata: {2}\n"
					"Small-pool requests: {3} | Large requests: {4} | Metadata requests: {5}\n"
					"Large allocations: {6} live, {7} requested, {8} capacity"),
					FText::AsMemory(Result.LiveRequestedBytes), FText::AsMemory(Result.LiveCapacityBytes),
					FText::AsMemory(Result.Metadata.ModeledMetadataBytes), FText::AsNumber(Result.Backend.SmallPoolRequests),
					FText::AsNumber(Result.Backend.LargeRequests), FText::AsNumber(Result.Backend.MetadataRequests),
					FText::AsNumber(Result.LargeAllocations.LiveAllocations),
					FText::AsMemory(Result.LargeAllocations.LiveRequestedBytes),
					FText::AsMemory(Result.LargeAllocations.LiveBackendBytes)))
				.AutoWrapText(true)
			];
			const int64 DiagnosticCount = Result.Diagnostics.Num();
			const int64 VisibleDiagnostics = FMath::Min<int64>(DiagnosticCount, 8);
			for (int64 Index = 0; Index < VisibleDiagnostics; ++Index)
			{
				const FDiagnostic& Diagnostic = Result.Diagnostics[Index];
				Content->AddSlot().AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::Format(LOCTEXT("TraceDiagnostic", "{0}: {1}"),
						FText::FromString(Diagnostic.Code), FText::FromString(Diagnostic.Message)))
					.AutoWrapText(true)
				];
			}
			if (DiagnosticCount > VisibleDiagnostics)
			{
				Content->AddSlot().AutoHeight()
				[
					SNew(STextBlock)
					.Text(FText::Format(LOCTEXT("TraceDiagnosticsOmitted", "{0} additional diagnostics are not shown."),
						FText::AsNumber(DiagnosticCount - VisibleDiagnostics)))
				];
			}
			const TSharedRef<SWrapBox> Cards = SNew(SWrapBox).UseAllottedSize(true);
			for (const FBinMetrics& Bin : Result.Bins)
			{
				Cards->AddSlot()
				[
					SNew(SBox).WidthOverride(BinCardWidth).Padding(4.0f)
					[
						SNew(SBorder).BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder")).Padding(6.0f)
						[
							SNew(STextBlock)
							.Text(FText::Format(LOCTEXT("TraceBinCard",
								"{0} B bin\nLive requested / total slot capacity: {1} / {2}\n"
								"Live allocations: {3} | Pool pages: {4}\n"
								"Unused slots: pool {5}, thread {6}, shared {7}"),
								FText::AsNumber(Bin.BinSizeBytes), FText::AsMemory(Bin.LiveRequestedBytes),
								FText::AsMemory(Bin.TotalPoolSlotCapacityBytes), FText::AsNumber(Bin.LiveAllocations),
								FText::AsNumber(Bin.PoolPageCount), FText::AsNumber(Bin.PoolFreeSlots),
								FText::AsNumber(Bin.ThreadCacheFreeSlots), FText::AsNumber(Bin.SharedRecyclerFreeSlots)))
							.AutoWrapText(true)
						]
					]
				];
			}
			Content->AddSlot().AutoHeight().Padding(0.0f, 8.0f)[Cards];
		}

		return SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder"))
			.Padding(10.0f)
			[Content];
	}

	TSharedRef<SWidget> SMallocBinnedInsights::MakeOverview()
	{
		TSharedRef<SWrapBox> Cards = SNew(SWrapBox).UseAllottedSize(true);
		FSlateFontInfo ProfileNameFont = FAppStyle::GetFontStyle("BoldFont");
		ProfileNameFont.Size = 16;
		for (int32 Index = 0; Index < ViewModel->GetModel().Bins.Num(); ++Index)
		{
			Cards->AddSlot()[MakeBinCard(Index)];
		}

		return SNew(SScrollBox)
			+ SScrollBox::Slot()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 12.0f)
				[
					SAssignNew(TraceSimulationContent, SBox)[MakeTraceSimulation()]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.0f)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("SamplePrototypeNotice", "Illustrative prototype below: sample data, not trace replay results."))
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBorder).BorderImage(FAppStyle::GetBrush("ToolPanel.GroupBorder")).Padding(10.0f)
					[
						SNew(SSampleTimeline).ViewModel(ViewModel).bSelectedBin(false)
						.ToolTipText(LOCTEXT("TimelineInteraction", "Illustrative OS-requested memory baseline;\nnot a result for the selected profile.\nDrag to set the time marker.\nUse the mouse wheel to zoom."))
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.0f, 12.0f, 4.0f, 4.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
					[
						SNew(STextBlock).Text(LOCTEXT("ProfileHeading", "Profile"))
							.ColorAndOpacity(FSlateColor::UseSubduedForeground())
					]
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text_Lambda([Model = ViewModel]() { return FText::FromString(Model->GetProfile()->Name); })
						.Font(ProfileNameFont).AutoWrapText(true)
					]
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
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)
				[
					MakeBinBadge(TAttribute<FText>::CreateLambda([Model = ViewModel]() { return Model->SelectedBinName(); }))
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
						if (!Model->GetSelectedBin().bHasSampleData)
						{
							return LOCTEXT("BinTimelineUnavailable", "Sample footprint: Not available");
						}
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
					SNew(STextBlock).Text(LOCTEXT("CachesTimeline", "Illustrative OS-requested memory (sample baseline)"))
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
		const TSharedRef<SEditableTextBox> NewBin = SNew(SEditableTextBox)
			.HintText(LOCTEXT("BinSizeHint", "Size in bytes"));
		const TSharedRef<STextBlock> Error = SNew(STextBlock).AutoWrapText(true)
			.ColorAndOpacity(FLinearColor(1.0f, 0.3f, 0.3f));
		const TSharedRef<SEditableTextBox> MaxAlignment = SNew(SEditableTextBox)
			.Text(FText::FromString(FString::Printf(TEXT("%u"), ViewModel->GetProfile()->MaxSmallPoolAlignment)));
		const TSharedRef<SEditableTextBox> PrefillLimit = SNew(SEditableTextBox)
			.Text(FText::FromString(FString::Printf(TEXT("%u"), ViewModel->GetProfile()->ThreadCachePrefillLimit)));
		const TSharedRef<STextBlock> SettingsError = SNew(STextBlock).AutoWrapText(true)
			.ColorAndOpacity(FLinearColor(1.0f, 0.3f, 0.3f));
		const TSharedRef<SVerticalBox> BinRows = SNew(SVerticalBox);
		BinRows->AddSlot().AutoHeight()
		[
			SNew(SBorder)
			.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FStyleColors::Header)
			.Padding(FMargin(4.0f, 3.0f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(18.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock).Text(LOCTEXT("BinColumn", "Bin"))
				]
				+ SHorizontalBox::Slot().FillWidth(0.75f).HAlign(HAlign_Center).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(LOCTEXT("AggressiveColumn", "Disable on aggressive"))
						.AutoWrapText(true)
						.ToolTipText(LOCTEXT("DisableAggressiveTooltip", "Exclude this bin when aggressive\nmemory saving is enabled."))
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SBox).WidthOverride(28.0f)
				]
			]
		];
		for (const FProfileBin& Bin : ViewModel->GetProfile()->Bins)
		{
			const uint32 Size = Bin.Size;
			const TSharedRef<SBorder> Row = SNew(SBorder)
				.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
				.BorderBackgroundColor(FLinearColor::Transparent)
				.Padding(FMargin(4.0f, 1.0f));
			const TWeakPtr<SBorder> WeakRow = Row;
			Row->SetContent(
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(18.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock).Text(FText::Format(LOCTEXT("EditorBinSize", "{0} B bin"), FText::AsNumber(Size)))
				]
				+ SHorizontalBox::Slot().FillWidth(0.75f).HAlign(HAlign_Center).VAlign(VAlign_Center)
				[
					SNew(SCheckBox)
					.IsChecked_Lambda([Model = ViewModel, Size]()
					{
						const FProfileBin* CurrentBin = Model->GetProfile()->Bins.FindByPredicate([Size](const FProfileBin& Item) { return Item.Size == Size; });
						return CurrentBin && CurrentBin->bDisableWhenAggressive ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
					})
					.ToolTipText(LOCTEXT("DisableAggressiveTooltip", "Exclude this bin when aggressive\nmemory saving is enabled."))
					.OnCheckStateChanged_Lambda([this, Size](ECheckBoxState State)
					{
						EditProfile([this, Size, State]() { ViewModel->SetBinDisabledWhenAggressive(Size, State == ECheckBoxState::Checked); });
					})
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SBox).WidthOverride(28.0f).HAlign(HAlign_Center).VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonStyle(&FAppStyle::GetWidgetStyle<FButtonStyle>("SimpleButton"))
						.ContentPadding(2.0f)
						.ToolTipText(LOCTEXT("RemoveBinTooltip", "Remove this bin from the profile."))
						.Visibility_Lambda([WeakRow]() { return WeakRow.IsValid() && WeakRow.Pin()->IsHovered() ? EVisibility::Visible : EVisibility::Hidden; })
						.OnClicked_Lambda([this, Size]()
						{
							EditProfile([this, Size]() { ViewModel->RemoveBin(Size); });
							return FReply::Handled();
						})
						[
							SNew(SImage).Image(FAppStyle::GetBrush("Icons.Delete"))
						]
					]
				]);
			BinRows->AddSlot().AutoHeight()[Row];
		}

		return SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(8.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f)
				[
					SNew(SComboBox<TSharedPtr<FAllocatorProfile>>)
					.OptionsSource(&ViewModel->GetProfiles())
					.InitiallySelectedItem(ViewModel->GetProfile())
					.OnGenerateWidget_Lambda([](TSharedPtr<FAllocatorProfile> Item)
					{
						return SNew(STextBlock).Text(FText::FromString(Item->Name));
					})
					.OnSelectionChanged_Lambda([this](TSharedPtr<FAllocatorProfile> Item, ESelectInfo::Type)
					{
						if (Item.IsValid() && Item != ViewModel->GetProfile())
						{
							ViewModel->SelectProfile(Item);
							RefreshProfileViews();
						}
					})
					[
						SNew(STextBlock).Text_Lambda([Model = ViewModel]() { return FText::FromString(Model->GetProfile()->Name); })
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(8.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SButton).Text(LOCTEXT("DuplicateProfile", "New profile"))
					.OnClicked_Lambda([this]() { ShowProfileDialog([]() {}); return FReply::Handled(); })
				]
			]
			+ SVerticalBox::Slot().FillHeight(1.0f).Padding(8.0f)
			[
				SAssignNew(OptimizerScroll, SScrollBox)
				+ SScrollBox::Slot()
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SExpandableArea).InitiallyCollapsed(!bBinSettingsExpanded)
						.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
						.BorderBackgroundColor(FStyleColors::Header)
						.BodyBorderImage(FAppStyle::GetBrush("WhiteBrush"))
						.BodyBorderBackgroundColor(FStyleColors::Panel)
						.HeaderPadding(FMargin(6.0f, 5.0f))
						.OnAreaExpansionChanged_Lambda([this](bool bExpanded) { bBinSettingsExpanded = bExpanded; })
						.HeaderContent()[SNew(STextBlock).Text(LOCTEXT("SmallAllocations", "Bins for small allocations"))]
						.BodyContent()
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(4.0f, 4.0f, 4.0f, 6.0f)
							[
								SNew(STextBlock).Text(LOCTEXT("ProfileNotice", "Profiles are temporary UI scenarios. No simulation or optimization is available."))
								.AutoWrapText(true)
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(4.0f, 0.0f, 4.0f, 3.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f)[NewBin]
								+ SHorizontalBox::Slot().AutoWidth().Padding(6.0f, 0.0f, 0.0f, 0.0f)
								[
									SNew(SButton).Text(LOCTEXT("AddBin", "Create bin"))
									.OnClicked_Lambda([this, NewBin, Error]()
									{
										uint32 Size = 0;
										FText Message;
										if (!LexTryParseString(Size, *NewBin->GetText().ToString()) || !ViewModel->ValidateBin(Size, Message))
										{
											Error->SetText(Message.IsEmpty() ? LOCTEXT("InvalidNumber", "Enter a valid bin size in bytes.") : Message);
											return FReply::Handled();
										}
										EditProfile([this, Size]()
										{
											FText AddError;
											if (!ViewModel->AddBin(Size, AddError))
											{
												UE_LOG(LogTemp, Error, TEXT("Cannot add profile bin: %s"), *AddError.ToString());
											}
										});
										return FReply::Handled();
									})
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(4.0f, 0.0f)
							[
								SNew(SBox)
								.Visibility_Lambda([Error]() { return Error->GetText().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
								[Error]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(4.0f, 0.0f, 4.0f, 6.0f)
							[
								SNew(SCheckBox)
								.IsChecked_Lambda([Model = ViewModel]()
								{
									return Model->GetProfile()->bAggressive ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
								})
								.OnCheckStateChanged_Lambda([this](ECheckBoxState State)
								{
									EditProfile([this, State]() { ViewModel->SetAggressive(State == ECheckBoxState::Checked); });
								})
								[SNew(STextBlock).Text(LOCTEXT("AggressiveSetting", "Aggressive memory saving"))]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SBorder)
								.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
								.BorderBackgroundColor(FStyleColors::Recessed)
								.Padding(0.0f)
								[BinRows]
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
					[
						SNew(SExpandableArea).InitiallyCollapsed(!bOtherSettingsExpanded)
						.BorderImage(FAppStyle::GetBrush("WhiteBrush"))
						.BorderBackgroundColor(FStyleColors::Header)
						.BodyBorderImage(FAppStyle::GetBrush("WhiteBrush"))
						.BodyBorderBackgroundColor(FStyleColors::Panel)
						.HeaderPadding(FMargin(6.0f, 5.0f))
						.OnAreaExpansionChanged_Lambda([this](bool bExpanded) { bOtherSettingsExpanded = bExpanded; })
						.HeaderContent()[SNew(STextBlock).Text(LOCTEXT("OtherSettings", "Other settings"))]
						.BodyContent()
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(8.0f, 3.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
								[
									SNew(STextBlock).Text(LOCTEXT("AlignmentSetting", "Max small allocation alignment (bytes)"))
									.AutoWrapText(true)
									.ToolTipText(LOCTEXT("AlignmentSettingTooltip", "Hypothetical maximum small-pool alignment.\nThe MB2 reference value is 256 bytes."))
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									SNew(SBox).WidthOverride(100.0f)[MaxAlignment]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(8.0f, 3.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
								[
									SNew(STextBlock).Text(LOCTEXT("ExtraSetting", "Thread-cache prefill limit (items)"))
									.AutoWrapText(true)
									.ToolTipText(LOCTEXT("ExtraSettingTooltip", "GMallocBinnedAllocExtra limits extra bins\nadded to the thread cache on the slow path."))
								]
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
								[
									SNew(SBox).WidthOverride(100.0f)[PrefillLimit]
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(8.0f, 0.0f)
							[
								SNew(SBox)
								.Visibility_Lambda([SettingsError]() { return SettingsError->GetText().IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible; })
								[SettingsError]
							]
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(8.0f, 4.0f, 8.0f, 8.0f)
							[
								SNew(SButton).Text(LOCTEXT("ApplyOtherSettings", "Apply settings"))
								.OnClicked_Lambda([this, MaxAlignment, PrefillLimit, SettingsError]()
								{
									uint32 AlignmentValue = 0;
									uint32 PrefillValue = 0;
									FText Message;
									if (!ParseUnsignedSetting(MaxAlignment->GetText(), AlignmentValue) ||
										!ParseUnsignedSetting(PrefillLimit->GetText(), PrefillValue))
									{
										SettingsError->SetText(LOCTEXT("InvalidSettingNumber", "Enter whole, non-negative numbers for both settings."));
										return FReply::Handled();
									}
									if (!FInsightsViewModel::ValidateOtherSettings(AlignmentValue, PrefillValue, Message))
									{
										SettingsError->SetText(Message);
										return FReply::Handled();
									}
									SettingsError->SetText(FText::GetEmpty());
									if (AlignmentValue != ViewModel->GetProfile()->MaxSmallPoolAlignment ||
										PrefillValue != ViewModel->GetProfile()->ThreadCachePrefillLimit)
									{
										EditProfile([this, AlignmentValue, PrefillValue]()
										{
											FText SetError;
											if (!ViewModel->SetOtherSettings(AlignmentValue, PrefillValue, SetError))
											{
												UE_LOG(LogTemp, Error, TEXT("Cannot update profile settings: %s"), *SetError.ToString());
											}
										});
									}
									return FReply::Handled();
								})
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left).Padding(4.0f, 12.0f)
					[
						SNew(SButton).Text(LOCTEXT("GenerateProfiles", "Generate profiles with optimizer")).IsEnabled(false)
						.ToolTipText(LOCTEXT("OptimizationUnavailable", "Optimization is not implemented yet."))
					]
				]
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
