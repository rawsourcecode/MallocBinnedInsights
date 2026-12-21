# [WIP] MallocBinnedInsights
An exploratory Unreal Insights plugin for understanding MallocBinned2, with
future MallocBinned3 and MallocBinned4 models under consideration.

The current Slate interface is a **sample-data prototype**. It does not read
memory traces, simulate an allocator, or optimize configurations. Open the
MallocBinned2 Insights tab from the Insights Tools menu in Unreal Insights.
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

The interface uses sample data only; trace analysis, allocator simulation,
optimization, and MCP integration are not implemented yet.

## 21/12/2026

Continued the AI-assisted UI prototype:

- Added the UE 5.9.1 MallocBinned2 bin sizes and aggressive-saving variants.
- Added temporary, editable profiles with bin, alignment, and thread-cache
  prefill settings; the default profile remains read-only.
- Refined the sample graphs, bin inspector, and collapsible settings UI.
- Added profile-editing automation tests.

Profiles remain hypothetical and in memory only. Simulation, optimization,
trace analysis, and MCP integration are still unavailable.
