#pragma once

#include "CoreMinimal.h"
#include "MallocBinnedSimulation/Simulation.h"
#include "Models/MallocBinnedInsightsModel.h"

namespace TraceServices
{
	class IAnalysisSession;
}

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	struct FTraceAllocationRecord
	{
		uint32 StartEventIndex = 0;
		uint32 EndEventIndex = MAX_uint32;
		double StartTime = 0.0;
		double EndTime = 0.0;
		uint32 AllocThreadId = 0;
		uint32 FreeThreadId = 0;
		uint64 Address = 0;
		uint64 Size = 0;
		uint32 Alignment = 0;
	};

	struct FTraceReplayOutput
	{
		bool bSuccess = false;
		FText Error;
		uint64 AllocationRecords = 0;
		uint64 ExcludedRecords = 0;
		uint64 MissingAllocationRecords = 0;
		uint64 EventCount = 0;
		MallocBinnedSimulation::V5_9_1::FReplayResult Result;
	};

	bool AppendTraceAllocation(const FTraceAllocationRecord& Record,
		MallocBinnedSimulation::V5_9_1::FReplayInput& Input, FText& Error);
	bool SortTraceEvents(MallocBinnedSimulation::V5_9_1::FReplayInput& Input, FText& Error);
	MallocBinnedSimulation::V5_9_1::FConfiguration MakeTraceConfiguration(
		const FAllocatorProfile& Profile, uint32 MemoryGiB);
	FTraceReplayOutput ReplayTrace(const TSharedRef<const TraceServices::IAnalysisSession>& Session,
		MallocBinnedSimulation::V5_9_1::FConfiguration Configuration);
}
