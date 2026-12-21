#include "MallocBinnedInsightsModel.h"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	FInsightsSampleModel FInsightsSampleModel::Create()
	{
		FInsightsSampleModel Model;
		Model.DurationSeconds = 60.0;
		Model.Bins = {
			{ 16, false, 245000, 2.9, 3.7, 80, 910000, 12, { 1.0, 1.5, 2.2, 2.7, 3.1, 3.4, 3.8, 4.2, 4.5, 4.8, 5.0, 5.0, 5.0 }, 40000, 12000, 8000 },
			{ 32, false, 178000, 4.2, 5.4, 112, 730000, 10, { 0.8, 1.4, 2.1, 2.9, 3.6, 4.1, 4.8, 5.2, 5.8, 6.3, 6.7, 7.0, 7.0 }, 22000, 8000, 4000 },
			{ 64, false, 92000, 4.1, 5.6, 112, 425000, 9, { 0.5, 1.0, 1.6, 2.4, 3.2, 3.9, 4.7, 5.5, 6.0, 6.6, 7.0, 7.0, 7.0 }, 12000, 4000, 2000 },
			{ 128, false, 41000, 3.8, 5.0, 104, 189000, 8, { 0.3, 0.8, 1.3, 1.9, 2.5, 3.1, 3.8, 4.4, 5.0, 5.6, 6.0, 6.5, 6.5 }, 8000, 1500, 500 },
			{ 256, false, 18000, 3.4, 4.4, 96, 72000, 6, { 0.2, 0.5, 0.9, 1.4, 1.9, 2.4, 3.0, 3.6, 4.2, 4.7, 5.2, 5.7, 6.0 }, 4000, 800, 200 },
			{ 0, true, 180, 13.2, 15.0, 0, 2400, 5, { 1.0, 2.0, 3.0, 4.5, 6.0, 7.5, 9.0, 10.0, 11.0, 12.0, 13.0, 14.0, 15.0 } }
		};

		Model.GlobalFootprintMiB.Init(0.0, Model.Bins[0].FootprintMiB.Num());
		for (const FBinSample& Bin : Model.Bins)
		{
			check(Bin.FootprintMiB.Num() == Model.GlobalFootprintMiB.Num());
			for (int32 Index = 0; Index < Model.GlobalFootprintMiB.Num(); ++Index)
			{
				Model.GlobalFootprintMiB[Index] += Bin.FootprintMiB[Index];
			}
		}
		return Model;
	}
}
