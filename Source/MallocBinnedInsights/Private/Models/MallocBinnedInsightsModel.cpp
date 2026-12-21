#include "MallocBinnedInsightsModel.h"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	FInsightsSampleModel FInsightsSampleModel::Create()
	{
		FInsightsSampleModel Model;
		Model.DurationSeconds = 60.0;
		const TArray<FBinSample> Samples = {
			{ 16, false, 245000, 2.9, 3.7, 80, 910000, 12, { 1.0, 1.5, 2.2, 2.7, 3.1, 3.4, 3.8, 4.2, 4.5, 4.8, 5.0, 5.0, 5.0 }, 40000, 12000, 8000 },
			{ 32, false, 178000, 4.2, 5.4, 112, 730000, 10, { 0.8, 1.4, 2.1, 2.9, 3.6, 4.1, 4.8, 5.2, 5.8, 6.3, 6.7, 7.0, 7.0 }, 22000, 8000, 4000 },
			{ 64, false, 92000, 4.1, 5.6, 112, 425000, 9, { 0.5, 1.0, 1.6, 2.4, 3.2, 3.9, 4.7, 5.5, 6.0, 6.6, 7.0, 7.0, 7.0 }, 12000, 4000, 2000 },
			{ 128, false, 41000, 3.8, 5.0, 104, 189000, 8, { 0.3, 0.8, 1.3, 1.9, 2.5, 3.1, 3.8, 4.4, 5.0, 5.6, 6.0, 6.5, 6.5 }, 8000, 1500, 500 },
			{ 256, false, 18000, 3.4, 4.4, 96, 72000, 6, { 0.2, 0.5, 0.9, 1.4, 1.9, 2.4, 3.0, 3.6, 4.2, 4.7, 5.2, 5.7, 6.0 }, 4000, 800, 200 },
			{ 0, true, 180, 13.2, 15.0, 0, 2400, 5, { 1.0, 2.0, 3.0, 4.5, 6.0, 7.5, 9.0, 10.0, 11.0, 12.0, 13.0, 14.0, 15.0 } }
		};

		// UE 5.9.1 MallocBinned2 standard configuration; aggressive memory saving omits the last three.
		constexpr uint32 BinSizes[] = {
			16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208,
			256, 288, 320, 384, 448, 512, 560, 624, 720, 816, 912, 1008,
			1168, 1392, 1520, 1680, 1872, 2032, 2256, 2608, 2976, 3264,
			3632, 4080, 4368, 4672, 5040, 5456, 5952, 6544, 7280, 8176,
			9360, 10912, 13104, 16368, 21840, 32752
		};
		Model.Bins.Reserve(UE_ARRAY_COUNT(BinSizes) + 1);
		for (const uint32 Size : BinSizes)
		{
			if (const FBinSample* Sample = Samples.FindByPredicate([Size](const FBinSample& Bin) { return !Bin.bLargeAllocations && Bin.BinSize == Size; }))
			{
				Model.Bins.Add(*Sample);
			}
			else
			{
				FBinSample& Bin = Model.Bins.AddDefaulted_GetRef();
				Bin.BinSize = Size;
				Bin.bHasSampleData = false;
			}
		}
		Model.Bins.Add(Samples.Last());

		Model.GlobalFootprintMiB.Init(0.0, Model.Bins[0].FootprintMiB.Num());
		for (const FBinSample& Bin : Model.Bins)
		{
			if (!Bin.bHasSampleData)
			{
				continue;
			}
			check(Bin.FootprintMiB.Num() == Model.GlobalFootprintMiB.Num());
			for (int32 Index = 0; Index < Model.GlobalFootprintMiB.Num(); ++Index)
			{
				Model.GlobalFootprintMiB[Index] += Bin.FootprintMiB[Index];
			}
		}
		return Model;
	}
}
