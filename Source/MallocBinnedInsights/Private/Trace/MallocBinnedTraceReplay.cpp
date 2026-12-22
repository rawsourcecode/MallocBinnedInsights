#include "Trace/MallocBinnedTraceReplay.h"

#include "Common/ProviderLock.h"
#include "HAL/PlatformProcess.h"
#include "ProfilingDebugging/MemoryTrace.h"
#include "TraceServices/Model/AllocationsProvider.h"
#include "TraceServices/Model/AnalysisSession.h"

#define LOCTEXT_NAMESPACE "MallocBinnedTraceReplay"

namespace UE::Insights::MemoryProfiler::MallocBinned
{
	using namespace MallocBinnedSimulation::V5_9_1;

	bool AppendTraceAllocation(const FTraceAllocationRecord& Record, FReplayInput& Input, FText& Error)
	{
		const bool bFreed = Record.EndEventIndex != MAX_uint32;
		if (bFreed && Record.EndEventIndex <= Record.StartEventIndex)
		{
			Error = LOCTEXT("InvalidEventOrder", "An allocation has an invalid provider event order.");
			return false;
		}
		// TraceServices uses zero-size, zero-alignment placeholders for missing allocations.
		const bool bMissingAllocation = Record.Size == 0 && Record.Alignment == 0;
		if (Record.Alignment == 0 && !bMissingAllocation)
		{
			Error = FText::Format(LOCTEXT("UnknownAllocationAlignment",
				"A trace allocation has no known alignment and cannot be replayed "
				"(size {0}, start index {1}, end index {2}, start time {3}, end time {4}, threads {5}/{6})."),
				FText::AsNumber(Record.Size), FText::AsNumber(Record.StartEventIndex),
				FText::AsNumber(Record.EndEventIndex), FText::AsNumber(Record.StartTime),
				FText::AsNumber(Record.EndTime), FText::AsNumber(Record.AllocThreadId),
				FText::AsNumber(Record.FreeThreadId));
			return false;
		}
		const int32 EventCount = (bMissingAllocation ? 0 : 1) + (bFreed ? 1 : 0);
		if (Input.Events.Num() > MAX_int32 - EventCount)
		{
			Error = LOCTEXT("EventLimit", "The trace exceeds the simulation event limit.");
			return false;
		}
		if (!bMissingAllocation)
		{
			Input.Events.Add(FSimulationEvent::Allocation(Record.StartEventIndex, Record.StartTime,
				Record.AllocThreadId, Record.Address, Record.Size, Record.Alignment));
		}
		if (bFreed)
		{
			Input.Events.Add(FSimulationEvent::Free(Record.EndEventIndex, Record.EndTime,
				Record.FreeThreadId, Record.Address));
		}
		return true;
	}

	bool SortTraceEvents(FReplayInput& Input, FText& Error)
	{
		Input.Events.Sort([](const FSimulationEvent& Left, const FSimulationEvent& Right)
		{
			return Left.Sequence < Right.Sequence;
		});
		for (int32 Index = 1; Index < Input.Events.Num(); ++Index)
		{
			if (Input.Events[Index - 1].Sequence == Input.Events[Index].Sequence)
			{
				Error = LOCTEXT("DuplicateEventIndex", "The allocation provider returned duplicate event indexes.");
				return false;
			}
		}
		return true;
	}

	FConfiguration MakeTraceConfiguration(const FAllocatorProfile& Profile, uint32 MemoryGiB)
	{
		FConfiguration Configuration = FConfiguration::Standard(
			FSystemEnvironment::Windows(static_cast<uint64>(MemoryGiB) * 1024 * 1024 * 1024));
		Configuration.Bins.Reset();
		for (const FProfileBin& Bin : Profile.Bins)
		{
			Configuration.Bins.Add({ Bin.Size, Bin.bDisableWhenAggressive });
		}
		Configuration.bAggressiveMemorySaving = Profile.bAggressive;
		Configuration.MaximumSmallPoolAlignmentBytes = Profile.MaxSmallPoolAlignment;
		Configuration.ThreadCachePrefillLimit = Profile.ThreadCachePrefillLimit;
		return Configuration;
	}

	FTraceReplayOutput ReplayTrace(const TSharedRef<const TraceServices::IAnalysisSession>& Session,
		FConfiguration Configuration)
	{
		FTraceReplayOutput Output;
		const TraceServices::IAllocationsProvider* Provider = nullptr;
		double Duration = 0.0;
		{
			TraceServices::FAnalysisSessionReadScope SessionLock(*Session);
			if (!Session->IsAnalysisComplete())
			{
				Output.Error = LOCTEXT("AnalysisInProgress", "Wait for trace analysis to finish before replaying.");
				return Output;
			}
			Duration = Session->GetDurationSeconds();
			Provider = TraceServices::ReadAllocationsProvider(*Session);
		}
		if (!Provider)
		{
			Output.Error = LOCTEXT("NoAllocationProvider", "This trace has no memory allocation provider.");
			return Output;
		}

		TraceServices::IAllocationsProvider::FQueryHandle Query = 0;
		{
			TraceServices::FProviderReadScopeLock ProviderLock(*Provider);
			if (!Provider->IsInitialized() || !Provider->HasAllocationEvents())
			{
				Output.Error = LOCTEXT("NoAllocationEvents", "This trace has no usable memory allocation events.");
				return Output;
			}
			const uint64 PageSize = Provider->GetPlatformPageSize();
			if (PageSize == 0 || PageSize > MAX_uint32 || !FMath::IsPowerOfTwo(PageSize))
			{
				Output.Error = LOCTEXT("InvalidTracePageSize", "The trace reports an unsupported platform page size.");
				return Output;
			}
			Configuration.Environment.OsPageSizeBytes = static_cast<uint32>(PageSize);
			const TraceServices::IAllocationsProvider::FQueryParams Params{
				TraceServices::IAllocationsProvider::EQueryRule::AaB, 0.0, Duration, 0.0, 0.0
			};
			Query = Provider->StartQuery(Params);
		}
		if (Query == 0)
		{
			Output.Error = LOCTEXT("QueryStartFailed", "Could not start the memory allocation query.");
			return Output;
		}

		FReplayInput Input;
		bool bReadFailed = false;
		for (;;)
		{
			const TraceServices::IAllocationsProvider::FQueryStatus Status = Provider->PollQuery(Query);
			if (Status.Status == TraceServices::IAllocationsProvider::EQueryStatus::Done)
			{
				break;
			}
			if (Status.Status == TraceServices::IAllocationsProvider::EQueryStatus::Working)
			{
				FPlatformProcess::Sleep(0.005f);
				continue;
			}
			if (Status.Status != TraceServices::IAllocationsProvider::EQueryStatus::Available)
			{
				Output.Error = LOCTEXT("QueryFailed", "The memory allocation query returned an unexpected status.");
				bReadFailed = true;
				break;
			}

			TraceServices::FProviderReadScopeLock ProviderLock(*Provider);
			for (auto Page = Status.NextResult(); Page.IsValid(); Page = Status.NextResult())
			{
				for (uint32 Index = 0; Index < Page->Num(); ++Index)
				{
					const TraceServices::IAllocationsProvider::FAllocation* Allocation = Page->Get(Index);
					if (Allocation->GetRootHeap() != EMemoryTraceRootHeap::SystemMemory ||
						Allocation->IsHeap() || Allocation->IsSwap())
					{
						++Output.ExcludedRecords;
						continue;
					}
					++Output.AllocationRecords;
					if (!bReadFailed)
					{
						const FTraceAllocationRecord Record{
							Allocation->GetStartEventIndex(), Allocation->GetEndEventIndex(),
							Allocation->GetStartTime(), Allocation->GetEndTime(),
							Allocation->GetAllocThreadId(), Allocation->GetFreeThreadId(),
							Allocation->GetAddress(), Allocation->GetSize(), Allocation->GetAlignment()
						};
						if (Record.Size == 0 && Record.Alignment == 0)
						{
							++Output.MissingAllocationRecords;
						}
						bReadFailed = !AppendTraceAllocation(Record, Input, Output.Error);
					}
				}
			}
		}
		Provider->CancelQuery(Query);
		if (bReadFailed)
		{
			return Output;
		}
		if (Input.Events.IsEmpty())
		{
			Output.Error = LOCTEXT("NoSystemAllocations", "The trace contains no replayable system-memory allocation records.");
			return Output;
		}
		if (!SortTraceEvents(Input, Output.Error))
		{
			return Output;
		}
		Output.EventCount = Input.Events.Num();
		Output.Result = Replay(Configuration, Input);
		if (!Output.Result.bValid)
		{
			const FString Detail = Output.Result.Diagnostics.IsEmpty()
				? TEXT("Unknown simulation error") : Output.Result.Diagnostics.Last().Message;
			Output.Error = FText::Format(LOCTEXT("SimulationFailed", "Replay failed: {0}"), FText::FromString(Detail));
			return Output;
		}
		Output.bSuccess = true;
		return Output;
	}
}

#undef LOCTEXT_NAMESPACE
