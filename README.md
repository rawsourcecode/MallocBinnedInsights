# [WIP] MallocBinnedInsights
An exploratory Unreal Insights plugin for understanding MallocBinned2, with
future MallocBinned3 and MallocBinned4 models under consideration.

The Overview can replay allocation records from a completed memory trace and
display a modeled final snapshot. The rest of the Slate interface remains a
**sample-data prototype**. An initial UI-independent UE 5.9.1 simulation core
is available under `Source/MallocBinnedSimulation`; it models bin, cache, pool,
backend-request, and metadata estimates from ordered events and an explicit
configuration. This first-pass model is not validated for exact engine parity.
It does not simulate platform HAL behavior or OS system calls, and its metadata
estimate uses synthetic address placement.
The API uses Unreal containers and strings. Event arrays use `int32` indexing;
diagnostics use `TArray64` because their count can exceed the event count.
The model also limits total recorded pool slots (including released pages) to
`MAX_int32` and reports an error if another pool would exceed that limit.

Open a completed memory-allocation trace in Unreal Insights, then open the
MallocBinned2 Insights tab from the Insights Tools menu. In Overview, choose a
profile, enter the target physical memory in GiB (16 by default), and select
**Simulate active trace**. The replay assumes UE 5.9.1 MallocBinned2 on
Windows and uses the trace's platform page size; allocator, engine version,
platform, and capture completeness are not detected or verified. It replays
system-memory allocation lifetimes, excluding heap and swap records, and
reconstructs provider placeholders for missing allocations as unmatched frees
when freed, or omits them when still live; both are counted. Other records
with unknown alignment are rejected. Results are modeled estimates, not
allocator measurements. Replay runs in the background but is not cancellable;
changing the trace or settings discards stale results, while the work may
continue until it finishes. Large traces can require substantial time and memory.

The graphs and existing selectable bin cards remain illustrative sample data,
not replay results. Select a sample bin to inspect its details. Use the toolbar
to show or hide the dockable Overview, Bin Inspector, Caches, and Optimizer panels.
The Overview lists the UE 5.9.1 standard MallocBinned2 bin sizes; aggressive
memory saving omits the largest three. These are not detected from the trace.
The Optimizer's custom profiles are temporary and exist only while the
MallocBinned Insights window is open. They are hypothetical and are not
validated as deployable allocator configurations. Editing profiles does not
automatically run a simulation; the graph shows an illustrative baseline, not
profile results.
The alignment and thread-cache prefill settings are editable scenario values;
they do not change the engine allocator.
The simulator's Unreal automation test is `MallocBinnedInsights.Simulation.Replay`.

See the [simulation reviewer guide](docs/ai/ForHumans/SimulationGuide.md) for a
detailed walkthrough, examples, engine reference links, tests, and limitations.
The [working design](docs/ai/plan/README.md) covers the broader architecture
and open questions.

Study notes for MB2 are illustrated at my [blog post](https://rawsourcecode.io/posts/illustrated-overview-mb2-allocator-part-1).

# Development log

## 26/10/2025

Development paused temporarily because I'm changing of job, hope to start again in 2 weeks

## 17/01/2026

Development still paused, job is being time demanding...

## 20/12/2026

Started an AI-assisted Slate UI mockup for MallocBinned Insights, using a
Model-View-ViewModel structure. The prototype now includes:

- Dockable Overview, Bin Inspector, Caches, and Optimizer panels, with a
  toolbar to show or hide them.
- Sample footprint graphs and selectable bin cards showing requested bytes,
  total bin capacity, internal fragmentation, and unused bin capacity.
- A Bin Inspector that follows the selected card, plus placeholder Caches and
  Optimizer views.
- Updated styling, tooltips, icons, and default floating-window sizes.

The interface uses sample data only; trace analysis, UI integration,
optimization, and MCP integration are not implemented yet.

## 21/12/2026

Continued the AI-assisted UI prototype:

- Added the UE 5.9.1 MallocBinned2 bin sizes and aggressive-saving variants.
- Added temporary, editable profiles with bin, alignment, and thread-cache
  prefill settings; the default profile remains read-only.
- Refined the sample graphs, bin inspector, and collapsible settings UI.
- Added profile-editing automation tests.

At this point, profiles remained hypothetical and in memory only; simulation,
optimization, trace analysis, and MCP integration were not yet available.

## 22/12/2026

Added the initial UE 5.9.1 simulation and trace-backed Overview. See the
[reviewer guide](docs/ai/ForHumans/SimulationGuide.md) for details.
I'll spend the next two days reviewing and verifying the code before any
further AI-assisted development. Engine-parity validation remains pending.

## 23/12/2026

Found an error in the simulation model: [`PoolHeaderSizeBytes`](https://github.com/rawsourcecode/MallocBinnedInsights/blob/7138c85c8b976973a3c6544f402555ad60026237/Source/MallocBinnedSimulation/Public/MallocBinnedSimulation/Simulation.h#L87) must represent
the 16-byte `FPoolHeader`, not the 8-byte `FFreeBlock`. Updated the default
and documentation accordingly.

Carefully reviewed the simulation initialization and `FindBin` code. Added
human-readable comments to clarify the implementation; review will continue
after dec 24.

## 26/12/2026

More careful reading of the AI generated code (focused on alignment), studied the `FPoolHeader` class which was not there in Unreal 5.6, this new version seem to potentially allow bins and alignments of 8 bytes which is very cool, but not sure why they don't have a 8b bin in `SmallBinSizesInternal`, will read more about this!

> No AI used today

## 30/12/2026

Continued reading about the `FPoolHeader` and 8b alignment in MB2, apparently this is only useful for MB3 and MB4, MB2 is still tied to 16b as the smaller bin, also validated default static allocator for each platform on 5.9

- [UEBuildWindows.cs:](https://github.com/EpicGames/UnrealEngine/blob/988708703f947a7ead031a6c58f820a2f72500d9/Engine/Source/Programs/UnrealBuildTool/Platform/Windows/UEBuildWindows.cs#L1512) MB3, this was MB2 on 5.6
- [UEBuildLinux.cs:](https://github.com/EpicGames/UnrealEngine/blob/988708703f947a7ead031a6c58f820a2f72500d9/Engine/Source/Programs/UnrealBuildTool/Platform/Linux/UEBuildLinux.cs#L348) MB2, Important as this can be game servers
- [UEBuildIOS.cs:](https://github.com/EpicGames/UnrealEngine/blob/988708703f947a7ead031a6c58f820a2f72500d9/Engine/Source/Programs/UnrealBuildTool/Platform/IOS/UEBuildIOS.cs#L701) MB2, there is a comment saying "Prefer MB2 as MB3 requires extended virtual address space entitlement"
- [UEBuildMac.cs:](https://github.com/EpicGames/UnrealEngine/blob/988708703f947a7ead031a6c58f820a2f72500d9/Engine/Source/Programs/UnrealBuildTool/Platform/Mac/UEBuildMac.cs#L297) MB3
- [UEBuildAndroid.cs:](https://github.com/EpicGames/UnrealEngine/blob/988708703f947a7ead031a6c58f820a2f72500d9/Engine/Source/Programs/UnrealBuildTool/Platform/Android/UEBuildAndroid.cs#L234) MB3

So it seems like MB2 will be eventually deprecated.

> No AI used today

## 30/12/2026

- MB4 is for future development of MB2, see relevant [CL here](https://github.com/EpicGames/UnrealEngine/commit/1f9b1db0fd6f65aa88ae2536699ff5d448173684), let's investigate this.
- Did a first human (me) pass over `AllocateLarge()`, `AllocateSmall()` and `ReserveSyntheticAddress()` in the Simulation code.

> No AI used today


## 31/12/2026

Improved metadata calculations and removed AI garbage, more study needed. Happy new year!

> No AI used today