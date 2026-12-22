#include "MallocBinnedInsightsViewModel.h"

#include "Algo/MaxElement.h"

#define LOCTEXT_NAMESPACE "MallocBinnedInsightsViewModel"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	FInsightsViewModel::FInsightsViewModel()
		: SampleModel(FInsightsSampleModel::Create())
	{
		Profile = MakeShared<FAllocatorProfile>();
		Profile->Name = TEXT("Default MB2");
		Profile->bReadOnly = true;
		for (const FBinSample& Bin : SampleModel.Bins)
		{
			if (!Bin.bLargeAllocations)
			{
				Profile->Bins.Add({ Bin.BinSize, Bin.BinSize > 13104 });
			}
		}
		Profiles.Add(Profile);
		RebuildBins();
	}

	void FInsightsViewModel::SelectProfile(TSharedPtr<FAllocatorProfile> InProfile)
	{
		check(InProfile.IsValid() && Profiles.Contains(InProfile));
		Profile = InProfile;
		RebuildBins();
	}

	bool FInsightsViewModel::CreateProfile(const FString& Name, FText& Error)
	{
		const FString Trimmed = Name.TrimStartAndEnd();
		if (Trimmed.IsEmpty() || Profiles.ContainsByPredicate([&Trimmed](const TSharedPtr<FAllocatorProfile>& Item) { return Item->Name.Equals(Trimmed, ESearchCase::IgnoreCase); }))
		{
			Error = LOCTEXT("InvalidProfileName", "Enter a unique, non-empty profile name.");
			return false;
		}
		Profile = MakeShared<FAllocatorProfile>(*Profile);
		Profile->Name = Trimmed;
		Profile->bReadOnly = false;
		Profiles.Add(Profile);
		RebuildBins();
		return true;
	}

	bool FInsightsViewModel::ValidateBin(uint32 Size, FText& Error) const
	{
		if (Size < 16 || Size > 65520 || Size % 16 != 0 || Profile->Bins.Num() >= 256
			|| Profile->Bins.ContainsByPredicate([Size](const FProfileBin& Bin) { return Bin.Size == Size; }))
		{
			Error = LOCTEXT("InvalidBin", "Use a unique multiple of 16 between 16 and 65520 bytes (maximum 256 bins).");
			return false;
		}
		return true;
	}

	bool FInsightsViewModel::AddBin(uint32 Size, FText& Error)
	{
		if (Profile->bReadOnly)
		{
			Error = LOCTEXT("ReadOnlyProfile", "The default profile is read-only.");
			return false;
		}
		if (!ValidateBin(Size, Error))
		{
			return false;
		}
		Profile->Bins.Add({ Size, false });
		Profile->Bins.Sort([](const FProfileBin& A, const FProfileBin& B) { return A.Size < B.Size; });
		RebuildBins();
		return true;
	}

	void FInsightsViewModel::RemoveBin(uint32 Size)
	{
		if (!ensureMsgf(!Profile->bReadOnly, TEXT("Cannot modify a read-only profile.")))
		{
			return;
		}
		Profile->Bins.RemoveAll([Size](const FProfileBin& Bin) { return Bin.Size == Size; });
		RebuildBins();
	}

	void FInsightsViewModel::SetAggressive(bool bEnabled)
	{
		if (!ensureMsgf(!Profile->bReadOnly, TEXT("Cannot modify a read-only profile.")))
		{
			return;
		}
		Profile->bAggressive = bEnabled;
		RebuildBins();
	}

	void FInsightsViewModel::SetBinDisabledWhenAggressive(uint32 Size, bool bDisabled)
	{
		if (!ensureMsgf(!Profile->bReadOnly, TEXT("Cannot modify a read-only profile.")))
		{
			return;
		}
		FProfileBin* Bin = Profile->Bins.FindByPredicate([Size](const FProfileBin& Item) { return Item.Size == Size; });
		if (!ensureMsgf(Bin, TEXT("Cannot modify a bin that is not in the profile.")))
		{
			return;
		}
		Bin->bDisableWhenAggressive = bDisabled;
		RebuildBins();
	}

	bool FInsightsViewModel::ValidateOtherSettings(uint32 MaxAlignment, uint32 PrefillLimit, FText& Error)
	{
		if (MaxAlignment < 16 || !FMath::IsPowerOfTwo(MaxAlignment))
		{
			Error = LOCTEXT("InvalidMaxAlignment", "Maximum alignment must be a power of two of at least 16 bytes.");
			return false;
		}
		if (PrefillLimit > MAX_int32)
		{
			Error = LOCTEXT("InvalidPrefillLimit", "Thread-cache prefill must be between 0 and 2147483647.");
			return false;
		}
		return true;
	}

	bool FInsightsViewModel::SetOtherSettings(uint32 MaxAlignment, uint32 PrefillLimit, FText& Error)
	{
		if (Profile->bReadOnly)
		{
			Error = LOCTEXT("ReadOnlyProfile", "The default profile is read-only.");
			return false;
		}
		if (!ValidateOtherSettings(MaxAlignment, PrefillLimit, Error))
		{
			return false;
		}
		Profile->MaxSmallPoolAlignment = MaxAlignment;
		Profile->ThreadCachePrefillLimit = PrefillLimit;
		return true;
	}

	void FInsightsViewModel::RebuildBins()
	{
		Model = SampleModel;
		Model.Bins.Reset();
		for (const FProfileBin& Bin : Profile->Bins)
		{
			if (Profile->bAggressive && Bin.bDisableWhenAggressive)
			{
				continue;
			}
			const FBinSample* Sample = Profile->bReadOnly ? SampleModel.Bins.FindByPredicate([&Bin](const FBinSample& Item) { return !Item.bLargeAllocations && Item.BinSize == Bin.Size; }) : nullptr;
			if (Sample)
			{
				Model.Bins.Add(*Sample);
			}
			else
			{
				FBinSample& NewBin = Model.Bins.AddDefaulted_GetRef();
				NewBin.BinSize = Bin.Size;
				NewBin.bHasSampleData = false;
			}
		}
		FBinSample Large = SampleModel.Bins.Last();
		if (!Profile->bReadOnly)
		{
			Large.bHasSampleData = false;
			Large.FootprintMiB.Reset();
		}
		Model.Bins.Add(MoveTemp(Large));
		Model.Bins.StableSort([](const FBinSample& Left, const FBinSample& Right)
		{
			return Left.bHasSampleData && !Right.bHasSampleData;
		});
		SelectedBin = 0;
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
		if (!Bin.bHasSampleData)
		{
			return LOCTEXT("NoBinSampleSummary", "No sample metrics for this bin.");
		}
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
		if (!Bin.bHasSampleData)
		{
			return FText::GetEmpty();
		}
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
