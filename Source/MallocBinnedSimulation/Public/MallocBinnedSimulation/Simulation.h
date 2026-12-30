#pragma once

#include "CoreTypes.h"
#include "Containers/Array.h"
#include "Containers/UnrealString.h"

// This is for MB2, will refactor once we care about MB3, MB4 and MB-GPU
namespace MallocBinnedSimulation::V5_9_1 
{
	inline constexpr uint64 GiB = 1024ull * 1024ull * 1024ull;
	inline constexpr uint64 MiB = 1024ull * 1024ull;
	inline constexpr uint64 KiB = 1024ull;

	enum class ESimulationEventKind
	{
		Allocate,
		Free
	};

	struct FSimulationEvent
	{
		ESimulationEventKind Kind = ESimulationEventKind::Allocate;

		// Strictly increasing trace/provider order; do not sort concurrent events by timestamp.
		uint64 Sequence = 0;
		double TimeSeconds = 0.0;
		uint32 ThreadId = 0;

		// Trace address used only to match an allocation with its free.
		uint64 Address = 0;
		uint64 SizeBytes = 0;
		uint32 AlignmentBytes = 0;

		static MALLOCBINNEDSIMULATION_API FSimulationEvent Allocation(
			uint64 Sequence,
			double TimeSeconds,
			uint32 ThreadId,
			uint64 Address,
			uint64 SizeBytes,
			uint32 AlignmentBytes);

		static MALLOCBINNEDSIMULATION_API FSimulationEvent Free(
			uint64 Sequence,
			double TimeSeconds,
			uint32 ThreadId,
			uint64 Address);
	};

	struct FSystemEnvironment
	{
		FString Platform;
		uint64 TotalPhysicalMemoryBytes = 0;
		uint64 AddressSpaceStart = 0;
		// Exclusive upper bound used by the versioned metadata-sizing rules.
		uint64 AddressSpaceLimit = 0;
		uint32 OsPageSizeBytes = 0;
		uint32 BinnedPageSizeBytes = 0;
		uint32 BinnedAllocationGranularityBytes = 0;
		// Captured for platform provenance; current replay does not execute OS allocation APIs.
		uint32 OsAllocationGranularityBytes = 0;
		uint32 PointerSizeBytes = 0;

		static MALLOCBINNEDSIMULATION_API FSystemEnvironment WindowsX64(
			uint64 TotalPhysicalMemoryBytes,
			uint32 OsPageSizeBytes = 4096,
			uint32 BinnedPageSizeBytes = 65536,
			uint32 BinnedAllocationGranularityBytes = 4096,
			uint32 OsAllocationGranularityBytes = 65536);
	};

	struct FBinDefinition
	{
		uint32 SizeBytes = 0;
		bool bDisabledWhenAggressive = false;
	};

	struct FConfiguration
	{
		TArray<FBinDefinition> Bins;
		bool bAggressiveMemorySaving = false;
		bool bThreadCachesEnabled = true;
		uint32 StandardAlignmentBytes = 16; // 16 by default, changing this requires careful consideration, see MB3 and MB4 for reference
		uint32 MaximumSmallPoolAlignmentBytes = 256;
		uint32 ThreadCachePrefillLimit = 32;
		uint32 CacheBundleCount = 64;
		uint64 CacheBundleSizeBytes = 65536;
		uint32 SharedRecyclerBundlesPerBin = 8;
		uint32 PoolHeaderSizeBytes = 16; // 16 by default, changing this requires careful consideration, see MB3 and MB4 for reference
		FSystemEnvironment Environment;

		static MALLOCBINNEDSIMULATION_API FConfiguration Standard(FSystemEnvironment Environment);
	};

	struct FReplayInput
	{
		TArray<FSimulationEvent> Events;
		// False means the trace may omit allocations that were already live at capture start.
		bool bCompleteFromAllocatorStartup = false;
	};

	struct FBinMetrics
	{
		uint32 BinSizeBytes = 0;
		uint64 LiveAllocations = 0;
		uint64 TotalAllocations = 0;
		uint64 LiveRequestedBytes = 0;
		uint64 LiveSlotCapacityBytes = 0;
		uint64 InternalWasteBytes = 0;
		uint64 ThreadCacheFreeSlots = 0;
		uint64 SharedRecyclerFreeSlots = 0;
		uint64 PoolFreeSlots = 0;
		uint64 TotalUnusedSlots = 0;
		uint64 TotalUnusedBinCapacityBytes = 0;
		uint64 PoolPageCount = 0;
		uint64 PoolReservedBytes = 0;
		uint64 TotalPoolSlotCapacityBytes = 0;
		uint64 PoolPageSlackBytes = 0;
	};

	struct FLargeAllocationMetrics
	{
		uint64 LiveAllocations = 0;
		uint64 LiveRequestedBytes = 0;
		uint64 LiveBackendBytes = 0;
		uint64 TotalAllocations = 0;
	};

	struct FBackendMetrics
	{
		// These are modeled allocator-backend requests, not observed OS syscalls.
		uint64 SmallPoolRequests = 0;
		uint64 SmallPoolRequestedBytes = 0;
		uint64 SmallPoolReleases = 0;
		uint64 SmallPoolReleasedBytes = 0;
		uint64 LargeRequests = 0;
		uint64 LargeRequestedBytes = 0;
		uint64 LargeReleases = 0;
		uint64 LargeReleasedBytes = 0;
		uint64 MetadataRequests = 0;
		uint64 MetadataRequestedBytes = 0;
	};

	struct FMetadataMetrics
	{
		uint64 InitialHashTableBytes = 0;
		uint64 CollisionHashBucketBytes = 0;
		uint64 PoolInfoArrayBytes = 0;
		uint64 PoolInfoArrayCount = 0;
		uint64 ModeledMetadataBytes = 0;
		bool bUsesSyntheticAddressPlacement = true;
		TArray<FString> UnmodeledComponents;
	};

	struct FDiagnostic
	{
		enum class ESeverity
		{
			Info,
			Warning,
			Error
		};

		ESeverity Level = ESeverity::Info;
		FString Code;
		FString Message;
	};

	struct FReplayResult
	{
		bool bValid = false;
		bool bComplete = false;
		bool bOsSystemCallsSimulated = false;
		FString EngineRevision = TEXT("5.9.1");
		uint64 LiveAllocations = 0;
		uint64 LiveRequestedBytes = 0;
		uint64 LiveCapacityBytes = 0;
		uint64 PeakLiveRequestedBytes = 0;
		TArray<FBinMetrics> Bins;
		FLargeAllocationMetrics LargeAllocations;
		FBackendMetrics Backend;
		FMetadataMetrics Metadata;
		TArray64<FDiagnostic> Diagnostics;
	};

	MALLOCBINNEDSIMULATION_API FReplayResult Replay(const FConfiguration& InConfiguration, const FReplayInput& Input);
}
