#pragma once

#include "Models/MallocBinnedInsightsModel.h"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	class FInsightsViewModel
	{
	public:
		FInsightsViewModel();

		const FInsightsSampleModel& GetModel() const { return Model; }
		const FBinSample& GetSelectedBin() const { return Model.Bins[SelectedBin]; }
		int32 GetSelectedBinIndex() const { return SelectedBin; }
		void SelectBin(int32 Index);

		static FText BinName(const FBinSample& Bin);
		static FText FormatMiB(double Value);
		static FText FormatCount(uint64 Value);
		FText SelectedBinName() const;
		FText SelectedBinSummary() const;
		FText SelectedBinDetails() const;
		FText GlobalPeak() const;

	private:
		FInsightsSampleModel Model;
		int32 SelectedBin = 0;
	};
}
