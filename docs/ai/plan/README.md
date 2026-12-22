# Malloc Binned Insights: working design

Status: working design. The initial Slate UI scaffold, UI-independent UE 5.9.1
replay core, and an active-trace adapter with a modeled Overview snapshot are
implemented. Automated replay has completed on one allocation trace; engine
parity and visual UI validation remain pending, and MCP integration remains open.

## Goal

Use an Unreal Insights memory trace to explain allocator behavior and compare
hypothetical configurations for a game's workload. Start with MallocBinned2
(MB2), while allowing future MB3 and MB4 models without pretending that their
internals are identical.

The sketches suggest four connected views: Overview, Bin Inspector, Caches, and
Optimizer. All views and any AI-facing interface should consume the same
Slate-independent analysis results.

## Decisions so far

- **Reference:** Unreal Engine 5.9.1. Confirm the local checkout's exact
  revision before using its rules as a baseline. Windows is the first target
  game platform; confirm the captured game actually uses MB2.
- **Input:** the allocation trace used by Unreal Insights' existing Memory
  tooling. Replay its allocation workload; do not require a modified game
  allocator or a special trace for ordinary use. First verify exactly which
  fields and event ordering the chosen capture and APIs retain.
- **Model:** use an independent transition model under a version-specific
  folder in a Core-only Unreal module. The installed engine source is a behavioral
  reference, not code to copy into this plugin. Keep the model revisioned and
  record assumptions and validation results. A separately licensed local
  reference build may provide comparison data without shipping engine source.
- **Excluded initially:** Linux fork behavior. Explicitly identify traces or
  configurations where this exclusion affects replay rather than silently
  treating them as supported.
- **OS calls:** for platform backends such as Linux's alignment handling,
  investigate and display a justified upper bound rather than claim an exact
  syscall count. A bound is available only when its assumptions are known.
- **First implementation direction:** keep the model independent of Slate so
  trace, UI, and eventual Unreal-based MCP adapters can share its API. Label
  results as simulated or estimated and keep sample data distinct.
- **Optimization direction:** compare global peak allocator footprint and
  show changes in average memory and backend calls alongside it. The precise
  memory series, comparison interval and acceptable tradeoffs remain open.
- **MCP deployment:** a separate local MCP server is acceptable. Take
  inspiration from UnrealInsightsMCP; the exact integration remains to be
  established.

## What exists in this checkout

- The plugin registers an Unreal Insights tab with a sample-data UI scaffold.
  An adapter queries the completed session's existing allocations provider,
  reconstructs and orders system-memory alloc/free events, and displays a
  modeled final snapshot in Overview. Heap and swap records are excluded;
  startup completeness and the allocator/version/platform are not verified.
  Other graphs and cards remain sample data. The adapter runs off the UI
  thread, but an in-flight replay cannot currently be cancelled and may
  continue after its result becomes stale. Automated replay has completed on
  one allocation trace, but the resulting snapshot has not been visually validated.
- `Source/MallocBinnedSimulation` contains the replay module and synthetic
  automation tests, with version-specific code under `Private/Simulation/5.9.1`.
  It computes bin assignment/accounting, first-pass local/shared cache
  state, pool-page capacity, abstract backend request sizes, and estimates
  hash-bucket/pool-info metadata. Cache lifecycle events, thread-cache TLS
  metadata, actual address placement, platform HAL behavior, and OS syscalls
  are not modeled.
- MB2's small-bin limit depends on build configuration: this checkout defines
  either 13,104 or 32,752 bytes. Its small-allocation path also checks
  alignment, and its page allocator varies with configuration. Do not treat
  the values in the sketches as universal constants.
- In the installed UE 5.9.1 source, memory-trace allocation events carry
  address, size, and alignment; TraceServices associates events with thread
  IDs and times and retains allocating/freeing thread IDs. Reallocations are
  represented by paired free/allocate events. This supports a per-thread input
  stream, but internal cache transfers, pool occupancy, and capture-start
  completeness still need to be modeled or validated against a real trace.
- This checkout contains `Engine/Source/Programs/UnrealInsightsMCP`, a separate
  monolithic program with existing memory tools. Its tool registry is populated
  in the program's private source; an external plugin registration mechanism
  has not been established. The current Insights plugin is not automatically
  loaded into that process.

## Proposed architecture

1. **Trace adapter:** read a session through supported TraceServices APIs, or
   use a dedicated analyzer if the provider cannot expose required events.
   Normalize events without losing ordering, thread identity, allocation
   identity, realloc semantics, provenance, or missing-data information.
2. **Workload and capabilities:** describe the capture interval, available
   fields, allocator/version/platform/build configuration, completeness and
   any uncertainty. Reject unsupported replay or explicitly downgrade metrics;
   never silently invent missing inputs.
3. **Allocator model:** run a deterministic, Slate-independent replay against
   an explicit configuration in the simulation module. Keep version-specific
   MB2 page, bin, cache and backend rules separate from any future common query
   interface. Version the model alongside its source engine revision; future
   MB3/MB4 models are separate implementations.
4. **Results and scenarios:** expose immutable summaries, time series, bin and
   cache breakdowns, assumptions, diagnostics, and evidence levels. Share
   these between UI and automation. Keep trace analysis and long-running
   searches cancellable and off the UI thread.
5. **Presentation adapters:** Insights tabs/view models and, separately, an
   MCP adapter consume the same application API. Slate widgets contain no
   replay or optimization logic.

The independent transition model avoids relying on the allocator's
singleton-like state, platform memory, globals and actual thread-local state.
Its scenario isolation, simulated addresses and results still need validation
against the exact engine revision. Do not modify the upstream allocator for
normal use.

### Replay is a prediction, not a recording

Trace events describe a captured execution, not necessarily every allocator
internal transition. Missing initial allocations, untraced allocations,
thread-cache enable/disable, thread exits, flushes, OS/backend behavior,
concurrent event ordering and realloc details can make replay diverge. A
counterfactual may also change timing and the workload itself, which replay
cannot predict. Keep observed trace values, simulated values, estimates and
unavailable values visibly distinct, including in MCP results. Establish
eligibility and confidence per metric rather than claiming exactness globally.

Replay must track recorded allocation identities separately from simulated
placements: changing bins can change placement without changing which recorded
free matches an allocation. Define handling for incomplete traces, missing
frees, in-place/moving/failed reallocations, simultaneous events and cross-thread
frees before implementation.

## Views and metrics

All time-dependent values need a selected interval, units, and a clear
current/peak/total/time-weighted-average label. Selecting a bin or time
range should filter the same data across the views.

### Overview

- A global timeline, with selectable series for live requested bytes,
  simulated bin capacity, pool pages, backend-cached memory and OS-facing
  memory where each can be supported. Avoid labeling reserved, committed,
  resident and OS-requested bytes as interchangeable.
- Per-bin cards or a sortable table: bin size, live allocations and requested
  bytes, capacity, internal fragmentation, pool pages and a small trend. A
  separate large-allocation category covers requests outside small bins.
- Selecting a bin opens a contextual summary and a per-bin timeline, with a
  link to Bin Inspector. Show unavailable metrics rather than zeroes.

### Bin Inspector

- Live and cumulative allocation/free counts; requested versus slot bytes;
  peak and time-weighted average internal fragmentation; page occupancy,
  page slack and page counts. Keep page rounding/slack separate from slot
  rounding to avoid double counting.
- Allocation/free threads, cross-thread frees, cache transfers and flushes,
  pool returns, backend requests and releases when replay supports them.
  Distinguish allocation calls to the backend from OS API calls and kernel
  syscalls; do not treat them as equivalent.
- Top tags and modules/callstacks by explicitly selected measure, e.g. live
  bytes, waste or allocation count. Attribution depends on capture channels
  and symbol availability; show an unknown group for missing attribution.
- Platform panel: show allocator default status only when supported by
  versioned platform evidence. A kernel-call upper bound, including the
  suggested Linux figure, is an unverified hypothesis until tied to the
  actual backend, operation, platform and engine version. Otherwise show
  unknown, not a fabricated constant.
- Alignment waste should be a separately defined counterfactual contribution,
  comparing classification with and without the requested alignment under the
  *same* model; it is not automatically additive with all other waste. The
  alignment threshold must reflect actual allocator rules.

### Caches

Translate the sketches into an interactive flow of client allocations,
per-thread caches, global recycler, pools, backend page cache and OS, with
large allocations taking their appropriate path. Nodes and links show
capability-dependent occupancy and transfers for a selected interval; clicking
one reveals details and its timeline. Threads without a cache must be
representable.

The diagram is an ownership/flow view, not a sum of independent memory
buckets: free slots in caches can still belong to pages owned by pools.
Define a non-overlapping accounting breakdown before displaying stacked totals.
Metadata and backend caching need distinct accounting and may be unavailable.

### Optimizer

- Compare the baseline against manually edited valid bin tables, small/large
  threshold and alignment-related policy **where the actual allocator supports
  those choices**. Distinguish mathematical what-if configurations from
  configurations realizable in a particular engine build; changing a setting
  here does not change the game allocator.
- Later, search valid candidates repeatedly with an explicit objective and
  constraints. Report a Pareto set or ranked candidates with reproducible
  parameters, seed, model version and baseline deltas, not an unconditional
  “best” configuration.
- Proposed default objective: minimize the **global** peak of a chosen
  simulated memory series across the complete selected interval, not the sum
  of per-bin peaks (which may occur at different times). Show the peak time,
  baseline and candidate breakdowns at their respective peak times, and the
  same comparison at a common selected time.
- Before choosing the objective series, distinguish pool page bytes, backend
  requested/retained bytes, committed memory and resident memory. Peak live
  requested bytes describes the workload and generally cannot be reduced by
  changing bin sizes alone. Do not claim that a simulated backend-byte peak is
  an observed physical-memory or RSS peak.
- Guardrails can cap regression in allocation/OS operations, average memory,
  large-allocation traffic and bin count, subject to what the model can
  predict. Compare on several representative traces or phases: a win in one
  capture can regress another. Treat extra CPU cost as unmeasured unless
  validated in a real build. Whether guardrails are mandatory or simply
  displayed for discussion remains open.
- Candidate objectives could include peak committed/OS-facing memory,
  time-weighted waste, and backend operations. Allocation latency,
  contention and frame time are not established by memory replay alone.
- Keep thread-policy tuning out of the initial search unless capture and
  validation prove sufficient. Explicitly flag workload-specific results and
  validate finalists with real game builds and multiple representative traces.

## MCP integration: options to investigate

MCP is a request/response interface: an AI client discovers named tools and
calls them with structured arguments; the server returns bounded results and
errors. Creating an `mcp` folder does not register tools or make the plugin
visible to another process.

The local UnrealInsightsMCP already supports opening traces with memory
analysis (`include_memory=true`) and querying existing memory summaries. It
does not, based on the inspected registry, establish that this plugin can add
tools dynamically. Options:

1. **Separate MCP server/adapter** using the shared analysis core; an AI client
   configures both servers. This is acceptable and can take inspiration from
   UnrealInsightsMCP. Investigate trace loading, duplicated analysis and
   process/build compatibility.
2. **Extend UnrealInsightsMCP** with allocator tools and link the common core;
   this may require changes to the engine program and its build rather than a
   drop-in plugin.
3. **Bridge to a running Insights instance** only if a supported transport and
   session lifecycle can be established; do not assume one exists.

Decide after a small integration spike. An eventual API could offer
`allocator_overview`, `allocator_bin_details`, `allocator_cache_summary` and
`allocator_compare_scenarios`, returning session/config identifiers, units,
provenance, assumptions, unavailable fields and pagination/limits. Keep trace
paths and results local by default; any external AI data sharing requires an
explicit user choice.

## Proposed milestones and acceptance gates

1. **UI discovery scaffold:** design the four tabs and their shared selection,
   placeholder states and view-model contracts. Mark sample data explicitly and
   disable unavailable actions. Use the resulting screens to refine questions
   for the model; do not make a working simulation a prerequisite for
   reviewing the UI.
2. **Feasibility:** capture a representative `.utrace`; inventory actual
   channels, ordering, thread/realloc fidelity, allocator identity/config and
   public-provider access. Confirm what can be reconstructed without engine
   changes. Produce a field-to-metric support matrix. Spike whether an adapted
   allocator can run deterministically with isolated simulated threads and
   backend memory.
3. **MB2 baseline model:** extend the initial UI-independent replay core only where
   inputs support the behavior, with deterministic tests for bin/alignment
   boundaries, alloc/free/realloc, threads, caches, system configuration, and
   incomplete traces. Model the selected engine revision and platform
   explicitly; do not present first-pass estimates as engine-validated.
4. **Validation:** compare baseline predictions against independently observed
   allocator/page/cache statistics on small controlled workloads and real
   traces. Define tolerances per metric; where internals cannot be observed
   without extra instrumentation, mark validation blocked or use optional
   diagnostic builds rather than claiming accuracy. Verify accounting
   invariants and trace window behavior.
5. **Insights experience:** connect the agreed MVP views to the shared
   result API; test unavailable-data states, filters, large traces and
   cancellation. Add richer cache flows only when their inputs are credible.
6. **Scenarios and search:** validate candidate configurations and compare
   against controlled real builds. Add automated search only after baseline
   replay and objective definitions are trustworthy.
7. **MCP and additional allocators:** select an integration based on the spike;
   test that UI and MCP return the same results. Add MB3/MB4 only with their
   own versioned rules, capabilities and validation fixtures.

Milestone order is a recommendation, not a commitment to include every view
or MCP integration in the first release.

## Decisions to discuss

1. **First trace:** which representative Windows trace should anchor the MB2
   model, and does it capture MB2 from process startup?
2. **Overview:** which graph series and per-bin card fields are essential for
   the first prototype, and how should a selected bin connect to its inspector?
3. **Peak objective:** which allocator/backend memory series matters most,
   and what operation-count or average-memory regressions are acceptable?
4. **Validation:** if ordinary traces cannot independently verify internal
   page/cache behavior, are optional diagnostic game builds acceptable solely
   for validation, without becoming an input requirement?
5. **MCP integration:** how should the separate server load traces and share
   results without duplicating excessive analysis or memory?
6. **Attribution and workload:** are tags/callstacks available in target
   captures, and which gameplay phases or multiple traces should count when
   evaluating a configuration?
