# [WIP] MallocBinnedInsights
An exploratory Unreal Insights plugin for understanding MallocBinned2, with
future MallocBinned3 and MallocBinned4 models under consideration.

The current Slate interface is a **sample-data prototype**. It does not yet
read memory traces or display simulator results. An initial UI-independent UE
5.9.1 simulation core is available under `Source/MallocBinnedSimulation`; it replays
ordered allocation/free events and models bin, cache, pool, backend-request,
and metadata estimates from an explicit configuration. This first-pass model
is not yet validated for exact engine parity. It does not simulate platform
HAL behavior or OS system calls, and its metadata estimate uses synthetic
address placement.
The API uses Unreal containers and strings. Event arrays use `int32` indexing;
diagnostics use `TArray64` because their count can exceed the event count.
The model also limits total recorded pool slots (including released pages) to
`MAX_int32` and reports an error if another pool would exceed that limit.

Open the MallocBinned2 Insights tab from the Insights Tools menu in Unreal Insights.
Select a sample bin to inspect its details. Use the toolbar to show or hide
the dockable Overview, Bin Inspector, Caches, and Optimizer panels.
The Overview lists the UE 5.9.1 standard MallocBinned2 bin sizes; aggressive
memory saving omits the largest three. These are not detected from the trace.
Metrics are sample data where available, not allocator measurements.
The Optimizer's custom profiles are temporary and exist only while the
MallocBinned Insights window is open. They are hypothetical and are not
validated as deployable allocator configurations. Editing profiles does not run
a simulation; the graph shows an illustrative baseline, not profile results.
The alignment and thread-cache prefill settings are editable scenario values;
they do not change the engine allocator.
The simulator's Unreal automation test is `MallocBinnedInsights.Simulation.Replay`.

See the [working design](docs/ai/plan/README.md) for the architecture and open questions.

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

Added the initial UE 5.9.1 simulation model (now under
`Source/MallocBinnedSimulation`). It replays ordered alloc/free events with thread IDs,
reports per-bin live/waste/cache/pool metrics, models abstract backend request
sizes, and estimates allocator metadata from explicit system-environment
settings. Trace ingestion, engine-parity validation, UI integration, and OS
HAL/syscall simulation remain out of scope.

The UnrealInsights build and simulation automation tests passed. Human
validation of the AI-assisted implementation is pending.
