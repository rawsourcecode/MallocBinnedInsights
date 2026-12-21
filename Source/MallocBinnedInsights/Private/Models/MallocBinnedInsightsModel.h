#pragma once

#include "CoreMinimal.h"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	struct FBinSample
	{
		uint32 BinSize = 0;
		bool bLargeAllocations = false;
		uint64 LiveAllocations = 0;
		double LiveRequestedMiB = 0.0;
		double LiveCapacityMiB = 0.0;
		uint32 PoolPages = 0;
		uint64 TotalAllocations = 0;
		uint32 Threads = 0;
		TArray<double> FootprintMiB;
		uint64 UnusedPoolBins = 0;
		uint64 UnusedThreadCacheBins = 0;
		uint64 UnusedRecyclerBins = 0;
	};

	struct FInsightsSampleModel
	{
		double DurationSeconds = 0.0;
		TArray<FBinSample> Bins;
		TArray<double> GlobalFootprintMiB;

		static FInsightsSampleModel Create();
	};
}
