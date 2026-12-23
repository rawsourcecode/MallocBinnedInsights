#include "MallocBinnedSimulation/Simulation.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

using namespace MallocBinnedSimulation::V5_9_1;

namespace
{
	struct FSimulationTests
	{
		FAutomationTestBase& Test;

		void Check(bool bCondition, const TCHAR* Message)
		{
			Test.TestTrue(Message, bCondition);
		}

		FConfiguration MakeConfiguration()
		{
			FConfiguration Config = FConfiguration::Standard(FSystemEnvironment::WindowsX64(16ull * GiB));
			Config.Bins = {{16, false}, {32, false}};
			Config.ThreadCachePrefillLimit = 0;
			Config.CacheBundleCount = 4;
			Config.CacheBundleSizeBytes = 64;
			Config.SharedRecyclerBundlesPerBin = 1;
			return Config;
		}

		void TestBinAccountingAndReuse()
		{
			const FConfiguration Config = MakeConfiguration();
			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 7, /*Address*/ 0x1000, /*SizeBytes*/ 9, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 7, /*Address*/ 0x2000, /*SizeBytes*/ 17, /*AlignmentBytes*/ 8),
				FSimulationEvent::Free(/*Sequence*/ 3, /*TimeSeconds*/ 0.2, /*ThreadId*/ 7, /*Address*/ 0x1000),
				FSimulationEvent::Allocation(/*Sequence*/ 4, /*TimeSeconds*/ 0.3, /*ThreadId*/ 7, /*Address*/ 0x3000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8)
			};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("valid allocation/free stream replays"));
			Check(Result.Bins.Num() == 2, TEXT("configured bins are returned"));
			if (Result.Bins.Num() == 2)
			{
				Check(Result.Bins[0].LiveAllocations == 1, TEXT("first bin live count"));
				Check(Result.Bins[0].LiveRequestedBytes == 8, TEXT("first bin requested bytes"));
				Check(Result.Bins[0].LiveSlotCapacityBytes == 16, TEXT("first bin slot capacity"));
				Check(Result.Bins[0].InternalWasteBytes == 8, TEXT("first bin internal waste"));
				Check(Result.Bins[0].ThreadCacheFreeSlots == 0, TEXT("same-thread allocation reuses its cached slot"));
				Check(Result.Bins[1].LiveAllocations == 1, TEXT("second bin live count"));
				Check(Result.Bins[1].LiveRequestedBytes == 17, TEXT("second bin requested bytes"));
				Check(Result.Bins[1].LiveSlotCapacityBytes == 32, TEXT("second bin slot capacity"));
			}
			Check(Result.LiveAllocations == 2, TEXT("global live allocation count"));
			Check(Result.LiveRequestedBytes == 25, TEXT("global requested bytes"));
			Check(Result.LiveCapacityBytes == 48, TEXT("global live capacity"));
			Check(Result.bComplete, TEXT("complete input remains complete"));
		}

		void TestAlignmentPromotionAndAggressiveBins()
		{
			FConfiguration Config = FConfiguration::Standard(FSystemEnvironment::WindowsX64(8ull * GiB));
			Config.ThreadCachePrefillLimit = 0;
			Config.bAggressiveMemorySaving = true;

			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
					/*Address*/ 0x1000, /*SizeBytes*/ 33, /*AlignmentBytes*/ 32),
				FSimulationEvent::Allocation(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 1,
					/*Address*/ 0x2000, /*SizeBytes*/ 14000, /*AlignmentBytes*/ 16)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("aligned and large requests replay"));
			Check(Result.Bins.Num() == 48, TEXT("aggressive profile exposes 48 standard bins"));
			Check(Result.Bins.Last().BinSizeBytes == 13104, TEXT("aggressive configuration omits the final three bins"));
			bool bFoundPromotedBin = false;
			for (const FBinMetrics &Bin : Result.Bins)
			{
				if (Bin.BinSizeBytes == 64 && Bin.LiveAllocations == 1)
				{
					bFoundPromotedBin = true;
				}
			}
			Check(bFoundPromotedBin, TEXT("32-byte alignment promotes into a fitting bin"));
			Check(Result.LargeAllocations.LiveAllocations == 1, TEXT("request above the aggressive small-bin limit is large"));
		}

		void TestRuntimeBinTableChangesPlacement()
		{
			FConfiguration Original = MakeConfiguration();
			FConfiguration Edited = Original;
			Edited.Bins = {{16, false}, {24, false}, {32, false}};

			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
				/*Address*/ 0x1000, /*SizeBytes*/ 17, /*AlignmentBytes*/ 8)};

			const FReplayResult OriginalResult = Replay(Original, Input);
			const FReplayResult EditedResult = Replay(Edited, Input);
			Check(OriginalResult.bValid && EditedResult.bValid, TEXT("both runtime profile configurations replay"));
			if (!OriginalResult.Bins.IsEmpty() && EditedResult.Bins.Num() > 1)
			{
				Check(OriginalResult.Bins[1].BinSizeBytes == 32, TEXT("original profile places the request in its 32-byte bin"));
				Check(EditedResult.Bins[1].BinSizeBytes == 24, TEXT("edited profile changes placement on replay"));
			}
		}

		void TestCrossThreadFreeAndRecycler()
		{
			FConfiguration Config = MakeConfiguration();
			Config.ThreadCachePrefillLimit = 0;
			Config.CacheBundleCount = 1;
			Config.CacheBundleSizeBytes = 16;
			Config.SharedRecyclerBundlesPerBin = 2;

			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 11,
					/*Address*/ 0x1000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8),
				FSimulationEvent::Free(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 22,
					/*Address*/ 0x1000),
				FSimulationEvent::Allocation(/*Sequence*/ 3, /*TimeSeconds*/ 0.2, /*ThreadId*/ 22,
					/*Address*/ 0x2000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("cross-thread free replays"));
			if (!Result.Bins.IsEmpty())
			{
				Check(Result.Bins[0].LiveAllocations == 1, TEXT("cross-thread allocation remains live"));
				Check(Result.Bins[0].ThreadCacheFreeSlots == 0, TEXT("freed slot is reused by its freeing thread"));
			}
		}

		void TestPoolMissPrefillsThreadCache()
		{
			FConfiguration Config = MakeConfiguration();
			Config.ThreadCachePrefillLimit = 2;
			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 4,
				/*Address*/ 0x1000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("single pool miss replays"));
			if (!Result.Bins.IsEmpty())
			{
				Check(Result.Bins[0].ThreadCacheFreeSlots == 2, TEXT("prefill limit stores two extra slots in the local cache"));
				Check(Result.Bins[0].LiveAllocations == 1, TEXT("one slot remains assigned to the caller"));
			}
		}

		void TestPoolPrefillAndSharedRecyclerAccounting()
		{
			FConfiguration Config = MakeConfiguration();
			Config.ThreadCachePrefillLimit = 2;
			Config.CacheBundleCount = 1;
			Config.CacheBundleSizeBytes = 16;
			Config.SharedRecyclerBundlesPerBin = 1;

			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
					/*Address*/ 0x1000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 2,
					/*Address*/ 0x2000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 3, /*TimeSeconds*/ 0.2, /*ThreadId*/ 3,
					/*Address*/ 0x3000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8),
				FSimulationEvent::Free(/*Sequence*/ 4, /*TimeSeconds*/ 0.3, /*ThreadId*/ 99,
					/*Address*/ 0x1000),
				FSimulationEvent::Free(/*Sequence*/ 5, /*TimeSeconds*/ 0.4, /*ThreadId*/ 99,
					/*Address*/ 0x2000),
				FSimulationEvent::Free(/*Sequence*/ 6, /*TimeSeconds*/ 0.5, /*ThreadId*/ 99,
					/*Address*/ 0x3000)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("pool prefill and shared-recycler stream replays"));
			if (!Result.Bins.IsEmpty())
			{
				Check(Result.Bins[0].ThreadCacheFreeSlots == 8, TEXT("prefill and free events retain the expected local-cache slots"));
				Check(Result.Bins[0].SharedRecyclerFreeSlots == 1, TEXT("full local bundle transfers into the shared recycler"));
				Check(Result.Bins[0].PoolPageCount == 1, TEXT("free slots held in caches keep their pool page reserved"));
			}
		}

		void TestCacheReturnsSlotsFromMultiplePages()
		{
			FConfiguration Config = MakeConfiguration();
			Config.Bins = {{32768, false}};
			Config.CacheBundleCount = 2;
			Config.CacheBundleSizeBytes = 65536;
			Config.SharedRecyclerBundlesPerBin = 0;

			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
					/*Address*/ 0x1000, /*SizeBytes*/ 32768, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 1,
					/*Address*/ 0x2000, /*SizeBytes*/ 32768, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 3, /*TimeSeconds*/ 0.2, /*ThreadId*/ 1,
					/*Address*/ 0x3000, /*SizeBytes*/ 32768, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 4, /*TimeSeconds*/ 0.3, /*ThreadId*/ 1,
					/*Address*/ 0x4000, /*SizeBytes*/ 32768, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 5, /*TimeSeconds*/ 0.4, /*ThreadId*/ 1,
					/*Address*/ 0x5000, /*SizeBytes*/ 32768, /*AlignmentBytes*/ 8),
				FSimulationEvent::Free(/*Sequence*/ 6, /*TimeSeconds*/ 0.5, /*ThreadId*/ 1,
					/*Address*/ 0x1000),
				FSimulationEvent::Free(/*Sequence*/ 7, /*TimeSeconds*/ 0.6, /*ThreadId*/ 1,
					/*Address*/ 0x2000),
				FSimulationEvent::Free(/*Sequence*/ 8, /*TimeSeconds*/ 0.7, /*ThreadId*/ 1,
					/*Address*/ 0x3000),
				FSimulationEvent::Free(/*Sequence*/ 9, /*TimeSeconds*/ 0.8, /*ThreadId*/ 1,
					/*Address*/ 0x4000),
				FSimulationEvent::Free(/*Sequence*/ 10, /*TimeSeconds*/ 0.9, /*ThreadId*/ 1,
					/*Address*/ 0x5000)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("returning a bundle spanning pool pages replays"));
			Check(Result.Backend.SmallPoolRequests == 5, TEXT("each allocation creates its own pool page"));
			Check(Result.Backend.SmallPoolReleases == 2, TEXT("returned bundle releases both of its pool pages"));
		}

		void TestLargeBackendRequestAccounting()
		{
			FConfiguration Config = MakeConfiguration();
			Config.bThreadCachesEnabled = false;
			Config.ThreadCachePrefillLimit = 0;
			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 3,
					/*Address*/ 0xA000, /*SizeBytes*/ 70000, /*AlignmentBytes*/ 16),
				FSimulationEvent::Free(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 3,
					/*Address*/ 0xA000)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("large allocation request replays"));
			Check(Result.LargeAllocations.TotalAllocations == 1, TEXT("large allocation is categorized separately"));
			Check(Result.Backend.LargeRequests == 1, TEXT("large allocation creates one abstract backend request"));
			Check(Result.Backend.LargeRequestedBytes == 73728, TEXT("large backend bytes use the configured allocation granularity"));
			Check(Result.Backend.LargeReleases == 1, TEXT("large free releases the abstract backend allocation"));
			Check(!Result.bOsSystemCallsSimulated, TEXT("backend request metrics are not reported as OS syscalls"));
		}

		void TestUnknownFreeIsExplicit()
		{
			FConfiguration Config = MakeConfiguration();
			FReplayInput Input;
			Input.Events = {FSimulationEvent::Free(/*Sequence*/ MAX_uint64, /*TimeSeconds*/ 0.0,
				/*ThreadId*/ 1, /*Address*/ 0xBAD)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("incomplete traces remain reportable"));
			Check(!Result.bComplete, TEXT("unknown initial allocation makes replay incomplete"));
			bool bFoundUnmatchedFree = false;
			for (const FDiagnostic& Item : Result.Diagnostics)
			{
				if (Item.Code == TEXT("unmatched_free"))
				{
					bFoundUnmatchedFree = true;
					Check(Item.Level == FDiagnostic::ESeverity::Warning, TEXT("unknown free is reported as a warning for partial input"));
					Check(Item.Message == TEXT("Free at sequence 18446744073709551615 has no matching allocation in the captured interval; its allocator placement is unknown."),
						TEXT("unmatched free diagnostic preserves the full 64-bit sequence"));
				}
			}
			Check(bFoundUnmatchedFree, TEXT("unknown free produces its diagnostic"));

			Input.bCompleteFromAllocatorStartup = true;
			const FReplayResult CompleteResult = Replay(Config, Input);
			Check(!CompleteResult.bValid, TEXT("unknown free invalidates a supposedly complete stream"));
		}

		void TestRepeatedMetadataKeys()
		{
			const FConfiguration Config = MakeConfiguration();
			FReplayInput Input;
			Input.bCompleteFromAllocatorStartup = true;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
					/*Address*/ 0x1000, /*SizeBytes*/ 64ull * 1024 * 1024, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 1,
					/*Address*/ 0x2000, /*SizeBytes*/ 64ull * 1024 * 1024, /*AlignmentBytes*/ 8),
				FSimulationEvent::Allocation(/*Sequence*/ 3, /*TimeSeconds*/ 0.2, /*ThreadId*/ 1,
					/*Address*/ 0x3000, /*SizeBytes*/ 64ull * 1024 * 1024, /*AlignmentBytes*/ 8)};

			const FReplayResult Result = Replay(Config, Input);
			Check(Result.bValid, TEXT("metadata addresses across hash keys replay"));
			Check(Result.Metadata.PoolInfoArrayCount == 2, TEXT("repeated metadata keys do not create duplicate pool-info arrays"));
		}

		void TestEnvironmentChangesMetadataEstimate()
		{
			FConfiguration Small = MakeConfiguration();
			Small.Environment.TotalPhysicalMemoryBytes = 8ull * GiB;
			Small.Environment.AddressSpaceLimit = 8ull * GiB;
			FConfiguration Large = Small;
			Large.Environment.TotalPhysicalMemoryBytes = 512ull * GiB;
			Large.Environment.AddressSpaceLimit = 512ull * GiB;

			const FReplayResult SmallResult = Replay(Small, FReplayInput{});
			const FReplayResult LargeResult = Replay(Large, FReplayInput{});
			Check(SmallResult.bValid && LargeResult.bValid, TEXT("valid system environments replay"));
			Check(LargeResult.Metadata.InitialHashTableBytes > SmallResult.Metadata.InitialHashTableBytes,
				  TEXT("larger address range increases the modeled hash table size"));
			Check(SmallResult.Metadata.bUsesSyntheticAddressPlacement, TEXT("metadata estimate discloses synthetic addresses"));
		}

		void TestPowerOfTwoBoundaries()
		{
			const uint64 HighestPowerOfTwo = uint64(1) << 63;
			Check(FSystemEnvironment::WindowsX64(0).AddressSpaceLimit == 0, TEXT("zero memory rounds to zero"));
			Check(FSystemEnvironment::WindowsX64(1).AddressSpaceLimit == 1, TEXT("one rounds to one"));
			Check(FSystemEnvironment::WindowsX64(3).AddressSpaceLimit == 4, TEXT("non-power-of-two memory rounds up"));
			Check(FSystemEnvironment::WindowsX64(HighestPowerOfTwo).AddressSpaceLimit == HighestPowerOfTwo,
				TEXT("highest representable power of two rounds without overflow"));
			Check(FSystemEnvironment::WindowsX64(HighestPowerOfTwo + 1).AddressSpaceLimit == 0,
				TEXT("memory above the highest power of two is rejected"));
			Check(FSystemEnvironment::WindowsX64(MAX_uint64).AddressSpaceLimit == 0,
				TEXT("maximum memory value is rejected"));

			FConfiguration Config = MakeConfiguration();
			Config.Environment.AddressSpaceLimit = HighestPowerOfTwo;
			Check(Replay(Config, FReplayInput{}).bValid, TEXT("highest power-of-two address span is accepted"));
			Config.Environment.AddressSpaceLimit = HighestPowerOfTwo + 1;
			const FReplayResult OverflowResult = Replay(Config, FReplayInput{});
			Check(!OverflowResult.bValid && !OverflowResult.Diagnostics.IsEmpty() &&
				OverflowResult.Diagnostics.Last().Code == TEXT("address_span_overflow"),
				TEXT("address spans exceeding the highest power of two report overflow"));

			Config = MakeConfiguration();
			Config.StandardAlignmentBytes = 0;
			Check(!Replay(Config, FReplayInput{}).bValid, TEXT("zero standard alignment is rejected"));

			Config = MakeConfiguration();
			FReplayInput Input;
			Input.Events = {FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
				/*Address*/ 0x1000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 0)};
			const FReplayResult InvalidAlignment = Replay(Config, Input);
			Check(!InvalidAlignment.bValid && !InvalidAlignment.Diagnostics.IsEmpty() &&
				InvalidAlignment.Diagnostics.Last().Code == TEXT("invalid_event_alignment"),
				TEXT("zero event alignment is rejected"));
		}

		void TestCheckedAlignmentBoundaries()
		{
			FConfiguration Config = MakeConfiguration();
			Config.Environment.BinnedAllocationGranularityBytes = 3;
			FReplayInput Input;
			Input.Events = {FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
				/*Address*/ 0x1000, /*SizeBytes*/ 70000, /*AlignmentBytes*/ 16)};
			const FReplayResult ArbitraryAlignment = Replay(Config, Input);
			Check(ArbitraryAlignment.bValid && ArbitraryAlignment.Backend.LargeRequestedBytes == 70002,
				TEXT("non-power-of-two granularity rounds to its next multiple"));

			Config = MakeConfiguration();
			Input.Events = {FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
				/*Address*/ 0x1000, /*SizeBytes*/ MAX_uint64, /*AlignmentBytes*/ 16)};
			const FReplayResult Overflow = Replay(Config, Input);
			Check(!Overflow.bValid && !Overflow.Diagnostics.IsEmpty() &&
				Overflow.Diagnostics.Last().Code == TEXT("large_allocation_size_overflow"),
				TEXT("alignment overflow is reported"));

			Config.Environment.BinnedAllocationGranularityBytes = 18;
			Input.Events = {FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
				/*Address*/ 0x1000, /*SizeBytes*/ MAX_uint64 - 15, /*AlignmentBytes*/ 16)};
			const FReplayResult AlreadyAligned = Replay(Config, Input);
			Check(!AlreadyAligned.bValid && !AlreadyAligned.Diagnostics.IsEmpty() &&
				AlreadyAligned.Diagnostics.Last().Code == TEXT("synthetic_address_exhausted"),
				TEXT("already aligned near-maximum size survives arbitrary alignment without intermediate overflow"));
		}

		void TestInvalidEventOrderIsRejected()
		{
			FConfiguration Config = MakeConfiguration();
			FReplayInput Input;
			Input.Events = {
				FSimulationEvent::Allocation(/*Sequence*/ 2, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
					/*Address*/ 0x1000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8),
				FSimulationEvent::Free(/*Sequence*/ 2, /*TimeSeconds*/ 0.1, /*ThreadId*/ 1,
					/*Address*/ 0x1000)};

			const FReplayResult Result = Replay(Config, Input);
			Check(!Result.bValid, TEXT("duplicate sequence numbers are rejected"));
			Check(!Result.Diagnostics.IsEmpty(), TEXT("invalid event order has a diagnostic"));
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMallocBinnedSimulationReplayTest,
	TEXT("MallocBinnedInsights.Simulation.Replay"),
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FMallocBinnedSimulationReplayTest::RunTest(const FString& Parameters)
{
	FSimulationTests Tests{ *this };
	Tests.TestBinAccountingAndReuse();
	Tests.TestAlignmentPromotionAndAggressiveBins();
	Tests.TestRuntimeBinTableChangesPlacement();
	Tests.TestCrossThreadFreeAndRecycler();
	Tests.TestPoolMissPrefillsThreadCache();
	Tests.TestPoolPrefillAndSharedRecyclerAccounting();
	Tests.TestCacheReturnsSlotsFromMultiplePages();
	Tests.TestLargeBackendRequestAccounting();
	Tests.TestUnknownFreeIsExplicit();
	Tests.TestRepeatedMetadataKeys();
	Tests.TestEnvironmentChangesMetadataEstimate();
	Tests.TestPowerOfTwoBoundaries();
	Tests.TestCheckedAlignmentBoundaries();
	Tests.TestInvalidEventOrderIsRejected();
	return true;
}

#endif
