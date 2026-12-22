#include "Misc/AutomationTest.h"
#include "MallocBinnedSimulation/Simulation.h"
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

	FConfiguration Config = FConfiguration::Standard(FSystemEnvironment::Windows(16ull * 1024 * 1024 * 1024));
	FReplayInput Input;
	Input.bCompleteFromAllocatorStartup = true;
	Input.Events.Add(FSimulationEvent::Allocation(1, 0.0, 1, 0x1000, 8, 8));
	const FReplayResult Result = Replay(Config, Input);
	TestTrue(TEXT("Insights can call the simulation module"), Result.bValid);
	TestEqual(TEXT("Simulation reports the requested bytes"), Result.LiveRequestedBytes, uint64(8));
	return true;
}

#endif
