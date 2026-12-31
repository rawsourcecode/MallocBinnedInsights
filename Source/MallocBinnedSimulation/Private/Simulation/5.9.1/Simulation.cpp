#include "MallocBinnedSimulation/Simulation.h"

#include "Containers/Map.h"
#include "Containers/Set.h"
#include "Math/UnrealMathUtility.h"

#include <algorithm>
#include <limits>

namespace MallocBinnedSimulation::V5_9_1
{
	namespace
	{
		constexpr uint32 MinimumPoolHeaderSize = 16;
		
		// size and alignment of 8 could be possible after Unreal introduced the FPoolHeader class,
		// however such bins are only available in MB3 and MB4 right now, so we define 16 as the minimum
		constexpr uint32 MinimumBinSize = 16; 
		constexpr uint32 MinimumBinAlignment = 16;
		
		constexpr uint32 MaximumDefaultRecyclerBundles = 8;

		bool IsPowerOfTwo(const uint64 Value)
		{
			return Value != 0 && FMath::IsPowerOfTwo(Value);
		}

		bool RoundUpPowerOfTwo(const uint64 Value, uint64& Result)
		{
			if (Value == 0)
			{
				Result = 0;
				return true;
			}
			if (Value > (static_cast<uint64>(1) << 63))
			{
				return false;
			}
			Result = FMath::RoundUpToPowerOfTwo64(Value);
			return true;
		}

		bool AlignUp(const uint64 Value, const uint64 Alignment, uint64& Result)
		{
			// AlignArbitrary can overflow its intermediate sum even when the result fits.
			if (Alignment == 0)
			{
				return false;
			}
			const uint64 Remainder = Value % Alignment;
			const uint64 Extra = Remainder == 0 ? 0 : Alignment - Remainder;
			if (Value > MAX_uint64 - Extra)
			{
				return false;
			}
			Result = Value + Extra;
			return true;
		}

		bool IsValidAlignment(const uint32 Alignment)
		{
			return IsPowerOfTwo(Alignment);
		}

		uint64 BundleCapacity(const FConfiguration& Config, const uint32 BinSize)
		{
			const uint64 MaxBySize = Config.CacheBundleSizeBytes / BinSize;
			return FMath::Clamp(/*X*/ MaxBySize, /*Min*/ 1, /*Max*/ Config.CacheBundleCount);
		}

		struct FSlot
		{
			int32 PageIndex = 0; // The FPoolPage that owns this FSlot
		};

		struct FPoolPage // Equivalent to FPoolInfo in MB2 terms
		{
			uint64 TakenSlots = 0;
			uint64 BackendBytes = 0;
			bool bActive = true;
			TArray<int32> FreeSlots; // The pool page is divided by the bin size that represents, each one of those entries is a "slot" identified by "the index" of such slot
		};

		struct FThreadBinCache
		{
			TArray<int32> Partial;
			TArray<int32> Full;
		};

		struct FAllocationState
		{
			bool bLarge = false;
			int32 BinIndex = 0;
			int32 SlotIndex = 0;
			uint64 RequestedBytes = 0;
			uint64 CapacityBytes = 0;
			uint64 BackendBytes = 0;
		};

		struct FBinState
		{
			FBinDefinition Definition;
			
			// Pool header related
			bool FirstBinIsPoolHeader = false; // True if the pool header is considered the "first bin" of the pool page, otherwise the headers lives in the leftover slack memory of the pool page
			uint64 LeftoverPageSlack = 0;
			
			uint64 LiveAllocations = 0;
			uint64 TotalAllocations = 0;
			uint64 LiveRequestedBytes = 0;
			uint64 LiveCapacityBytes = 0;
			TArray<int32> Pages;
			TArray<TArray<int32>> SharedBundles; // Models memory in the GlobalRecycler (i.e. thread-shared cache)
		};
		
		// The address recorded by the unreal trace
		struct FPointerMetadata
		{
			FPointerMetadata(
				const uint64 InHashCollisionTag,
				const uint64 InHashBucketIndex,
				const uint64 InPoolInfoIndex,
				const uint64 InBinIndex) :
				HashCollisionTag(InHashCollisionTag),
				HashBucketIndex(InHashBucketIndex),
				PoolInfoIndex(InPoolInfoIndex),
				BinIndex(InBinIndex)
			{}
						
			uint64 HashCollisionTag;
			uint64 HashBucketIndex;
			uint64 PoolInfoIndex;
			uint64 BinIndex;
		};
		
		// Used to ignore the HashCollisionTag and predict collisions in the metadata hash bucket
		struct FPointerLocationKeyFuncs : BaseKeyFuncs<FPointerMetadata, FPointerMetadata, /*bInAllowDuplicateKeys=*/false>
		{
			static FORCEINLINE const FPointerMetadata& GetSetKey(const FPointerMetadata& Element)
			{
				return Element;
			}

			static FORCEINLINE bool Matches(const FPointerMetadata& A, const FPointerMetadata& B)
			{
				return A.HashBucketIndex == B.HashBucketIndex &&
					A.PoolInfoIndex == B.PoolInfoIndex &&
					A.BinIndex == B.BinIndex;
			}

			static FORCEINLINE uint32 GetKeyHash(const FPointerMetadata& Key)
			{
				uint32 Hash = GetTypeHash(Key.HashBucketIndex);
				Hash = HashCombineFast(Hash, GetTypeHash(Key.PoolInfoIndex));
				Hash = HashCombineFast(Hash, GetTypeHash(Key.BinIndex));
				return Hash;
			}
		};

		// Used to unpack the metadata from an address recorded by the unreal trace
		struct FPointerMetadataUnpacker
		{
			FPointerMetadataUnpacker() = default;

			FPointerMetadataUnpacker(
				const uint64 InPointerToPoolInfoShift,
				const uint64 InPoolInfoToHashBucketShift,
				const uint64 InHashKeyShift,
				const uint64 InMaxHashBuckets,
				const uint64 InPoolInfosPerPage) :
				PointerToPoolInfoShift(InPointerToPoolInfoShift),
				PoolInfoToHashBucketShift(InPoolInfoToHashBucketShift),
				HashKeyShift(InHashKeyShift),
				MaxHashBuckets(InMaxHashBuckets),
				PoolInfosPerPage(InPoolInfosPerPage)
			{}
			
			FPointerMetadata FromPointer(const uint64 Pointer) const
			{
				const uint64 BinMask = (PointerToPoolInfoShift < 64)
					? ((1ull << PointerToPoolInfoShift) - 1)
					: ~0ull;
				const uint64 BucketMask = (MaxHashBuckets > 0) ? (MaxHashBuckets - 1) : 0;
				const uint64 PoolMask = (PoolInfosPerPage > 0) ? (PoolInfosPerPage - 1) : 0;

				const uint64 ShiftedHash = (HashKeyShift < 64) ? (Pointer >> HashKeyShift) : 0;
				const uint64 ShiftedPool = (PointerToPoolInfoShift < 64) ? (Pointer >> PointerToPoolInfoShift) : 0;

				return FPointerMetadata{
					/*HashCollisionTag*/ ShiftedHash,
					/*HashBucketIndex*/ ShiftedHash & BucketMask,
					/*PoolInfoIndex*/ ShiftedPool & PoolMask,
					/*BinIndex*/ Pointer & BinMask
				};
			}
			
		private:
			uint64 PointerToPoolInfoShift = 0;
			uint64 PoolInfoToHashBucketShift = 0;
			uint64 HashKeyShift = 0;
			uint64 MaxHashBuckets = 0;
			uint64 PoolInfosPerPage = 0;
		};
				
		class FSimulator
		{
		public:
			FSimulator(const FConfiguration& InConfig, const FReplayInput& InInput)
				: Config(InConfig)
				, Input(InInput)
			{
				Result.bComplete = Input.bCompleteFromAllocatorStartup;
				if (!Result.bComplete)
				{
					AddDiagnostic(FDiagnostic::ESeverity::Warning, TEXT("partial_trace"),
						TEXT("The input does not confirm allocator-startup coverage; live totals may omit allocations that predate the trace."));
				}
				AddDiagnostic(FDiagnostic::ESeverity::Info, TEXT("os_operations_abstracted"),
					TEXT("Backend request sizes are modeled; platform HAL behavior and kernel/OS calls are not simulated."));
				AddDiagnostic(FDiagnostic::ESeverity::Info, TEXT("synthetic_metadata_addresses"),
					TEXT("Metadata estimates use deterministic synthetic address placement and may differ from actual process addresses."));
				AddDiagnostic(FDiagnostic::ESeverity::Info, TEXT("cache_lifecycle_assumptions"),
					TEXT("Cache transfers are replayed from allocation/free thread IDs; allocator trims, thread exits, and concurrent cache flushes are not inferred."));
				AddDiagnostic(FDiagnostic::ESeverity::Warning, TEXT("metadata_scope"),
					TEXT("Metadata totals cover the hash table, collision-bucket chunks, and pool-info arrays; thread-cache TLS metadata and platform allocator overhead are not modeled."));
				Result.Metadata.UnmodeledComponents = {
					TEXT("per-thread cache TLS metadata"),
					TEXT("platform metadata allocator overhead")
				};
			}

			FReplayResult Run()
			{
				if (!Initialize())
				{
					return MoveTemp(Result);
				}

				uint64 PreviousSequence = 0;
				bool bFirstEvent = true;
				for (const FSimulationEvent& TraceEvent : Input.Events)
				{
					if (!bFirstEvent && TraceEvent.Sequence <= PreviousSequence)
					{
						Fail(TEXT("event_order"), TEXT("Event sequence values must be strictly increasing."));
						return MoveTemp(Result);
					}
					bFirstEvent = false;
					PreviousSequence = TraceEvent.Sequence;

					if (!FMath::IsFinite(TraceEvent.TimeSeconds) || TraceEvent.TimeSeconds < 0.0)
					{
						Fail(TEXT("invalid_timestamp"), TEXT("Each event must have a finite, non-negative timestamp."));
						return MoveTemp(Result);
					}

					if (TraceEvent.Kind == ESimulationEventKind::Allocate)
					{
						if (!ProcessAllocation(TraceEvent))
						{
							return MoveTemp(Result);
						}
					}
					else if (TraceEvent.Kind == ESimulationEventKind::Free)
					{
						if (!ProcessFree(TraceEvent))
						{
							return MoveTemp(Result);
						}
					}
					else
					{
						Fail(TEXT("invalid_event_kind"), TEXT("The event kind is not supported."));
						return MoveTemp(Result);
					}
				}

				if (!BuildSummaries())
				{
					return MoveTemp(Result);
				}
				Result.bValid = true;
				return MoveTemp(Result);
			}

		private:
			bool Initialize()
			{
				if (Config.Bins.IsEmpty())
				{
					return Fail(TEXT("missing_bins"), TEXT("At least one bin definition is required."));
				}
				if (Config.Environment.Platform.IsEmpty())
				{
					return Fail(TEXT("missing_platform"), TEXT("A target platform must be specified in the system environment."));
				}
				if (Config.Environment.TotalPhysicalMemoryBytes == 0)
				{
					return Fail(TEXT("missing_physical_memory"), TEXT("Total physical memory must be provided explicitly."));
				}
				if (Config.Environment.AddressSpaceLimit <= Config.Environment.AddressSpaceStart)
				{
					return Fail(TEXT("invalid_address_range"), TEXT("The address-space limit must be greater than its start."));
				}
				if (Config.Environment.OsPageSizeBytes == 0 ||
					!IsPowerOfTwo(Config.Environment.OsPageSizeBytes) ||
					Config.Environment.BinnedPageSizeBytes == 0 ||
					!IsPowerOfTwo(Config.Environment.BinnedPageSizeBytes) ||
					Config.Environment.BinnedPageSizeBytes < 65536 ||
					Config.Environment.BinnedAllocationGranularityBytes == 0 ||
					Config.Environment.OsAllocationGranularityBytes == 0)
				{
					return Fail(TEXT("invalid_page_geometry"), TEXT("OS page size must be a power of two, the binned page size must be a power of two and at least 64 KiB, and allocation granularities must be non-zero."));
				}
				if (Config.Environment.PointerSizeBytes != 4 && Config.Environment.PointerSizeBytes != 8)
				{
					return Fail(TEXT("invalid_pointer_size"), TEXT("Pointer size must be 4 or 8 bytes."));
				}
				if (Config.PoolHeaderSizeBytes != MinimumPoolHeaderSize)
				{
					return Fail(TEXT("invalid_pool_header_size"), TEXT("Pool-header size must be 16, changing this value requires re-design of the allocator itself."));
				}
				if (Config.StandardAlignmentBytes != MinimumBinAlignment)
				{
					return Fail(TEXT("invalid_standard_small_pool_alignment"), TEXT("The 'standard' small-pool alignment must be 16."));
				}
				if (!IsPowerOfTwo(Config.MaximumSmallPoolAlignmentBytes) ||
					Config.MaximumSmallPoolAlignmentBytes < Config.StandardAlignmentBytes ||
					Config.MaximumSmallPoolAlignmentBytes > Config.Environment.BinnedPageSizeBytes)
				{
					return Fail(TEXT("invalid_max_small_pool_alignment"), TEXT("Maximum small-pool alignment must be a valid power of two bigger than 16."));
				}
				if (Config.CacheBundleCount == 0 ||
					Config.CacheBundleCount > MAX_uint8 ||
					Config.CacheBundleSizeBytes == 0)
				{
					return Fail(TEXT("invalid_allocator_limits"), TEXT("Cache bundle limits are invalid."));
				}
				if (Config.ThreadCachePrefillLimit > static_cast<uint32>(MAX_int32))
				{
					return Fail(TEXT("invalid_prefill_limit"), TEXT("Thread-cache prefill must fit in a signed 32-bit engine setting."));
				}

				uint32 PreviousBinSize = 0;
				for (const FBinDefinition& Bin : Config.Bins)
				{
					// Although bins of 8 bytes seem possible after the FPoolHeader class was introduced, 8b is not defined at SmallBinSizesInternal @ MallocBinned2.cpp,
					// only MB3 and MB4 have bins of 8 bytes so we enforce 16 as the minimum here
					if (Bin.SizeBytes < MinimumBinSize ||
						!IsAligned(Bin.SizeBytes, MinimumBinAlignment) ||
						Bin.SizeBytes <= PreviousBinSize)
					{
						return Fail(TEXT("invalid_bin_table"), TEXT("Bin sizes must be strictly increasing multiples of 16 bytes and at least 16 bytes."));
					}
					PreviousBinSize = Bin.SizeBytes;
					if (!Config.bAggressiveMemorySaving || !Bin.bDisabledWhenAggressive)
					{
						if (Bin.SizeBytes > Config.Environment.BinnedPageSizeBytes)
						{
							return Fail(TEXT("bin_exceeds_page"), TEXT("Every active small bin must fit within the configured binned page."));
						}
						FBinState State;
						State.Definition = Bin;
						Bins.Add(MoveTemp(State));
					}
				}
				if (Bins.IsEmpty())
				{
					return Fail(TEXT("no_active_bins"), TEXT("The selected configuration has no active small bins."));
				}
				if (Config.SharedRecyclerBundlesPerBin > MaximumDefaultRecyclerBundles)
				{
					return Fail(TEXT("recycler_limit_exceeded"), TEXT("UE 5.9.1 limits the shared recycler to at most 8 bundles per bin."));
				}

				Result.Bins.Reserve(Bins.Num());
				if (!InitializeMetadataGeometry())
				{
					return false;
				}
				return true;
			}

			bool InitializeMetadataGeometry() // Code here highlights internals at FPtrToPoolMapping::Init and FPtrToPoolMapping::GetHashBucketAndPoolIndices
			{
				const uint64 PointerBytes = Config.Environment.PointerSizeBytes;
				
				// This is sizeof(FPoolInfo)
				// 8 comes from adding sizeof:
				// - uint16_t		Taken;
				// - ECanary		Canary; where `enum class ECanary : uint16_t` 
				// - uint32_t		AllocSize;
				// 3 * PointerBytes comes from adding sizeof:
				// - FFreeBlock*	FirstFreeBlock;
				// - FPoolInfo*		Next;
				// - FPoolInfo**	PtrToPrevNext;
				PoolInfoRecordBytes = 8 + 3 * PointerBytes;

				// This is sizeof(FPoolHashBucket)
				// 4 * PointerBytes comes from adding sizeof:
				// UPTRINT			 				BucketIndex; similar to size_t i.e. uint32 if sizeof(void*) == 4 and uint64 if sizeof(void*) == 8  
				// typename AllocType::FPoolInfo* 	FirstPool;
				// FPoolHashBucket* 				Prev; 
				// FPoolHashBucket* 				Next; 
				HashBucketRecordBytes = 4 * PointerBytes;
				
				NumPoolsPerAddressPage = Config.Environment.BinnedPageSizeBytes / PoolInfoRecordBytes;
				if (NumPoolsPerAddressPage == 0)
				{
					return Fail(TEXT("invalid_pool_info_geometry"), TEXT("The binned page is too small for a pool-info array."));
				}
				
				NumHashBucketsPerAddressPage = Config.Environment.BinnedPageSizeBytes / HashBucketRecordBytes;
				if (NumHashBucketsPerAddressPage == 0)
				{
					return Fail(TEXT("invalid_hash_bucket_geometry"), TEXT("The binned page is too small for a pool-hash-bucket array."));
				}
				// E ---------------- D ------------------- C ----------------- B ---------------- A
				// | CollisionTagBits | HashBucketIndexBits | PoolInfoIndexBits | PointerIndexBits |
				
				// From A to B: Get to the bitfield that represents the index of the PoolInfo in the metadata table
				const uint32 PointerToPoolInfoShift = FMath::CeilLogTwo(Config.Environment.BinnedPageSizeBytes);
				
				// From B to C: Get to the bitfield that represents the index of the HashBucket in the metadata table
				const uint32 PoolInfoToHashBucketShift = static_cast<uint32>(FMath::CeilLogTwo64(NumPoolsPerAddressPage));
				
				// From A to C: 
				const uint32 HashKeyShift = PointerToPoolInfoShift + PoolInfoToHashBucketShift;
				if (HashKeyShift >= 63)
				{
					return Fail(TEXT("invalid_hash_geometry"), TEXT("Configured page geometry produces an unsupported hash key."));
				}

				// MaxHashBuckets represents the total number of buckets of the HashMap (dependent on system settings like total RAM),
				// a bucket points to a page of 2048 pools (for 64bit systems), and a pool points to 64KiB of memory consisting of the actual memory
				// that the allocator returns to users
				// Relevant code it's at FPtrToPoolMapping::Init
				const uint64 AddressSpan = Config.Environment.AddressSpaceLimit - Config.Environment.AddressSpaceStart;
				uint64 RoundedAddressSpan = 0;
				if (!RoundUpPowerOfTwo(AddressSpan, RoundedAddressSpan))
				{
					return Fail(TEXT("address_span_overflow"), TEXT("The configured address range is too large to model."));
				}
				
				MaxHashBuckets = RoundedAddressSpan >> HashKeyShift;
				if (MaxHashBuckets == 0)
				{
					return Fail(TEXT("address_range_too_small"), TEXT("The configured address range cannot contain one allocator hash bucket."));
				}

				// The initial bytes allocated for the HashBucketTable comes from TMallocBinnedCommon::AllocateHashBuckets() which is invoked by FMallocBinned2::FMallocBinned2()
				uint64 RawHashBytes = 0;
				if (!Multiply(MaxHashBuckets, HashBucketRecordBytes, RawHashBytes) ||
					!AlignUp(RawHashBytes, Config.Environment.BinnedAllocationGranularityBytes, Result.Metadata.HashBucketBytes))
				{
					return Fail(TEXT("hash_table_size_overflow"), TEXT("The initial hash-table size overflows the supported byte range."));
				}
				
				NextSyntheticAddress = Config.Environment.AddressSpaceStart;
				AddressSpanBytes = AddressSpan;
				PointerMetadataUnpacker = FPointerMetadataUnpacker{
					PointerToPoolInfoShift,
					PoolInfoToHashBucketShift,
					HashKeyShift,
					MaxHashBuckets,
					NumPoolsPerAddressPage,					
				};
				return true;
			}

			bool ProcessAllocation(const FSimulationEvent& TraceEvent)
			{
				if (TraceEvent.Address == 0)
				{
					return Fail(TEXT("null_allocation_address"), TEXT("Allocation events must have a non-null address."));
				}
				if (!IsValidAlignment(TraceEvent.AlignmentBytes))
				{
					return Fail(TEXT("invalid_event_alignment"), TEXT("Allocation alignment must be a non-zero power of two."));
				}
				if (TraceEvent.AlignmentBytes > Config.Environment.BinnedPageSizeBytes)
				{
					return Fail(TEXT("alignment_exceeds_page"), TEXT("UE 5.9.1 does not support allocation alignment greater than the configured binned page size."));
				}
				if (Allocations.Contains(TraceEvent.Address))
				{
					return Fail(TEXT("duplicate_live_address"), TEXT("An allocation address was reused before its previous allocation was freed."));
				}
				if (Allocations.Num() == MAX_int32)
				{
					return Fail(TEXT("allocation_limit"), TEXT("The replay exceeds the allocation container's element limit."));
				}

				int32 BinIndex = 0;
				if (FindBin(TraceEvent.SizeBytes, TraceEvent.AlignmentBytes, BinIndex))
				{
					return AllocateSmall(TraceEvent, BinIndex);
				}
				return AllocateLarge(TraceEvent);
			}

			bool FindBin(uint64 SizeBytes, uint32 AlignmentBytes, int32& BinIndex) const
			{
				// By default, MaxSmallSize is (32768-16)b and StandardAlignmentBytes is 16b, check Unreal function [bool UseSmallAlloc](https://github.com/EpicGames/UnrealEngine/blob/eda5199e4813e6c9e2bafd301b096b6c1715ddac/Engine/Source/Runtime/Core/Private/HAL/MallocBinned2.cpp#L569)
				// alignment smaller than 16 is just handled as if this was aligned to 16 as 0xNNNNNNN0 is also a multiple of 1, 2, 4, 8
				// if the alignment is less than 16 but not power of two the real allocator will treat this as undefined behavior but won't crash,
				// we capture such events in ProcessAllocation instead
				const uint64 MaxSmallSize = Bins.Last().Definition.SizeBytes;
				if (SizeBytes <= MaxSmallSize && AlignmentBytes <= Config.StandardAlignmentBytes)
				{
					for (int32 Index = 0; Index < Bins.Num(); ++Index)
					{
						if (Bins[Index].Definition.SizeBytes >= SizeBytes)
						{
							BinIndex = Index;
							return true;
						}
					}
					return false;
				}

				const uint32 EffectiveAlignment = FMath::Max(AlignmentBytes, Config.StandardAlignmentBytes);
				uint64 AlignedSize = 0;
				constexpr uint64 MIN_BIN_SIZE = 1; // allocations of 0 bytes take a 16b bin, Unreal tried to improve this in MB3 https://github.com/EpicGames/UnrealEngine/commit/c7d6b3c43da9f806db2ac3ba5af855f63063dd24 however the change was backout
				if (!AlignUp(FMath::Max(SizeBytes, MIN_BIN_SIZE), EffectiveAlignment, AlignedSize) ||
					AlignedSize > MaxSmallSize ||
					EffectiveAlignment > Config.MaximumSmallPoolAlignmentBytes)
				{
					return false;
				}
				for (int32 Index = 0; Index < Bins.Num(); ++Index)
				{
					const uint32 Candidate = Bins[Index].Definition.SizeBytes;
					if (Candidate >= AlignedSize && Candidate % EffectiveAlignment == 0)
					{
						BinIndex = Index;
						return true;
					}
				}
				return false;
			}

			bool AllocateSmall(const FSimulationEvent& TraceEvent, int32 BinIndex)
			{
				FBinState& Bin = Bins[BinIndex];
				int32 SlotIndex = 0;
				const bool bUsedCache = Config.bThreadCachesEnabled && TakeCachedSlot(TraceEvent.ThreadId, BinIndex, SlotIndex);
				if (!bUsedCache) // TODO: Track cache hits
				{
					int32 PageIndex = 0;
					if (!TakePoolSlot(BinIndex, SlotIndex, PageIndex))
					{
						if (!CreatePoolPage(BinIndex, PageIndex) ||
							!TakePoolSlotFromPage(PageIndex, SlotIndex))
						{
							return false;
						}
					}
					if (Config.bThreadCachesEnabled && Config.ThreadCachePrefillLimit > 0)
					{
						if (!PrefillThreadCache(TraceEvent.ThreadId, BinIndex, SlotIndex))
						{
							return false;
						}
					}
				}

				const uint64 BinSize = Bin.Definition.SizeBytes;
				if (!Add(Bin.LiveAllocations, 1) ||
					!Add(Bin.TotalAllocations, 1) ||
					!Add(Bin.LiveRequestedBytes, TraceEvent.SizeBytes) ||
					!Add(Bin.LiveCapacityBytes, BinSize) ||
					!Add(Result.LiveAllocations, 1) ||
					!Add(Result.LiveRequestedBytes, TraceEvent.SizeBytes) ||
					!Add(Result.LiveCapacityBytes, BinSize))
				{
					return Fail(TEXT("metric_overflow"), TEXT("Allocation totals exceed the supported numeric range."));
				}

				Allocations.Add(
					TraceEvent.Address,
					FAllocationState{
						/*bLarge*/ false,
						BinIndex,
						SlotIndex,
						/*RequestedBytes*/ TraceEvent.SizeBytes,
						/*CapacityBytes*/ BinSize,
						/*BackendBytes*/ 0
					});
				Result.PeakLiveRequestedBytes = FMath::Max(Result.PeakLiveRequestedBytes, Result.LiveRequestedBytes);
				return true;
			}

			bool AllocateLarge(const FSimulationEvent& TraceEvent)
			{
				const uint32 Alignment = FMath::Max(TraceEvent.AlignmentBytes, Config.StandardAlignmentBytes);
				uint64 AlignedSize = 0;
				uint64 BackendBytes = 0; // The actual bytes allocated from the OS
				constexpr uint64 MIN_BIN_SIZE = 1;
				if (!AlignUp(FMath::Max(TraceEvent.SizeBytes, MIN_BIN_SIZE), Alignment, AlignedSize) ||
					!AlignUp(AlignedSize, Config.Environment.BinnedAllocationGranularityBytes, BackendBytes))
				{
					return Fail(TEXT("large_allocation_size_overflow"), TEXT("Large allocation size overflows the supported byte range."));
				}

				uint64 SyntheticAddress = 0;
				if (!ReserveSyntheticAddress(BackendBytes, SyntheticAddress))
				{
					return false;
				}
				// RecordMetadataAddress(SyntheticAddress); TODO: Use the new functions

				if (!Add(Result.LargeAllocations.LiveAllocations, 1) ||
					!Add(Result.LargeAllocations.TotalAllocations, 1) ||
					!Add(Result.LargeAllocations.LiveRequestedBytes, TraceEvent.SizeBytes) ||
					!Add(Result.LargeAllocations.LiveBackendBytes, BackendBytes) ||
					!Add(Result.Backend.LargeRequests, 1) ||
					!Add(Result.Backend.LargeRequestedBytes, BackendBytes) ||
					!Add(Result.LiveAllocations, 1) ||
					!Add(Result.LiveRequestedBytes, TraceEvent.SizeBytes) ||
					!Add(Result.LiveCapacityBytes, BackendBytes))
				{
					return Fail(TEXT("metric_overflow"), TEXT("Large-allocation totals exceed the supported numeric range."));
				}

				Allocations.Add(
					TraceEvent.Address,
					FAllocationState{
						/*bLarge*/ true,
						/*BinIndex*/ 0,
						/*SlotIndex*/ 0,
						/*RequestBytes*/ TraceEvent.SizeBytes,
						/*CapacityBytes*/ BackendBytes,
						BackendBytes
					});
				Result.PeakLiveRequestedBytes = FMath::Max(Result.PeakLiveRequestedBytes, Result.LiveRequestedBytes);
				return true;
			}

			bool ProcessFree(const FSimulationEvent& TraceEvent)
			{
				const FAllocationState* AllocationPtr = Allocations.Find(TraceEvent.Address);
				if (!AllocationPtr)
				{
					if (!Result.bComplete)
					{
						AddDiagnostic(
							FDiagnostic::ESeverity::Warning,
							TEXT("unmatched_free"),
							FString::Printf(TEXT("Free at sequence %llu has no matching allocation in the captured interval; its allocator placement is unknown."),
							TraceEvent.Sequence));
						return true;
					}
					return Fail(TEXT("unmatched_free"), TEXT("A complete-from-startup stream contains a free without a matching allocation."));
				}

				const FAllocationState Allocation = *AllocationPtr;
				if (Allocation.bLarge)
				{
					if (Result.LargeAllocations.LiveAllocations == 0 ||
						Result.LargeAllocations.LiveRequestedBytes < Allocation.RequestedBytes ||
						Result.LargeAllocations.LiveBackendBytes < Allocation.BackendBytes ||
						Result.LiveCapacityBytes < Allocation.BackendBytes ||
						Result.LiveAllocations == 0 ||
						Result.LiveRequestedBytes < Allocation.RequestedBytes)
					{
						return Fail(TEXT("large_free_invariant"), TEXT("Large-allocation accounting would underflow on free."));
					}
					Result.LargeAllocations.LiveAllocations--;
					Result.LargeAllocations.LiveRequestedBytes -= Allocation.RequestedBytes;
					Result.LargeAllocations.LiveBackendBytes -= Allocation.BackendBytes;
					Result.LiveCapacityBytes -= Allocation.BackendBytes;
					if (!Add(Result.Backend.LargeReleases, 1) ||
						!Add(Result.Backend.LargeReleasedBytes, Allocation.BackendBytes))
					{
						return Fail(TEXT("metric_overflow"), TEXT("Large backend-release totals exceed the supported range."));
					}
				}
				else
				{
					FBinState& Bin = Bins[Allocation.BinIndex];
					if (Bin.LiveAllocations == 0 ||
						Bin.LiveRequestedBytes < Allocation.RequestedBytes ||
						Bin.LiveCapacityBytes < Allocation.CapacityBytes ||
						Result.LiveCapacityBytes < Allocation.CapacityBytes ||
						Result.LiveAllocations == 0 ||
						Result.LiveRequestedBytes < Allocation.RequestedBytes)
					{
						return Fail(TEXT("small_free_invariant"), TEXT("Small-allocation accounting would underflow on free."));
					}
					Bin.LiveAllocations--;
					Bin.LiveRequestedBytes -= Allocation.RequestedBytes;
					Bin.LiveCapacityBytes -= Allocation.CapacityBytes;
					Result.LiveCapacityBytes -= Allocation.CapacityBytes;
					if (Config.bThreadCachesEnabled)
					{
						if (!FreeToThreadCache(TraceEvent.ThreadId, Allocation.BinIndex, Allocation.SlotIndex))
						{
							return false;
						}
					}
					else
					{
						if (!ReturnSlotsToPool({ Allocation.SlotIndex }))
						{
							return false;
						}
					}
				}

				Result.LiveAllocations--;
				Result.LiveRequestedBytes -= Allocation.RequestedBytes;
				Allocations.Remove(TraceEvent.Address);
				return true;
			}

			bool TakeCachedSlot(uint32 ThreadId, int32 BinIndex, int32& SlotIndex)
			{
				FThreadBinCache& Cache = GetThreadBinCache(ThreadId, BinIndex);
				if (Cache.Partial.IsEmpty())
				{
					if (!Cache.Full.IsEmpty())
					{
						Cache.Partial = MoveTemp(Cache.Full);
						Cache.Full.Reset();
					}
					else if (!Bins[BinIndex].SharedBundles.IsEmpty())
					{
						Cache.Partial = MoveTemp(Bins[BinIndex].SharedBundles.Last());
						Bins[BinIndex].SharedBundles.Pop(EAllowShrinking::No);
					}
				}
				if (Cache.Partial.IsEmpty())
				{
					return false;
				}
				SlotIndex = Cache.Partial.Last();
				Cache.Partial.Pop(EAllowShrinking::No);
				return true;
			}

			bool PrefillThreadCache(
				const uint32 ThreadId,
				const int32 BinIndex,
				int32& CurrentSlot)
			{
				const int32 PageIndex = Slots[CurrentSlot].PageIndex;
				for (uint32 Count = 0; Count < Config.ThreadCachePrefillLimit; ++Count)
				{
					if (Pages[PageIndex].FreeSlots.IsEmpty())
					{
						break;
					}
					if (!PushPartial(ThreadId, BinIndex, CurrentSlot))
					{
						break;
					}
					if (!TakePoolSlotFromPage(PageIndex, CurrentSlot))
					{
						return Fail(TEXT("pool_prefill_invariant"), TEXT("A pool page reported free slots but could not provide one."));
					}
				}
				return true;
			}

			bool PushPartial(uint32 ThreadId, int32 BinIndex, int32 SlotIndex)
			{
				FThreadBinCache& Cache = GetThreadBinCache(ThreadId, BinIndex);
				const uint64 Capacity = BundleCapacity(Config, Bins[BinIndex].Definition.SizeBytes);
				if (static_cast<uint64>(Cache.Partial.Num()) >= Capacity)
				{
					if (!Cache.Full.IsEmpty())
					{
						return false;
					}
					Cache.Full = MoveTemp(Cache.Partial);
					Cache.Partial.Reset();
				}
				Cache.Partial.Add(SlotIndex);
				return true;
			}

			bool FreeToThreadCache(uint32 ThreadId, int32 BinIndex, int32 SlotIndex)
			{
				FThreadBinCache& Cache = GetThreadBinCache(ThreadId, BinIndex);
				if (!Cache.Full.IsEmpty())
				{
					FBinState& Bin = Bins[BinIndex];
					if (static_cast<uint32>(Bin.SharedBundles.Num()) < Config.SharedRecyclerBundlesPerBin)
					{
						Bin.SharedBundles.Add(MoveTemp(Cache.Full));
						Cache.Full.Reset();
					}
					else
					{
						if (!ReturnSlotsToPool(Cache.Full))
						{
							return false;
						}
						Cache.Full.Reset();
					}
				}
				if (!PushPartial(ThreadId, BinIndex, SlotIndex))
				{
					if (!ReturnSlotsToPool({ SlotIndex }))
					{
						return false;
					}
					AddDiagnostic(FDiagnostic::ESeverity::Warning, TEXT("cache_push_fallback"),
						TEXT("A full local cache could not accept a freed slot; the slot was returned to its pool."));
				}
				return true;
			}

			bool TakePoolSlot(const int32 BinIndex, int32& SlotIndex, int32& PageIndex)
			{
				for (const int32 CandidatePage : Bins[BinIndex].Pages)
				{
					if (Pages[CandidatePage].bActive && !Pages[CandidatePage].FreeSlots.IsEmpty())
					{
						PageIndex = CandidatePage;
						return TakePoolSlotFromPage(PageIndex, SlotIndex);
					}
				}
				return false;
			}

			bool TakePoolSlotFromPage(const int32 PageIndex, int32& SlotIndex)
			{
				FPoolPage& Page = Pages[PageIndex];
				if (!Page.bActive || Page.FreeSlots.IsEmpty())
				{
					return false;
				}
				SlotIndex = Page.FreeSlots.Last();
				Page.FreeSlots.Pop(EAllowShrinking::No);
				++Page.TakenSlots;
				return true;
			}

			bool CreatePoolPage(const int32 BinIndex, int32& PageIndex) // TODO: Rename to BinPage, confirm if makes sense
			{
				const uint32 BinSize = Bins[BinIndex].Definition.SizeBytes;
				uint64 SlotCount = Config.Environment.BinnedPageSizeBytes / BinSize;
				const uint64 RequiredBytes = SlotCount * BinSize + Config.PoolHeaderSizeBytes;
				Bins[BinIndex].FirstBinIsPoolHeader = RequiredBytes > Config.Environment.BinnedPageSizeBytes;
				if (Bins[BinIndex].FirstBinIsPoolHeader)
				{
					// This code is risky if min value of BinSize is not 16, leaving as this for simplicity assuming two invariants:
					// - BinSize is a non-zero multiple of 16
					// - PoolHeaderSizeBytes is 16
					Bins[BinIndex].LeftoverPageSlack = Config.Environment.BinnedPageSizeBytes - (RequiredBytes - BinSize);
					--SlotCount;
				}
				else
				{
					Bins[BinIndex].LeftoverPageSlack = Config.Environment.BinnedPageSizeBytes - RequiredBytes;
				}
				
				if (SlotCount == 0)
				{
					return Fail(TEXT("invalid_pool_capacity"), TEXT("The configured bin and page geometry produces an invalid pool capacity."));
				}
				if (SlotCount > static_cast<uint64>(MAX_int32 - Slots.Num()) ||
					Pages.Num() == MAX_int32 ||
					Bins[BinIndex].Pages.Num() == MAX_int32)
				{
					return Fail(TEXT("pool_container_limit"), TEXT("The configured pool exceeds the simulation container limits."));
				}

				uint64 SyntheticAddress = 0;
				if (!ReserveSyntheticAddress(Config.Environment.BinnedPageSizeBytes, SyntheticAddress))
				{
					return false;
				}
				// RecordMetadataAddress(SyntheticAddress); // TODO: Use the new functions

				FPoolPage Page;
				Page.BackendBytes = Config.Environment.BinnedPageSizeBytes;
				Page.FreeSlots.Reserve(static_cast<int32>(SlotCount));
				PageIndex = Pages.Num();
				for (uint64 Index = 0; Index < SlotCount; ++Index)
				{
					Page.FreeSlots.Add(Slots.Num());
					Slots.Add(FSlot{ PageIndex });
				}
				Pages.Add(MoveTemp(Page));
				Bins[BinIndex].Pages.Add(PageIndex);
				if (!Add(Result.Backend.SmallPoolRequests, 1) ||
					!Add(Result.Backend.SmallPoolRequestedBytes, Config.Environment.BinnedPageSizeBytes))
				{
					return Fail(TEXT("metric_overflow"), TEXT("Small-pool backend-request totals exceed the supported range."));
				}
				return true;
			}

			bool ReturnSlotsToPool(const TArray<int32>& SlotIndices)
			{
				TMap<int32, TArray<int32>> ByPage;
				for (int32 SlotIndex : SlotIndices)
				{
					ByPage.FindOrAdd(Slots[SlotIndex].PageIndex).Add(SlotIndex);
				}
				for (const auto& PageSlots : ByPage)
				{
					FPoolPage& Page = Pages[PageSlots.Key];
					if (!Page.bActive || static_cast<uint64>(PageSlots.Value.Num()) > Page.TakenSlots)
					{
						AddDiagnostic(FDiagnostic::ESeverity::Error, TEXT("pool_return_invariant"),
							TEXT("A cache returned more slots than its active pool owns."));
						Result.bValid = false;
						return false;
					}
					Page.TakenSlots -= PageSlots.Value.Num();
					Page.FreeSlots.Append(PageSlots.Value);
					if (Page.TakenSlots == 0)
					{
						Page.bActive = false;
						Page.FreeSlots.Reset();
						if (!Add(Result.Backend.SmallPoolReleases, 1) ||
							!Add(Result.Backend.SmallPoolReleasedBytes, Page.BackendBytes))
						{
							return Fail(TEXT("metric_overflow"), TEXT("Small-pool backend-release totals exceed the supported range."));
						}
					}
				}
				return true;
			}

			FThreadBinCache& GetThreadBinCache(const uint32 ThreadId, const int32 BinIndex)
			{
				TArray<FThreadBinCache>& Caches = ThreadCaches.FindOrAdd(ThreadId);
				if (Caches.IsEmpty())
				{
					Caches.SetNum(Bins.Num());
				}
				return Caches[BinIndex];
			}

			bool ReserveSyntheticAddress(const uint64 AllocationBytes, uint64& Address) // This function mimics FPlatformMemory::BinnedAllocFromOS
			{
				if (AllocationBytes == 0 || AllocationBytes > AddressSpanBytes)
				{
					return Fail(TEXT("synthetic_address_exhausted"), TEXT("A modeled backend allocation does not fit in the configured address range."));
				}
				uint64 NextSyntheticAddressAligned = 0; // Aligned to a multiple of 64K
				if (!AlignUp(NextSyntheticAddress, Config.Environment.BinnedPageSizeBytes, NextSyntheticAddressAligned))
				{
					return Fail(TEXT("synthetic_address_overflow"), TEXT("Synthetic address alignment overflowed."));
				}
				
				// Does NextSyntheticAddress overflow the Environment.AddressSpaceLimit?
				if (NextSyntheticAddressAligned > Config.Environment.AddressSpaceLimit - AllocationBytes)
				{
					// Wrap around the Environment.AddressSpaceLimit
					NextSyntheticAddressAligned = Config.Environment.AddressSpaceStart;
					if (!AlignUp(NextSyntheticAddressAligned, Config.Environment.BinnedPageSizeBytes, NextSyntheticAddressAligned) ||
						NextSyntheticAddressAligned > Config.Environment.AddressSpaceLimit - AllocationBytes)
					{
						// Reconsider this, OS can commit to addresses bigger than AddressSpaceLimit which in this context is just the 
						// available physical memory in the system, leaving for now just to study the case where this happens
						return Fail(TEXT("synthetic_address_exhausted"), TEXT("No synthetic address range is available for the modeled backend allocation."));
					}
				}
				Address = NextSyntheticAddressAligned;
				NextSyntheticAddress = NextSyntheticAddressAligned + AllocationBytes;
				return true;
			}
			
			bool RecordMetadataUsage(const uint64 RecordedAddress)
			{
				if (RecordedAddress < Config.Environment.AddressSpaceStart)
				{
					return Fail(TEXT("invalid_address"), TEXT("Recorded address is below AddressSpaceStart."));
				}

				const uint64 RelativeAddress = RecordedAddress - Config.Environment.AddressSpaceStart;
				const FPointerMetadata UnpackedPointer = PointerMetadataUnpacker.FromPointer(RelativeAddress);
				TSet<FPointerMetadata, FPointerLocationKeyFuncs>* Bucket = BucketKeys.Find(UnpackedPointer.HashBucketIndex);

				// First time using this Bucket
				if (!Bucket)
				{
					if (!Add(Result.Metadata.PoolInfoArrayBytes, Config.Environment.BinnedPageSizeBytes) ||
						!Add(Result.Metadata.PoolInfoArrayCount, NumPoolsPerAddressPage))
					{
						return Fail(TEXT("metadata_overflow"), TEXT("Metadata requested exceed the range supported by the simulator."));
					}

					TSet<FPointerMetadata, FPointerLocationKeyFuncs>& NewBucket = BucketKeys.Add(UnpackedPointer.HashBucketIndex);
					NewBucket.Add(UnpackedPointer);
					return true;
				}

				// Existing bucket: check for location collisions
				if (Bucket->Contains(UnpackedPointer))
				{
					if (!RemainingExtraHashBuckets)
					{
						uint64 AddedBytes = 0;
						if (!Multiply(HashBucketRecordBytes, NumHashBucketsPerAddressPage, AddedBytes) ||
							!Add(Result.Metadata.HashBucketBytes, AddedBytes))
						{
							return Fail(TEXT("hash_table_grow_by_collision_failed"), TEXT("hash-table failed after collision because of the new size overflows the supported byte range."));
						}
						RemainingExtraHashBuckets = NumHashBucketsPerAddressPage;
					}
					--RemainingExtraHashBuckets;
				}
				else
				{
					Bucket->Add(UnpackedPointer);
				}

				return true;
			}
			
			bool ReleaseMetadataUsage(const uint64 RecordedAddress)
			{
				if (RecordedAddress < Config.Environment.AddressSpaceStart)
				{
					return Fail(TEXT("invalid_address"), TEXT("Recorded address is below AddressSpaceStart."));
				}

				const uint64 RelativeAddress = RecordedAddress - Config.Environment.AddressSpaceStart;
				const FPointerMetadata UnpackedPointer = PointerMetadataUnpacker.FromPointer(RelativeAddress);

				if (TSet<FPointerMetadata, FPointerLocationKeyFuncs>* Bucket = BucketKeys.Find(UnpackedPointer.HashBucketIndex))
				{
					Bucket->Remove(UnpackedPointer);
				}
				
				return true;
			}
			
			bool BuildSummaries()
			{
				const uint64 BucketEntriesPerChunk = std::max<uint64>(
					1, Config.Environment.BinnedAllocationGranularityBytes / HashBucketRecordBytes);
				const uint64 CollisionChunks = (AdditionalHashBucketEntries + BucketEntriesPerChunk - 1) / BucketEntriesPerChunk;

				for (int32 Index = 0; Index < Bins.Num(); ++Index)
				{
					const FBinState& Bin = Bins[Index];
					FBinMetrics Metrics;
					Metrics.BinSizeBytes = Bin.Definition.SizeBytes;
					Metrics.LiveAllocations = Bin.LiveAllocations;
					Metrics.TotalAllocations = Bin.TotalAllocations;
					Metrics.LiveRequestedBytes = Bin.LiveRequestedBytes;
					Metrics.LiveSlotCapacityBytes = Bin.LiveCapacityBytes;
					Metrics.InternalWasteBytes = Bin.LiveCapacityBytes - Bin.LiveRequestedBytes;
					for (const auto& ThreadCache : ThreadCaches)
					{
						Metrics.ThreadCacheFreeSlots += ThreadCache.Value[Index].Partial.Num();
						Metrics.ThreadCacheFreeSlots += ThreadCache.Value[Index].Full.Num();
					}
					for (const TArray<int32>& Bundle : Bin.SharedBundles)
					{
						Metrics.SharedRecyclerFreeSlots += Bundle.Num();
					}
					for (int32 PageIndex : Bin.Pages)
					{
						const FPoolPage& Page = Pages[PageIndex];
						if (Page.bActive)
						{
							++Metrics.PoolPageCount;
							Metrics.PoolFreeSlots += Page.FreeSlots.Num();
						}
					}
					if (!Add(Metrics.TotalUnusedSlots, Metrics.ThreadCacheFreeSlots) ||
						!Add(Metrics.TotalUnusedSlots, Metrics.SharedRecyclerFreeSlots) ||
						!Add(Metrics.TotalUnusedSlots, Metrics.PoolFreeSlots) ||
						!Multiply(Metrics.TotalUnusedSlots, Metrics.BinSizeBytes, Metrics.TotalUnusedBinCapacityBytes) ||
						!Add(Metrics.TotalPoolSlotCapacityBytes, Metrics.LiveSlotCapacityBytes) ||
						!Add(Metrics.TotalPoolSlotCapacityBytes, Metrics.TotalUnusedBinCapacityBytes) ||
						!Multiply(Metrics.PoolPageCount, Config.Environment.BinnedPageSizeBytes, Metrics.PoolReservedBytes))
					{
						return Fail(TEXT("pool_capacity_overflow"), TEXT("Modeled pool capacity or unused-bin totals exceed the supported byte range."));
					}
					if (Metrics.TotalPoolSlotCapacityBytes > Metrics.PoolReservedBytes)
					{
						return Fail(TEXT("pool_accounting_invariant"), TEXT("Reported slot capacity exceeds the reserved pool-page bytes."));
					}
					Metrics.PoolPageSlackBytes = Metrics.PoolReservedBytes - Metrics.TotalPoolSlotCapacityBytes;
					Result.Bins.Add(Metrics);
				}
				
				if (!Add(Result.Metadata.HashBucketBytes, Result.Metadata.PoolInfoArrayBytes))
				{
					return Fail(TEXT("metadata_size_overflow"), TEXT("Total modeled metadata exceeds the supported byte range."));
				}
				return true;
			}

			bool Fail(const FString& Code, const FString& Message)
			{
				AddDiagnostic(FDiagnostic::ESeverity::Error, Code, Message);
				Result.bValid = false;
				return false;
			}

			void AddDiagnostic(FDiagnostic::ESeverity Level, FString Code, FString Message)
			{
				Result.Diagnostics.Add(FDiagnostic{ Level, MoveTemp(Code), MoveTemp(Message) });
			}

			static bool Add(uint64& Value, uint64 Increment)
			{
				if (Value > MAX_uint64 - Increment)
				{
					return false;
				}
				Value += Increment;
				return true;
			}

			static bool Multiply(uint64 Left, uint64 Right, uint64& Result)
			{
				if (Right != 0 && Left > MAX_uint64 / Right)
				{
					return false;
				}
				Result = Left * Right;
				return true;
			}

			const FConfiguration& Config;
			const FReplayInput& Input;
			FReplayResult Result;
			TArray<FBinState> Bins;
			TArray<FSlot> Slots;
			TArray<FPoolPage> Pages;
			TMap<uint32, TArray<FThreadBinCache>> ThreadCaches;
			TMap<uint64, FAllocationState> Allocations;

			// Metadata related
			TMap</*BucketIndex*/ uint64, TSet<FPointerMetadata, FPointerLocationKeyFuncs>> BucketKeys;
			uint64 PoolInfoRecordBytes = 0;
			uint64 HashBucketRecordBytes = 0;
			uint64 NumPoolsPerAddressPage = 0;
			uint64 NumHashBucketsPerAddressPage = 0;
			uint64 RemainingExtraHashBuckets = 0; // Only relevant when collisions
			uint64 MaxHashBuckets = 0;
			FPointerMetadataUnpacker PointerMetadataUnpacker;
			
			uint64 AdditionalHashBucketEntries = 0;
			uint64 NextSyntheticAddress = 0;
			uint64 AddressSpanBytes = 0;
		};
	}

	FSimulationEvent FSimulationEvent::Allocation(
		const uint64 Sequence,
		const double TimeSeconds,
		const uint32 ThreadId,
		const uint64 Address,
		const uint64 SizeBytes,
		const uint32 AlignmentBytes)
	{
		return FSimulationEvent{ ESimulationEventKind::Allocate, Sequence, TimeSeconds, ThreadId, Address, SizeBytes, AlignmentBytes };
	}

	FSimulationEvent FSimulationEvent::Free(
		const uint64 Sequence,
		const double TimeSeconds,
		const uint32 ThreadId,
		const uint64 Address)
	{
		return FSimulationEvent{ ESimulationEventKind::Free, Sequence, TimeSeconds, ThreadId, Address, 0, 0 };
	}

	FSystemEnvironment FSystemEnvironment::WindowsX64(
		const uint64 TotalPhysicalMemoryBytes,
		const uint32 OsPageSizeBytes,
		const uint32 BinnedPageSizeBytes,
		const uint32 BinnedAllocationGranularityBytes,
		const uint32 OsAllocationGranularityBytes)
	{
		uint64 AddressSpaceLimit = 0;
		if (!RoundUpPowerOfTwo(TotalPhysicalMemoryBytes, AddressSpaceLimit))
		{
			AddressSpaceLimit = 0;
		}
		return FSystemEnvironment{
			TEXT("WindowsX64"),
			TotalPhysicalMemoryBytes,
			0,
			AddressSpaceLimit,
			OsPageSizeBytes,
			BinnedPageSizeBytes,
			BinnedAllocationGranularityBytes,
			OsAllocationGranularityBytes,
			8
		};
	}

	FConfiguration FConfiguration::Standard(FSystemEnvironment Environment)
	{
		const uint32 Sizes[] = {
			16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208,
			256, 288, 320, 384, 448, 512, 560, 624, 720, 816, 912, 1008,
			1168, 1392, 1520, 1680, 1872, 2032, 2256, 2608, 2976, 3264,
			3632, 4080, 4368, 4672, 5040, 5456, 5952, 6544, 7280, 8176,
			9360, 10912, 13104, 16368, 21840, 32752
		};
		FConfiguration Config;
		Config.Environment = MoveTemp(Environment);
		Config.Bins.Reserve(UE_ARRAY_COUNT(Sizes));
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Sizes); ++Index)
		{
			const bool bDisabledWhenAggressive = Index >= UE_ARRAY_COUNT(Sizes) - 3; // 16368, 21840, 32752 are disabled by default when AGGRESSIVE_MEMORY_SAVING is on
			Config.Bins.Add(FBinDefinition{ Sizes[Index], bDisabledWhenAggressive });
		}
		return Config;
	}

	FReplayResult Replay(const FConfiguration& InConfiguration, const FReplayInput& Input)
	{
		return FSimulator(InConfiguration, Input).Run();
	}
}
