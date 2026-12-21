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
		const TArray<TSharedPtr<FAllocatorProfile>>& GetProfiles() const { return Profiles; }
		TSharedPtr<FAllocatorProfile> GetProfile() const { return Profile; }
		void SelectProfile(TSharedPtr<FAllocatorProfile> InProfile);
		bool CreateProfile(const FString& Name, FText& Error);
		bool ValidateBin(uint32 Size, FText& Error) const;
		bool AddBin(uint32 Size, FText& Error);
		void RemoveBin(uint32 Size);
		void SetAggressive(bool bEnabled);
		void SetBinDisabledWhenAggressive(uint32 Size, bool bDisabled);
		static bool ValidateOtherSettings(uint32 MaxAlignment, uint32 PrefillLimit, FText& Error);
		bool SetOtherSettings(uint32 MaxAlignment, uint32 PrefillLimit, FText& Error);

		static FText BinName(const FBinSample& Bin);
		static FText FormatMiB(double Value);
		static FText FormatCount(uint64 Value);
		FText SelectedBinName() const;
		FText SelectedBinSummary() const;
		FText SelectedBinDetails() const;
		FText GlobalPeak() const;

	private:
		FInsightsSampleModel Model;
		FInsightsSampleModel SampleModel;
		TArray<TSharedPtr<FAllocatorProfile>> Profiles;
		TSharedPtr<FAllocatorProfile> Profile;
		void RebuildBins();
		int32 SelectedBin = 0;
	};
}
