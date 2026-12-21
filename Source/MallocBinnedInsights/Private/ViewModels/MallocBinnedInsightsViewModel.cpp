#include "MallocBinnedInsightsViewModel.h"

#include "Algo/MaxElement.h"

#define LOCTEXT_NAMESPACE "MallocBinnedInsightsViewModel"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	FInsightsViewModel::FInsightsViewModel()
		: Model(FInsightsSampleModel::Create())
	{
	}

	void FInsightsViewModel::SelectBin(int32 Index)
	{
		check(Model.Bins.IsValidIndex(Index));
		SelectedBin = Index;
	}

	FText FInsightsViewModel::BinName(const FBinSample& Bin)
	{
		return Bin.bLargeAllocations
			? LOCTEXT("LargeAllocations", "Large allocations")
			: FText::Format(LOCTEXT("BinName", "{0} B bin"), FText::AsNumber(Bin.BinSize));
	}

	FText FInsightsViewModel::FormatMiB(double Value)
	{
		FNumberFormattingOptions Options;
		Options.SetMinimumFractionalDigits(1);
		Options.SetMaximumFractionalDigits(1);
		return FText::Format(LOCTEXT("MiB", "{0} MiB"), FText::AsNumber(Value, &Options));
	}

	FText FInsightsViewModel::FormatCount(uint64 Value)
	{
		return FText::AsNumber(Value);
	}

	FText FInsightsViewModel::SelectedBinName() const
	{
		return BinName(GetSelectedBin());
	}

	FText FInsightsViewModel::SelectedBinSummary() const
	{
		const FBinSample& Bin = GetSelectedBin();
		const FText SummaryFormat = Bin.bLargeAllocations
			? LOCTEXT("LargeSummary", "Live requested: {0}\nLive capacity: {1}\nCapacity overhead: {2}\nLive allocations: {3}")
			: LOCTEXT("BinSummary", "Live requested: {0}\nLive bin capacity: {1}\nInternal fragmentation: {2}\nLive allocations: {3}");
		return FText::Format(
			SummaryFormat,
			FormatMiB(Bin.LiveRequestedMiB), FormatMiB(Bin.LiveCapacityMiB),
			FormatMiB(Bin.LiveCapacityMiB - Bin.LiveRequestedMiB), FormatCount(Bin.LiveAllocations));
	}

	FText FInsightsViewModel::SelectedBinDetails() const
	{
		const FBinSample& Bin = GetSelectedBin();
		const FText Pages = Bin.bLargeAllocations
			? LOCTEXT("NotApplicable", "Not applicable")
			: FormatCount(Bin.PoolPages);
		return FText::Format(
			LOCTEXT("BinDetails", "Pool pages: {0}\nTotal allocations: {1}\nThreads involved: {2}\nBackend calls: Not available\nCache occupancy: Not available"),
			Pages, FormatCount(Bin.TotalAllocations), FormatCount(Bin.Threads));
	}

	FText FInsightsViewModel::GlobalPeak() const
	{
		return FormatMiB(*Algo::MaxElement(Model.GlobalFootprintMiB));
	}
}

#undef LOCTEXT_NAMESPACE
