#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Insights/IUnrealInsightsModule.h"
#include "MallocBinnedSimulation/Simulation.h"
#include "Modules/ModuleManager.h"
#include "Trace/MallocBinnedTraceReplay.h"
#include "ViewModels/MallocBinnedInsightsViewModel.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMallocBinnedInsightsProfileTest,
	"MallocBinnedInsights.Profiles.Editing",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FMallocBinnedInsightsProfileTest::RunTest(const FString& Parameters)
{
	using namespace UE::Insights::MemoryProfiler::MallocBinned;

	FInsightsViewModel Model;
	const TSharedPtr<FAllocatorProfile> Default = Model.GetProfile();
	FText Error;
	bool bFoundUnavailable = false;
	bool bHasAvailable = false;
	bool bHasUnavailable = false;
	uint32 PreviousAvailableSize = 0;
	uint32 PreviousUnavailableSize = 0;
	for (const FBinSample& Bin : Model.GetModel().Bins)
	{
		if (Bin.bHasSampleData)
		{
			bHasAvailable = true;
			TestFalse(TEXT("Available sample bins precede unavailable bins"), bFoundUnavailable);
			if (!Bin.bLargeAllocations)
			{
				TestTrue(TEXT("Available bins retain size order"), Bin.BinSize > PreviousAvailableSize);
				PreviousAvailableSize = Bin.BinSize;
			}
		}
		else
		{
			bFoundUnavailable = true;
			bHasUnavailable = true;
			if (!Bin.bLargeAllocations)
			{
				TestTrue(TEXT("Unavailable bins retain size order"), Bin.BinSize > PreviousUnavailableSize);
				PreviousUnavailableSize = Bin.BinSize;
			}
		}
	}
	TestTrue(TEXT("Default profile has sample data"), bHasAvailable);
	TestTrue(TEXT("Default profile has unavailable sample data"), bHasUnavailable);
	const int32 UnavailableIndex = Model.GetModel().Bins.IndexOfByPredicate(
		[](const FBinSample& Bin) { return !Bin.bHasSampleData; });
	if (UnavailableIndex != INDEX_NONE)
	{
		Model.SelectBin(UnavailableIndex);
		TestFalse(TEXT("Selecting a reordered bin retains its data"), Model.GetSelectedBin().bHasSampleData);
	}
	TestTrue(TEXT("Default profile is read-only"), Default->bReadOnly);
	TestFalse(TEXT("Default profile rejects edits"), Model.AddBin(224, Error));
	TestFalse(TEXT("Default profile rejects setting edits"), Model.SetOtherSettings(512, 0, Error));
	TestFalse(TEXT("Duplicate profile names are rejected"), Model.CreateProfile(TEXT(" default mb2 "), Error));
	TestTrue(TEXT("Create an editable copy"), Model.CreateProfile(TEXT("Custom"), Error));
	const TSharedPtr<FAllocatorProfile> Custom = Model.GetProfile();
	TestFalse(TEXT("Alignment must be a power of two"), Model.SetOtherSettings(48, 0, Error));
	TestFalse(TEXT("Alignment cannot be below the standard alignment"), Model.SetOtherSettings(8, 0, Error));
	TestFalse(TEXT("Prefill must fit in an int32"), Model.SetOtherSettings(512, MAX_uint32, Error));
	TestEqual(TEXT("Invalid settings do not change alignment"), Custom->MaxSmallPoolAlignment, 256u);
	TestEqual(TEXT("Invalid settings do not change prefill"), Custom->ThreadCachePrefillLimit, 32u);
	TestTrue(TEXT("Set custom settings, including zero prefill"), Model.SetOtherSettings(512, 0, Error));
	TestTrue(TEXT("Copy settings into a new profile"), Model.CreateProfile(TEXT("Copy"), Error));
	TestEqual(TEXT("Copied alignment"), Model.GetProfile()->MaxSmallPoolAlignment, 512u);
	TestEqual(TEXT("Copied prefill"), Model.GetProfile()->ThreadCachePrefillLimit, 0u);
	TestTrue(TEXT("Change copied settings independently"), Model.SetOtherSettings(16, 64, Error));
	Model.SelectProfile(Custom);
	TestEqual(TEXT("Original custom alignment remains unchanged"), Custom->MaxSmallPoolAlignment, 512u);
	TestEqual(TEXT("Original custom prefill remains unchanged"), Custom->ThreadCachePrefillLimit, 0u);
	TestFalse(TEXT("Duplicate bins are rejected"), Model.AddBin(16, Error));
	TestFalse(TEXT("Unaligned bins are rejected"), Model.AddBin(17, Error));
	TestTrue(TEXT("Add a new bin"), Model.AddBin(224, Error));
	TestTrue(TEXT("Added bin is present"), Model.GetProfile()->Bins.ContainsByPredicate([](const FProfileBin& Bin) { return Bin.Size == 224; }));
	Model.SetBinDisabledWhenAggressive(224, true);
	Model.SetAggressive(true);
	TestFalse(TEXT("Aggressive mode excludes marked bins"), Model.GetModel().Bins.ContainsByPredicate([](const FBinSample& Bin) { return Bin.BinSize == 224; }));
	Model.SetAggressive(false);
	TestTrue(TEXT("Disabling aggressive mode restores bins"), Model.GetModel().Bins.ContainsByPredicate([](const FBinSample& Bin) { return Bin.BinSize == 224; }));
	Model.RemoveBin(224);
	TestFalse(TEXT("Removing a bin updates the profile"), Model.GetProfile()->Bins.ContainsByPredicate([](const FProfileBin& Bin) { return Bin.Size == 224; }));
	Model.SelectProfile(Default);
	TestFalse(TEXT("Default bins remain unchanged"), Default->Bins.ContainsByPredicate([](const FProfileBin& Bin) { return Bin.Size == 224; }));
	TestFalse(TEXT("Default aggressive setting remains unchanged"), Default->bAggressive);
	TestEqual(TEXT("Default alignment remains unchanged"), Default->MaxSmallPoolAlignment, 256u);
	TestEqual(TEXT("Default prefill remains unchanged"), Default->ThreadCachePrefillLimit, 32u);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMallocBinnedInsightsSimulationModuleTest,
	"MallocBinnedInsights.Simulation.ModuleIntegration",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FMallocBinnedInsightsSimulationModuleTest::RunTest(const FString& Parameters)
{
	using namespace MallocBinnedSimulation::V5_9_1;

	FConfiguration Config = FConfiguration::Standard(FSystemEnvironment::WindowsX64(16ull * GiB));
	FReplayInput Input;
	Input.bCompleteFromAllocatorStartup = true;
	Input.Events.Add(FSimulationEvent::Allocation(/*Sequence*/ 1, /*TimeSeconds*/ 0.0, /*ThreadId*/ 1,
		/*Address*/ 0x1000, /*SizeBytes*/ 8, /*AlignmentBytes*/ 8));
	const FReplayResult Result = Replay(Config, Input);
	TestTrue(TEXT("Insights can call the simulation module"), Result.bValid);
	TestEqual(TEXT("Simulation reports the requested bytes"), Result.LiveRequestedBytes, uint64(8));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMallocBinnedInsightsTraceEventsTest,
	"MallocBinnedInsights.Simulation.TraceEvents",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FMallocBinnedInsightsTraceEventsTest::RunTest(const FString& Parameters)
{
	using namespace UE::Insights::MemoryProfiler::MallocBinned;
	using namespace MallocBinnedSimulation::V5_9_1;

	FReplayInput Input;
	FText Error;
	const FTraceAllocationRecord Freed{ 3, 5, 0.1, 0.3, 11, 22, 0x1000, 9, 8 };
	const FTraceAllocationRecord Live{ 1, MAX_uint32, 0.0, 0.0, 33, 0, 0x2000, 17, 8 };
	TestTrue(TEXT("Freed allocation is converted"), AppendTraceAllocation(Freed, Input, Error));
	TestTrue(TEXT("Live allocation is converted"), AppendTraceAllocation(Live, Input, Error));
	TestTrue(TEXT("Provider indexes establish event order"), SortTraceEvents(Input, Error));
	TestEqual(TEXT("One free and two allocations"), Input.Events.Num(), 3);
	if (Input.Events.Num() == 3)
	{
		TestEqual(TEXT("First event uses its provider index"), Input.Events[0].Sequence, uint64(1));
		TestEqual(TEXT("Freed allocation retains its address"), Input.Events[1].Address, uint64(0x1000));
		TestTrue(TEXT("Last event is the free"), Input.Events[2].Kind == ESimulationEventKind::Free);
		TestEqual(TEXT("Free retains the freeing thread"), Input.Events[2].ThreadId, 22u);
	}

	FAllocatorProfile Profile;
	Profile.Bins = {{16, false}, {24, false}, {32, true}};
	Profile.bAggressive = true;
	Profile.MaxSmallPoolAlignment = 32;
	Profile.ThreadCachePrefillLimit = 0;
	const FConfiguration Config = MakeTraceConfiguration(Profile, 16);
	const FReplayResult Result = Replay(Config, Input);
	TestTrue(TEXT("Converted events replay"), Result.bValid);
	TestFalse(TEXT("Trace completeness is not assumed"), Result.bComplete);
	TestEqual(TEXT("Only the live allocation remains"), Result.LiveRequestedBytes, uint64(17));
	TestEqual(TEXT("The profile controls aggressive bin selection"), Result.Bins.Num(), 2);
	if (Result.Bins.Num() == 2)
	{
		TestEqual(TEXT("The selected profile controls allocation placement"), Result.Bins[1].BinSizeBytes, 24u);
		TestEqual(TEXT("The live allocation uses the custom bin"), Result.Bins[1].LiveAllocations, uint64(1));
	}

	FReplayInput Duplicate;
	TestTrue(TEXT("First duplicate record is accepted"), AppendTraceAllocation(Live, Duplicate, Error));
	TestTrue(TEXT("Second duplicate record is accepted"), AppendTraceAllocation(Live, Duplicate, Error));
	TestFalse(TEXT("Duplicate event indexes are rejected"), SortTraceEvents(Duplicate, Error));
	FReplayInput Invalid;
	const FTraceAllocationRecord Reversed{ 5, 3, 0.1, 0.3, 11, 22, 0x3000, 9, 8 };
	TestFalse(TEXT("Free before allocation is rejected"), AppendTraceAllocation(Reversed, Invalid, Error));

	FReplayInput MissingAllocation;
	const FTraceAllocationRecord Placeholder{ 7, 8, 0.4, 0.4, 44, 44, 0x4000, 0, 0 };
	TestTrue(TEXT("Provider placeholder is converted"), AppendTraceAllocation(Placeholder, MissingAllocation, Error));
	TestEqual(TEXT("Placeholder contributes only a free"), MissingAllocation.Events.Num(), 1);
	if (MissingAllocation.Events.Num() == 1)
	{
		TestTrue(TEXT("Placeholder retains the free"), MissingAllocation.Events[0].Kind == ESimulationEventKind::Free);
		TestEqual(TEXT("Placeholder retains the free sequence"), MissingAllocation.Events[0].Sequence, uint64(8));
	}
	const FReplayResult MissingResult = Replay(Config, MissingAllocation);
	TestTrue(TEXT("Missing allocation can be replayed as incomplete input"), MissingResult.bValid);
	TestTrue(TEXT("Missing allocation is reported"), MissingResult.Diagnostics.ContainsByPredicate(
		[](const FDiagnostic& Diagnostic) { return Diagnostic.Code == TEXT("unmatched_free"); }));
	FReplayInput UnknownAlignment;
	const FTraceAllocationRecord Unknown{ 9, MAX_uint32, 0.5, 0.0, 44, 0, 0x5000, 16, 0 };
	TestFalse(TEXT("Unknown alignment is not invented"), AppendTraceAllocation(Unknown, UnknownAlignment, Error));
	TestTrue(TEXT("Invalid record adds no events"), UnknownAlignment.Events.IsEmpty());
	const FTraceAllocationRecord LivePlaceholder{ 10, MAX_uint32, 0.6, 0.0, 44, 0, 0x6000, 0, 0 };
	TestTrue(TEXT("A live provider placeholder is accepted"),
		AppendTraceAllocation(LivePlaceholder, UnknownAlignment, Error));
	TestTrue(TEXT("A live placeholder does not invent an allocation"), UnknownAlignment.Events.IsEmpty());
	const FTraceAllocationRecord LongerPlaceholder{ 11, 20, 0.7, 0.8, 44, 55, 0x7000, 0, 0 };
	TestTrue(TEXT("A freed provider placeholder is accepted"),
		AppendTraceAllocation(LongerPlaceholder, UnknownAlignment, Error));
	TestEqual(TEXT("A freed placeholder preserves only its free"), UnknownAlignment.Events.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMallocBinnedInsightsActiveTraceTest,
	"MallocBinnedInsights.Simulation.ActiveTrace",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FMallocBinnedInsightsActiveTraceTest::RunTest(const FString& Parameters)
{
	if (!FParse::Param(FCommandLine::Get(), TEXT("MallocBinnedTestActiveTrace")))
	{
		AddInfo(TEXT("Skipped: use -MallocBinnedTestActiveTrace with a completed memory trace."));
		return true;
	}

	using namespace UE::Insights::MemoryProfiler::MallocBinned;
	IUnrealInsightsModule* Insights = FModuleManager::GetModulePtr<IUnrealInsightsModule>(TEXT("TraceInsights"));
	const TSharedPtr<const TraceServices::IAnalysisSession> Session = Insights ? Insights->GetAnalysisSession() : nullptr;
	if (!TestTrue(TEXT("An active trace is available"), Session.IsValid()))
	{
		return false;
	}

	FInsightsViewModel ViewModel;
	const FTraceReplayOutput Output = ReplayTrace(Session.ToSharedRef(), MakeTraceConfiguration(*ViewModel.GetProfile(), 16));
	if (!Output.bSuccess)
	{
		AddError(FString::Printf(TEXT("Active trace replay failed: %s"), *Output.Error.ToString()));
		return false;
	}
	TestTrue(TEXT("Allocation records were replayed"), Output.AllocationRecords > 0);
	TestTrue(TEXT("Replay events were produced"), Output.EventCount > 0);
	TestFalse(TEXT("Trace completeness is not assumed"), Output.Result.bComplete);
	return true;
}

#endif
