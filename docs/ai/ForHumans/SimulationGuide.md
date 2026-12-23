# MallocBinned2 simulation: a guide for human reviewers

This document explains the simulator from the outside in: what problem it
solves, how to use it, how a replay changes state, how to read the result, and
where each rule can be checked against Unreal Engine's MallocBinned2 (MB2)
implementation. It also calls out what has **not** been demonstrated.

The implementation discussed here is the `V5_9_1` model in this repository.
The engine links point to the exact reference revision
[`0ffb65576301015e6e87961c2a6cf41e95a20344`][engine-revision] in Epic Games'
GitHub repository. Epic's Unreal Engine repository requires GitHub access
linked to an authorized Epic account; otherwise its links may return 404.
Those engine sources are **not** vendored into this plugin. The inline
comparisons in section 10 use explanatory pseudocode, not engine source
excerpts, and do not establish parity.

> **Important distinction:** The tests exercise an independent simulation.
> They do not execute the real MB2 allocator alongside it or compare its
> internal state against engine measurements. A successful replay is not a
> proof of allocator parity.

## Reading map

1. [What the simulator does](#1-what-the-simulator-does)
2. [Where the code lives](#2-where-the-code-lives)
3. [Quick start: Unreal Insights](#3-quick-start-unreal-insights)
4. [Quick start: the C++ API](#4-quick-start-the-c-api)
5. [Worked replay, event by event](#5-worked-replay-event-by-event)
6. [Configuration and input contracts](#6-configuration-and-input-contracts)
7. [Inside the simulator](#7-inside-the-simulator)
8. [From an Insights trace to replay events](#8-from-an-insights-trace-to-replay-events)
9. [Understanding results and accounting](#9-understanding-results-and-accounting)
10. [Comparison with engine MB2](#10-comparison-with-engine-mb2)
11. [Diagnostics, limitations, and review risks](#11-diagnostics-limitations-and-review-risks)
12. [Tests and how to run them](#12-tests-and-how-to-run-them)
13. [Suggested human review](#13-suggested-human-review)
14. [Glossary](#14-glossary)

## 1. What the simulator does

The simulator consumes a sequence of allocation and free events and an
explicit allocator configuration. For each event, it updates its own abstract
state: live allocations, size-class bins, pool pages, thread-local free-slot
bundles, a shared recycler, backend request counters, and estimated metadata.
At the end, it returns a snapshot and diagnostics.

```text
                  Explicit scenario
          bins, caches, page sizes, target memory
                           |
                           v
Recorded or synthetic --> Replay --> Final modeled snapshot
alloc/free events                    + diagnostic messages
```

In the Insights integration, the input comes from TraceServices allocation
lifetimes. The simulator itself has no Slate, TraceServices, or live allocator
dependency; its only Unreal module dependency is `Core`. A caller can supply
synthetic events without opening a trace or starting the UI. See the
[simulation module rules][sim-build] and [public API][sim-api].

### Observed data versus predictions

| Item | Origin | Interpretation |
|---|---|---|
| An address, requested size, alignment, thread ID, or event index | Trace provider, if captured and reconstructed | Input describing the captured workload, subject to trace and provider limitations |
| Bin selected for that request | Model plus chosen profile | Counterfactual placement, not a directly recorded MB2 bin |
| Slots in thread caches, recycler, or pool | Model state | Estimate inferred from the modeled transitions |
| Pool/backend requests and releases | Model state | Abstract allocator-backend operations; **not** OS syscall counts |
| Metadata bytes | Model geometry and synthetic addresses | Estimate, not a measurement of actual pointer-to-pool metadata |
| Overview graphs and the older selectable cards | Hard-coded sample model | Illustrative UI, not trace replay output |

The model does not replace `GMalloc`, issue backend allocations for the
captured addresses, or change the game's allocator. It is not a time-series
analysis yet. `PeakLiveRequestedBytes` is maintained during replay, but most
output is a **final snapshot**, not a graph over time.

## 2. Where the code lives

| Location | Responsibility |
|---|---|
| [Simulation.h][sim-api] | Public event, configuration, result, and diagnostic types; `Replay` entry point |
| [Simulation.cpp][sim-core] | Version-specific transition model and its private state |
| [SimulationTests.cpp][sim-tests] | Synthetic replay and accounting tests |
| [MallocBinnedTraceReplay.h][trace-header] | Trace-adapter record and result types |
| [MallocBinnedTraceReplay.cpp][trace-adapter] | Reads allocation-provider records, reconstructs events, and invokes replay |
| [SMallocBinnedInsights.cpp][ui] | Starts background replay, rejects stale results, displays the snapshot and diagnostics |
| [MallocBinnedInsightsViewModel.cpp][view-model] | Temporary profile settings and sample-bin presentation |
| [MallocBinnedInsightsProfileTests.cpp][adapter-tests] | Profile, module, conversion, and opt-in active-trace tests |
| [Working design][design] | Broader design, future work, and unresolved questions |

The separation is intentional:

```text
Engine TraceServices API
        |
        v
MallocBinnedInsights trace adapter -- copies/normalizes --> FReplayInput
        |                                                    |
        | selected profile                                   v
        +-------------------------------------------> FConfiguration
                                                             |
                                                       Replay(...)
                                                             |
                                                    FReplayResult
                                                             |
                                                   Insights Overview
```

Only the upper adapter and UI know about TraceServices and Slate. The
simulation is independently callable, but currently still uses Unreal
containers, strings, build tooling, and `Core`.

## 3. Quick start: Unreal Insights

1. Open a **completed** trace that contains Memory Insights allocation
   events. A trace with only LLM counters is not necessarily sufficient.
2. In Unreal Insights, open **Insights Tools > MallocBinned2 Insights**.
3. In the Overview panel, choose a profile. The default profile is read-only;
   the Optimizer panel can create a temporary editable copy.
4. Enter the **target machine's** physical memory in GiB. The initial value
   is 16. It is an assumption, not the memory automatically detected from the
   recorded machine.
5. Select **Simulate active trace** and wait for the background replay.
6. Read the status, modeled final summary, diagnostics, and modeled bin
   cards. The separate section underneath is explicitly sample data.

The adapter assumes Windows and UE 5.9.1 MB2 and maps the chosen profile to
the model. It reads the platform page size exposed by the allocations
provider. It does **not** establish that the trace was recorded with this
allocator, version, physical-memory size, or profile. Confirm those facts
independently before using a result.

Changing the active session, profile/settings, or committed target-memory
value makes a prior result stale. A running replay is not cancellable: stale
output is discarded, but the worker may continue until it finishes. Large
traces can require substantial CPU time and memory. See
[`StartTraceReplay` and `Tick`][ui-replay].

## 4. Quick start: the C++ API

Add a dependency on `MallocBinnedSimulation` to the calling Unreal module's
`Build.cs`. This example is code to place inside an existing Unreal module,
not a standalone executable or a command to paste into a shell:

```cpp
#include "MallocBinnedSimulation/Simulation.h"

using namespace MallocBinnedSimulation::V5_9_1;

FConfiguration Config = FConfiguration::Standard(
    FSystemEnvironment::Windows_x64(16ull * GiB));

// Keep this example small enough to calculate by hand.
Config.Bins = {{16, false}, {32, false}};
Config.ThreadCachePrefillLimit = 0;

FReplayInput Input;
Input.bCompleteFromAllocatorStartup = true; // Only assert this when known.
Input.Events = {
    FSimulationEvent::Allocation(1, 0.0, 7, 0x1000, 9, 8),
    FSimulationEvent::Allocation(2, 0.1, 7, 0x2000, 17, 8),
    FSimulationEvent::Free(3, 0.2, 7, 0x1000),
    FSimulationEvent::Allocation(4, 0.3, 7, 0x3000, 8, 8)
};

const FReplayResult Result = Replay(Config, Input);
if (!Result.bValid)
{
    for (const FDiagnostic& Diagnostic : Result.Diagnostics)
    {
        // Report Diagnostic.Code and Diagnostic.Message to the caller.
    }
}
```

For this input, a valid result has two live allocations: 25 requested bytes,
48 bytes of live slot capacity, and a peak of 26 live requested bytes. The
next section explains why. `Address` is a stable identity within this input,
not memory the simulator dereferences. The values above are deliberately
synthetic.

Set `bCompleteFromAllocatorStartup` only if the caller has evidence that
there were no preexisting allocations missing from the stream. The Insights
adapter deliberately leaves it false. Do not equate `bValid` with
`bComplete`: an incomplete replay can be valid and still omit unknown state.

## 5. Worked replay, event by event

The following example uses the two bins and no prefill from the preceding
code. Assume thread caches are enabled, as in the standard configuration.
For clarity, only the changing live allocations are shown.

| Sequence | Event on thread 7 | Modeled placement | Live requested | Live slot capacity |
|---:|---|---|---:|---:|
| 1 | Allocate 9 B at `0x1000`, alignment 8 | 16 B bin | 9 B | 16 B |
| 2 | Allocate 17 B at `0x2000`, alignment 8 | 32 B bin | 26 B | 48 B |
| 3 | Free `0x1000` | Its 16 B slot goes to thread 7's cache | 17 B | 32 B |
| 4 | Allocate 8 B at `0x3000`, alignment 8 | Reuse that cached 16 B slot | 25 B | 48 B |

```text
Live requested bytes
26 |          * peak
25 |                           * final
17 |                    *
 9 |   *
 0 +--------------------------------
       1      2         3      4       sequence
```

The 16 B bin ends with one live allocation, 8 requested bytes, 16 live slot
bytes, and 8 bytes of internal waste. The 32 B bin ends with one live
allocation, 17 requested bytes, 32 live slot bytes, and 15 bytes of internal
waste. The final global live requested total is `8 + 17 = 25`, and global
live capacity is `16 + 32 = 48`. Peak requested bytes were `9 + 17 = 26`
after event 2, not at the end.

The page reservation is much larger than 48 bytes: the first use of each bin
creates a pool page. With the default 64 KiB modeled binned page and 16-byte
header rule, this example creates one page for each bin. Cache reuse does
not create another page. The same test idea appears in
[`TestBinAccountingAndReuse`][test-reuse].

### Alignment promotion example

With the standard bin table, a 33-byte request aligned to 32 bytes is rounded
up to 64 bytes for placement and can use a 64-byte bin. The 48-byte bin is
too small for the aligned request and is not divisible by 32. If no active
small bin satisfies the model's size and alignment rules, the request takes
the large path. See [`FindBin`][find-bin] and
[`TestAlignmentPromotionAndAggressiveBins`][test-alignment].

## 6. Configuration and input contracts

### 6.1 Event stream

[`FSimulationEvent`][event-api] carries:

| Field | Meaning and requirements |
|---|---|
| `Kind` | Allocate or free; unsupported enum values fail replay |
| `Sequence` | Strictly increasing `uint64` order in the input array; gaps are allowed |
| `TimeSeconds` | Finite and non-negative; the simulator checks validity but does not sort or require increasing timestamps |
| `ThreadId` | Thread performing this operation; a free uses the **freeing** thread's cache |
| `Address` | Allocation identity used to match a later free; allocation addresses must be nonzero and not already live |
| `SizeBytes` | Requested size for an allocation; ignored for a free |
| `AlignmentBytes` | Allocation alignment must be a nonzero power of two, no larger than the modeled binned page |

Use the static `Allocation` and `Free` constructors. Replay does not sort the
array; it fails on equal or decreasing sequences. The trace adapter sorts its
reconstructed events by provider index first. Ordering matters even when two
events have the same timestamp: changing which thread frees or reuses a slot
can change the cache state.

Only alloc/free transitions are represented. There is no separate realloc,
thread-exit, explicit cache-flush, or allocator-trim event in the public
event type. Where the trace provider represents a realloc as a free and an
allocation, those are replayed as separate events; exact realloc behavior is
not established from this representation alone.

### 6.2 `FConfiguration`

The public fields and their defaults are declared in
[`FConfiguration`][config-api]. `Standard` supplies the versioned standard
bin table; it does not inspect a live process.

| Setting | Default | What the model uses it for |
|---|---:|---|
| `Bins` | 51 standard entries | Ordered small-bin sizes and aggressive-disable flags |
| `bAggressiveMemorySaving` | false | Excludes entries marked `bDisabledWhenAggressive`; standard table then has 48 bins |
| `bThreadCachesEnabled` | true | Enables per-thread partial/full bundles and shared recycler transitions |
| `StandardAlignmentBytes` | 16 | Fast small-bin classification and minimum effective alignment for large/promotion paths |
| `MaximumSmallPoolAlignmentBytes` | 256 | Maximum effective alignment eligible for small-bin promotion |
| `ThreadCachePrefillLimit` | 32 | Upper bound on extra same-page slots moved into a thread cache after a pool miss |
| `CacheBundleCount` | 64 | Count side of the modeled per-bundle capacity |
| `CacheBundleSizeBytes` | 65,536 | Byte side of the modeled per-bundle capacity |
| `SharedRecyclerBundlesPerBin` | 8 | Maximum stored full bundles per bin; validation caps it at 8 |
| `PoolHeaderSizeBytes` | 16 | Input to the model's page-slot capacity calculation |
| `Environment` | supplied by caller | Address range, memory size, page geometry, and pointer size |

The standard table ends at 32,752 bytes normally, or 13,104 bytes when the
last three standard bins are disabled by aggressive saving. The table is
defined in [`FConfiguration::Standard`][standard-config]. A custom table is
a hypothetical simulation input; it does not rewrite the engine's compiled
bin table. The model accepts strictly increasing multiples of 8 of at least
16 bytes; the current UI profile editor is more restrictive and accepts
multiples of 16. Do not assume every API-accepted configuration is deployable
in the engine.

### 6.3 `FSystemEnvironment`

[`FSystemEnvironment::Windows_x64`][windows-env] takes total physical memory in
bytes and constructs a model environment with:

- platform label `Windows_x64`;
- start address `0` and exclusive address limit equal to physical bytes
  rounded up to a power of two;
- default OS page size 4 KiB, binned page size 64 KiB, binned allocation
  granularity 4 KiB, and OS allocation granularity 64 KiB;
- pointer size 8 bytes.

These are explicit model inputs/defaults, not an inspection of the captured
machine. The Insights adapter replaces the OS page-size field with the value
the trace provider exposes; the other Windows assumptions remain. The local
engine's [Windows memory constants][engine-windows] explain the reference
relationship between physical memory, the address-limit hint, and page
geometry, but target hardware and build settings must still be verified.

`TotalPhysicalMemoryBytes` must be positive. The model validates an increasing
address range, power-of-two OS and binned pages, binned pages of at least
64 KiB, nonzero allocation granularities, pointer size 4 or 8, bin ordering,
alignment settings, and other limits. `Windows_x64` sets the address limit to zero
when rounding a value above the largest representable power of two would
overflow; initialization then rejects that environment.

### 6.4 Completeness

`FReplayInput::bCompleteFromAllocatorStartup` is a caller assertion, not an
automatic trace-quality test. If false, replay emits `partial_trace`, and a
free whose address is not live in the model produces an `unmatched_free`
warning rather than invalidating the entire result. No allocation size,
placement, or cache contents are invented for that missing allocation.

If true, an unmatched free is an error. This catches an inconsistency in the
claimed complete input, but it does not itself prove the stream is complete.
See [`ProcessFree`][process-free] and
[`TestUnknownFreeIsExplicit`][test-unknown-free].

## 7. Inside the simulator

### 7.1 Entry point and lifetime

[`Replay`][replay-entry] constructs an `FSimulator` for one invocation and
returns the result of `Run`. It keeps references to the input and configuration
only while that synchronous call runs. Every invocation has independent
maps, arrays, counters, and synthetic placement state; there is no shared
allocator singleton in this model.

```text
Replay
  -> construct state and initial diagnostics
  -> Initialize / validate configuration / set up metadata geometry
  -> for each event in supplied sequence order
       -> validate sequence and timestamp
       -> allocate OR free
       -> stop on first error
  -> BuildSummaries
  -> mark result valid and return
```

Failures return a result with `bValid == false` and an error diagnostic. Some
counters may have been updated before the failure; do not treat an invalid
result as a completed snapshot.

### 7.2 Private state and identities

[`FSimulator`'s fields][sim-state] are the main map of the implementation:

| State | Role |
|---|---|
| `Bins` (`FBinState`) | Active bin definitions, live/cumulative counters, page indexes, shared bundles |
| `Pages` (`FPoolPage`) | Per-page free slot indexes, count of taken slots, backend bytes, active flag |
| `Slots` (`FSlot`) | Maps each modeled slot index back to its page |
| `ThreadCaches` | Map from thread ID to an array of per-bin partial/full caches |
| `Allocations` | Map from recorded address to modeled small/large allocation state |
| `BucketKeys`, `PoolInfoKeys` | Sets used to estimate metadata coverage and collisions |
| `Result` | Global live counters, peak requested bytes, backend counters, metadata, diagnostics |

Recorded addresses and modeled placements are distinct. An allocation at
recorded address `A` can map to a simulated slot on modeled page `P`; its
later free is found through `Allocations[A]`. Changing the bin table may
change `P` without changing the trace identity `A`. This is necessary for
what-if scenarios, but does not model actual virtual addresses.

Pages and slots are retained in the arrays even after a page is marked
inactive. New pages append new records. Consequently, container limits apply
to **all slots ever recorded during the replay**, not just the slots in
currently active pages.

### 7.3 Initialization and validation

[`Initialize`][initialize] checks the configuration before processing any
event. It constructs active `FBinState` entries in configured order, skipping
bins disabled by aggressive mode. It then calls
[`InitializeMetadataGeometry`][metadata-init].

Metadata geometry is initialized even for an empty event stream. In
particular, the model counts one initial hash-table backend request. An
empty input can therefore have nonzero modeled metadata while having zero
live allocations. This is a modeled initialization cost, not a trace event.

### 7.4 Classifying a request

[`ProcessAllocation`][process-alloc] validates the address, alignment, and
duplicate-live-address rule. It then calls [`FindBin`][find-bin]:

```text
alignment <= standard AND size <= largest active bin?
  yes -> first active bin with bin size >= requested size
  no  -> effective alignment = max(requested alignment, standard)
         align max(size, 1) upward to effective alignment
         first active bin >= aligned size and divisible by alignment
         only if alignment and size satisfy small-pool limits
         otherwise -> large path
```

The first branch includes a zero-byte request if the input has an otherwise
valid address and alignment: it fits the first active bin. The promotion and
large paths use at least one byte before alignment. Checked alignment avoids
overflow, and invalid alignment is not silently replaced.

### 7.5 Small allocation: cache, pool, prefill

[`AllocateSmall`][allocate-small] models this order:

1. If thread caches are enabled, try [`TakeCachedSlot`][take-cache] for the
   allocating thread and chosen bin.
2. If the thread's partial bundle is empty, the model first moves its own
   full bundle to partial; if neither contains slots, it may take a full
   bundle from the bin's shared recycler.
3. If no cached slot exists, find an active page for the bin with a free
   slot. If none exists, [`CreatePoolPage`][create-page] creates one and
   increments the modeled small-pool backend request counters.
4. When caches are enabled and prefill is nonzero,
   [`PrefillThreadCache`][prefill] may take extra slots from that **same**
   page. Its current-slot swapping arrangement leaves one slot for the
   caller and pushes preceding slots into the cache.
5. Update the bin and global live/cumulative counters, record the
   address-to-slot mapping, and update the peak requested bytes.

```text
request
   |
   v
local partial -> local full -> shared recycler -> pool page -> new page
   |                                                        |
   +--------------------> one live slot <-------------------+
```

This is a conceptual priority diagram, not a statement that every engine
internal operation has identical ordering. Compare it with the engine's
[MB2 small allocation and prefill path][engine-small] and
[common bundle logic][engine-bundles].

### 7.6 Bundles and cross-thread frees

A modeled `FThreadBinCache` contains a `Partial` and `Full` array for each
thread/bin pair. [`BundleCapacity`][bundle-capacity] computes:

```text
capacity = max(1, min(CacheBundleCount, floor(CacheBundleSizeBytes / binSize)))
```

[`PushPartial`][push-partial] moves a full partial bundle into the full
position when needed, provided that position is empty. On a free,
[`FreeToThreadCache`][free-cache] first tries to send any existing full
bundle to the bin's shared recycler; if the recycler is at its limit, it
returns that bundle to the owning pool pages. It then pushes the freed slot
into the current thread's partial bundle. A push failure has an explicit
fallback warning and returns the slot to the pool.

The free uses the **freeing thread ID**, even if another thread allocated the
slot. For example, thread 11 can allocate, thread 22 can free, and a later
thread 22 request can reuse that slot. See
[`TestCrossThreadFreeAndRecycler`][test-cross-thread].

The formula above is the **model's** formula. In the referenced engine's
[`PushToFront`][engine-bundles], the byte threshold is checked before
pushing. With a 64-byte bundle limit and 48-byte bin, the engine check can
allow a second slot before the next threshold check, whereas the model's
floor-based calculation gives capacity one. This is a concrete difference
to investigate, not an asserted parity result.

### 7.7 Pages, slots, and returning bundles

[`CreatePoolPage`][create-page] begins with
`floor(BinnedPageSizeBytes / BinSize)`. If that many slots plus the configured
header exceed the page, the model subtracts **one** slot. It creates a slot
record for each slot, records a synthetic address for metadata, and counts a
small-pool backend request of one modeled binned page.

For a 64 KiB page and a 16-byte bin with the default 16-byte header:

```text
initial floor(65,536 / 16) = 4,096 slots
4,096 * 16 + 16 > 65,536, so subtract one
usable slots = 4,095
slot capacity = 65,520 B; remaining page slack = 16 B
```

The engine's [free-block/page-header implementation][engine-pool-header]
is the reference for the ordinary header geometry. The model exposes
`PoolHeaderSizeBytes`, but subtracts at most one slot. Unusually large custom
headers that would require subtracting multiple slots are therefore not
faithfully represented. Treat those configurations as unsupported for
meaningful comparisons until the rule is improved and tested.

`TakenSlots` includes slots held by a caller **and** slots held in thread or
shared caches. A free sent to a cache does not immediately return the slot to
the page. [`ReturnSlotsToPool`][return-slots] groups returned slot IDs by page,
decrements each page's taken count, and marks a page inactive when its taken
count reaches zero. It increments modeled small-pool backend releases then.
An inactive page record remains in the arrays, but no longer contributes to
final active page count or reserved bytes.

Grouping by page matters: a single returned bundle may contain slots from
several pages. [`TestCacheReturnsSlotsFromMultiplePages`][test-multi-page]
checks that case.

### 7.8 Large allocation and free

[`AllocateLarge`][allocate-large] computes, with checked arithmetic:

```text
effective alignment = max(requested alignment, StandardAlignmentBytes)
aligned size         = align_up(max(requested size, 1), effective alignment)
backend bytes        = align_up(aligned size, BinnedAllocationGranularityBytes)
```

It reserves a synthetic address for metadata, increments the modeled large
backend request count and byte total, and records the allocation under the
trace address. For example, 70,000 bytes at alignment 16 with a 4,096-byte
backend granularity results in 73,728 modeled backend bytes. Freeing it
increments the corresponding modeled release counters.

These are calls at the model's abstract backend boundary. The actual engine
uses a cached OS-page allocator and platform code; one modeled request or
release is **not** necessarily one allocation syscall. Compare with
[engine large allocation][engine-large], [engine free][engine-free], and
[`TestLargeBackendRequestAccounting`][test-large].

### 7.9 Metadata estimate and synthetic addresses

MB2 needs a way to find pool metadata for pointers. The model approximates
part of that structure. The engine's
[pointer-to-pool mapping][engine-mapping] and
[metadata creation path][engine-metadata] are reference points.

At initialization, the model computes:

```text
pool-info record bytes   = 8 + 3 * pointer bytes
hash-bucket record bytes = 4 * pointer bytes
pools per address page   = floor(binned page bytes / pool-info record bytes)
hash key shift           = ceil_log2(binned page bytes)
                         + ceil_log2(pools per address page)
maximum hash buckets     = round_up_pow2(address limit - address start)
                           >> hash key shift
initial hash bytes       = align_up(maximum hash buckets * bucket record bytes,
                                   binned allocation granularity)
```

For every modeled new small page or large backend allocation,
[`ReserveSyntheticAddress`][synthetic-address] hands out a binned-page-aligned
synthetic address and [`RecordMetadataAddress`][metadata-address] records the
corresponding key. The allocator advances monotonically and wraps to the
configured start when it reaches the limit. It does **not** track occupied
synthetic ranges to prevent overlap after wraparound.

The model counts one pool-info array per distinct key it sees. It also has
code for collision bucket entries and chunks. However, the current synthetic
addresses are kept inside the configured address range, and the key/bucket
geometry maps those in-range keys without the out-of-range collision pattern
the engine can encounter. Consequently, collision-chunk estimates cannot be
relied on to represent real process collisions. This limitation is important
even when the computed collision total is zero.

The final metadata total is the modeled initial hash table plus modeled
collision chunks plus modeled pool-info arrays. It excludes thread-cache TLS
metadata and platform metadata-allocator overhead. Synthetic placement also
means the number and timing of distinct keys need not match a real run.

### 7.10 Final summary construction

[`BuildSummaries`][build-summaries] traverses active bins, thread caches,
shared bundles, and active pages. For each bin it emits `FBinMetrics`.
Metadata totals and backend metadata requests are also finalized here.
It checks arithmetic and rejects a snapshot where computed total pool slot
capacity exceeds modeled reserved page bytes.

The summary traverses the final state; it does not retain every
intermediate state. `TotalAllocations` and backend operation counts are
cumulative, whereas live counts, slot counts, and page counts are final-state
values.

## 8. From an Insights trace to replay events

The adapter is separate from the core. Follow
[`ReplayTrace`][trace-replay] and
[`AppendTraceAllocation` / `SortTraceEvents`][trace-convert].

### 8.1 Provider query and filtering

1. Hold a shared reference to the analysis session. Under a session read
   scope, require completed analysis, obtain the duration and allocation
   provider.
2. Under a provider read lock, require an initialized provider with allocation
   events, validate its reported page size, and start an `AaB` query spanning
   time zero through the session duration.
3. Poll for result pages on the worker thread. While reading page contents,
   use the provider read lock.
4. Keep records whose root is system memory; exclude heap/backing and swap
   records and count exclusions.
5. Convert retained lifetimes to alloc/free events, sort by provider event
   index, reject duplicate indexes, and call `Replay`.
6. Cancel/release the query handle after polling and return either an
   explicit error or the result.

The query pages are not guaranteed to arrive in event order. Sorting by
provider index is therefore essential. Event indexes are scoped by root heap,
so retaining only the system-memory root avoids mixing unrelated index
sequences. Timestamp ties alone are not a safe ordering key.

The engine's [allocations-provider API][engine-provider] and
[Memory Insights query consumer][engine-query] show the provider interface
and usage pattern. The plugin does not add a custom engine analyzer.

### 8.2 Lifetime conversion

For a normal record, the adapter emits an allocation at its start index and,
if freed, a free at its end index with the freeing thread ID. An end index of
`MAX_uint32` means the provider record is still live. The conversion rejects
a free whose index is not later than its allocation. It rejects duplicate
event indexes after sorting and refuses event-array capacity overflow.

TraceServices may synthesize a zero-size, zero-alignment placeholder when
an allocation is missing, for example when it encounters a free without a
matching recorded allocation. The adapter:

- emits no fabricated allocation for that placeholder;
- retains its free, if the placeholder is freed, so replay can report an
  unmatched free when there is no modeled live allocation at that address;
- emits no event for a still-live placeholder; and
- reports the number of such provider records in the UI status.

This is an interpretation based on the provider's representation, not
recovery of the original allocation's size or alignment. Other nonzero-size
records with zero alignment are rejected with a detailed error. The engine
reference for missing-free placeholders is
[`FAllocationsProvider::FreeInternal`][engine-missing-free]; heap
mark/unmark processing can also create or propagate missing-allocation
placeholders.

The adapter sets no startup-completeness flag, so the resulting input is
incomplete by default. Some records can be excluded or unavailable even when
the trace analysis itself has completed.

### 8.3 Threading and UI lifetime

The UI snapshots the current profile, selected session, and target-memory
setting, then dispatches `ReplayTrace` to the thread pool. On subsequent
ticks, it consumes the future if ready. If the active session, profile
identity/settings, or committed memory setting changed, it clears the old
result and discards a pending stale result.

Only one replay is started from a given view while its future is pending.
Cancellation is not implemented. Closing/changing the view or changing
context does not interrupt the worker; do not assume resource usage stops
immediately. See [the UI replay methods][ui-replay].

## 9. Understanding results and accounting

### 9.1 Validity and global fields

[`FReplayResult`][result-api] provides:

| Field | Meaning |
|---|---|
| `bValid` | Replay reached the end and built its summaries without an error |
| `bComplete` | Reflects the caller's startup-completeness assertion; not a measured confidence score |
| `bOsSystemCallsSimulated` | False: the model does not simulate OS syscalls |
| `EngineRevision` | Model label `5.9.1`, not detected trace provenance |
| `LiveAllocations` | Final count of modeled live small plus large allocations |
| `LiveRequestedBytes` | Final sum of modeled live requested sizes |
| `LiveCapacityBytes` | Final small live slot capacity plus live large backend bytes |
| `PeakLiveRequestedBytes` | Highest global live requested total seen while replaying |
| `Bins`, `LargeAllocations` | Final per-bin metrics and separate large-allocation metrics |
| `Backend`, `Metadata`, `Diagnostics` | Modeled counters, estimate, and explanations/errors |

Do not sum per-bin peaks to infer a global peak; the current bin summary
does not provide per-bin peak series, and peaks could happen at different
times. `PeakLiveRequestedBytes` is the peak of requested workload bytes, not
the peak committed, resident, reserved, or backend memory.

### 9.2 Per-bin identities

For each [`FBinMetrics`][bin-metrics], the intended model relationships are:

```text
internal waste
  = live slot capacity - live requested bytes

total unused slots
  = pool-free slots + thread-cache-free slots + shared-recycler-free slots

total unused bin capacity
  = total unused slots * bin size

total pool slot capacity
  = live slot capacity + total unused bin capacity

pool reserved bytes
  = active pool-page count * modeled binned page size

pool page slack
  = pool reserved bytes - total pool slot capacity
```

These equations describe the model's accounting, not an assertion that
the engine reports identically named statistics. Pool page slack includes
space not represented as usable slots, including the header/rounding effect;
do not add it again on top of already counted reserved page bytes.

```text
One active modeled pool page
+----------------------------------------------------+
| live slots | free in thread/shared caches | pool free |
+----------------------------------------------------+
|              remaining page slack                  |
+----------------------------------------------------+
```

The diagram is conceptual. A cache-held free slot still belongs to a pool
page; cache and pool reserved bytes are **not** independent additive memory
categories.

`TotalAllocations` is cumulative for that bin. `LiveAllocations`,
`LiveRequestedBytes`, `LiveSlotCapacityBytes`, free slot counts,
`PoolPageCount`, and `PoolReservedBytes` describe the final snapshot.
`LargeAllocations` has separate live and cumulative fields, not pool slots.

### 9.3 Backend and metadata fields

`FBackendMetrics` records request/release counts and byte totals for small
pages and large allocations, plus modeled metadata requests and bytes.
Backend releases do not prove physical memory went back to the operating
system. The model does not reconstruct the engine's actual cached OS page
allocator state.

`FMetadataMetrics` reports `InitialHashTableBytes`,
`CollisionHashBucketBytes`, `PoolInfoArrayBytes`, `PoolInfoArrayCount`, and
their modeled sum. `bUsesSyntheticAddressPlacement` is true. Read
`UnmodeledComponents` and the diagnostic list before interpreting the total.

## 10. Comparison with engine MB2

This table tells a reviewer where to look, **not** that the two columns have
been proven identical. The engine references are pinned GitHub links outside
this repository; they require access to Epic's private engine repository.

| Topic | Engine reference | Simulation reference | Review focus |
|---|---|---|---|
| Standard bins and build variants | [MB2 size table][engine-bins], [MB2 limits][engine-limits] | [`Standard`][standard-config] | Correct table, 51 versus 48 bins, build-specific assumptions |
| Small/large decision | [MB2 `Malloc`][engine-malloc], [promotion helper][engine-promotion] | [`FindBin`][find-bin] | Boundary sizes, alignment rounding and naturally aligned candidate bins |
| Small pool miss and prefill | [MB2 small path][engine-small] | [`AllocateSmall`][allocate-small], [`PrefillThreadCache`][prefill] | Current slot handoff, same-page limits, cache capacity |
| Free bundles and recycler | [common free-list logic][engine-bundles], [MB2 free][engine-free] | [`FreeToThreadCache`][free-cache] | Freeing thread, bundle thresholds, recycler capacity, return timing |
| Page/header geometry | [engine page header][engine-pool-header], [new pool path][engine-new-pool] | [`CreatePoolPage`][create-page] | Header size, slot count, remaining slack, supported page sizes |
| Large allocation | [engine large path][engine-large] | [`AllocateLarge`][allocate-large] | Alignment, rounding, backend cache versus OS behavior |
| Pointer-to-pool metadata | [mapping][engine-mapping], [metadata allocation][engine-metadata] | [`InitializeMetadataGeometry`][metadata-init], [`RecordMetadataAddress`][metadata-address] | Structure sizes, key calculation, synthetic address/collision limitations |
| Windows x64 inputs | [platform memory constants][engine-windows] | [`Windows_x64`][windows-env] | Target provenance, page sizes, physical memory, address range |
| Incomplete allocation record | [provider unmatched-free handling][engine-missing-free] | [adapter conversion][trace-convert] | Placeholder provenance, omitted unknown state, warning interpretation |

The engine also has build flags, platform-specific behavior, concurrency,
cache lifecycle operations, and implementation details not all represented
in this model. A source comparison is useful for finding hypotheses and
differences; independent observed measurements are still needed to validate
the result.

### 10.1 Inline comparisons of the main paths

The following blocks are **original explanatory pseudocode**, not verbatim
Unreal Engine code and not runnable C++. Each block puts the relevant idea,
the model's behavior, and a concrete review question together so the reader
does not have to switch files to understand the high-level comparison. Use
the adjacent pinned links when inspecting exact details.

#### A. Size classification and alignment promotion

Engine references: [MB2 allocation dispatch][engine-malloc] and
[promotion helper][engine-promotion]. Model: [`FindBin`][find-bin].
Example test: [`TestAlignmentPromotionAndAggressiveBins`][test-alignment].

```text
ENGINE CONCEPT
  Ordinary small request?
    -> use an appropriate small pool.
  Otherwise, can a suitably aligned small pool accommodate it?
    -> promote to that pool.
  Otherwise
    -> use the large-allocation path.

SIMULATOR
  If size is within the active range and alignment is at most the standard:
    -> choose the first active bin large enough for the request.
  Otherwise:
    -> round the request up to the effective alignment;
    -> find an active bin that fits and is divisible by that alignment;
    -> if none qualifies, classify the request as large.
```

For example, the model places a 33-byte, 32-byte-aligned request in a
64-byte bin when that bin is active. The test checks that modeled placement;
it does not run the engine allocator. Review small-limit boundaries, the
requested versus effective alignment, and which bins are active.

#### B. Pool misses and thread-cache prefill

Engine reference: [MB2 small allocation path][engine-small]. Model:
[`AllocateSmall`][allocate-small] and [`PrefillThreadCache`][prefill].
Example test: [`TestPoolMissPrefillsThreadCache`][test-prefill].

```text
ENGINE CONCEPT
  A thread-cache lookup may satisfy the request.
  If it cannot, the small-pool path obtains a slot.
  When enabled, additional slots can be placed in the thread's free list
  so later requests do not need the same slow path.

SIMULATOR
  Try the allocating thread's modeled cache and the shared recycler.
  On a miss, obtain a slot from an active pool page or create a page.
  While prefill is enabled, room remains in the cache, and that page has
  free slots, move additional slots into the cache up to the configured limit.
  Account for the one slot assigned to the caller.
```

With a prefill limit of two and enough slots available, the model's focused
test expects one live slot and two cached free slots. The model uses a
deterministic abstract cache; it does not reconstruct every engine cache
lifecycle operation.

#### C. Bundles and a cross-thread free

Engine references: [common bundle handling][engine-bundles] and
[MB2 free path][engine-free]. Model: [`FreeToThreadCache`][free-cache].
Example test: [`TestCrossThreadFreeAndRecycler`][test-cross-thread].

```text
ENGINE CONCEPT
  Small freed slots can enter the current thread's free list.
  Full bundles may be passed to a shared recycler or returned to pools.

SIMULATOR
  Identify the allocation by its recorded address.
  Use the thread performing the free, not necessarily the allocating thread.
  Recycle or return an existing full modeled bundle when appropriate.
  Put the newly freed slot in that thread's partial modeled bundle.
```

For an allocation on thread 11 followed by a free on thread 22, the
simulator can let thread 22 reuse the slot. This depends on modeled cache
state, not on observed engine TLS contents.

There is a specific comparison to investigate: for a 64-byte bundle limit
and 48-byte slots, the engine checks the existing byte count before adding
the next slot, while the simulator computes a capacity using integer
division. The former can allow two slots before the next check; the latter
calculates one. This is a known model difference, not a validated match.

#### D. Pool-page capacity and return

Engine references: [page/free-block geometry][engine-pool-header] and
[new pool allocation][engine-new-pool]. Model:
[`CreatePoolPage`][create-page] and [`ReturnSlotsToPool`][return-slots].
Example test: [`TestCacheReturnsSlotsFromMultiplePages`][test-multi-page].

```text
ENGINE CONCEPT
  A small-pool page provides multiple same-size slots.
  Space for its free-block bookkeeping affects usable capacity.
  Returned free slots belong to their original pool page.

SIMULATOR
  Start with whole slots that fit in a modeled page.
  If those slots plus the configured header do not fit, subtract one slot.
  Track the owning page of every modeled slot.
  When a returned bundle contains slots from multiple pages, group them
  by owner and release a page in the model only when no taken slots remain.
```

For a 65,536-byte page, 16-byte slots, and the default 16-byte header, the
model obtains 4,095 slots and 16 bytes of remaining slack. Its configurable
header rule subtracts at most one slot; unusually large headers are a
known limitation.

#### E. Large requests and backend rounding

Engine references: [large allocation path][engine-large] and
[free path][engine-free]. Model: [`AllocateLarge`][allocate-large].
Example test: [`TestLargeBackendRequestAccounting`][test-large].

```text
ENGINE CONCEPT
  Large requests use the allocator's external/backend path.
  Size and alignment affect the amount requested from that backend.
  Backend caching and platform behavior affect what reaches the OS.

SIMULATOR
  Raise alignment to at least the configured standard alignment.
  Round the nonzero request size to that alignment.
  Round the result to the configured binned allocation granularity.
  Count one modeled backend request; count a modeled release on free.
```

The 70,000-byte example with 16-byte alignment and 4,096-byte granularity
produces 73,728 modeled backend bytes. Neither that count nor the release
counter proves how many operating-system calls actually occurred.

#### F. Pointer-to-pool metadata

Engine references: [pointer mapping][engine-mapping] and
[metadata allocation][engine-metadata]. Model:
[`InitializeMetadataGeometry`][metadata-init] and
[`RecordMetadataAddress`][metadata-address]. Example tests:
[`TestRepeatedMetadataKeys`][test-metadata-keys] and
[`TestEnvironmentChangesMetadataEstimate`][test-environment].

```text
ENGINE CONCEPT
  Pointer-derived indexes lead to pool metadata.
  Metadata storage and collision handling depend on actual address placement.

SIMULATOR
  Derive approximate record sizes and hash geometry from the configuration.
  Assign synthetic addresses to modeled backend allocations.
  Count modeled metadata arrays and collision chunks from synthetic keys.
  Report the sum as an estimate and disclose synthetic placement.
```

The model's synthetic placement remains in the configured address range, so
its collision estimate does not reproduce the engine's out-of-range
collision pattern. A zero collision total is not evidence that the actual
process had no collisions.

#### G. Missing allocations in trace data

Engine reference: [provider unmatched-free handling][engine-missing-free].
Adapter: [`AppendTraceAllocation`][trace-convert]. Example tests:
[`TraceEvents`][adapter-tests] and
[`TestUnknownFreeIsExplicit`][test-unknown-free].

```text
PROVIDER CONCEPT
  A free may arrive without a known earlier allocation.
  The provider can create a placeholder rather than recover unknown data.

ADAPTER AND SIMULATOR
  Do not fabricate the missing allocation's size or alignment.
  Preserve a free when the placeholder has one.
  Treat an unmatched free in an incomplete replay as a warning.
  Count placeholders and keep completeness unverified.
```

This explains why a provider's zero-alignment placeholder is not necessarily
an application allocation with a bad alignment. It also means the replay can
continue without claiming that the missing allocation's state was recovered.

## 11. Diagnostics, limitations, and review risks

### 11.1 Representative diagnostics

| Code or error | When it occurs | What to do |
|---|---|---|
| `partial_trace` | Input does not assert startup coverage | Treat live counts and derived state as incomplete |
| `unmatched_free` | A free has no matching modeled allocation | For incomplete input, inspect capture coverage; for claimed complete input, replay fails |
| `os_operations_abstracted` | Added on replay construction | Do not label backend request counts as syscalls |
| `synthetic_metadata_addresses` | Added on replay construction | Do not interpret metadata addresses or collisions as observed process placement |
| `cache_lifecycle_assumptions` | Added on replay construction | Consider missing flushes, trims, and thread lifecycle |
| `metadata_scope` | Added on replay construction | Account for metadata components not modeled |
| `invalid_event_alignment` | Allocation alignment is zero or not a power of two | Fix the input or investigate provider conversion; do not invent an alignment |
| `event_order` | Sequence does not strictly increase | Repair the event stream; do not sort by timestamp alone |
| `duplicate_live_address` | An address is allocated again before its modeled free | Inspect trace reconstruction, filtering, and event ordering |
| `pool_container_limit` | Accumulated slot/page records exceed supported container indexes | Use a smaller workload or improve representation |
| `synthetic_address_exhausted` | An abstract backend allocation cannot fit in the configured synthetic address span | Recheck scenario geometry and allocation size |
| `metric_overflow` and other overflow codes | A checked calculation exceeds its supported range | Treat the result as invalid; inspect the specific diagnostic |
| Provider placeholder count | Zero-size/zero-alignment missing-allocation records encountered by the adapter | These are omitted as allocations; missing live state remains unknown |

The UI shows the first eight simulator diagnostics and a count of the
remainder. The full `FReplayResult.Diagnostics` is a `TArray64` and may be
much larger for incomplete traces with many unmatched frees.

### 11.2 Known limitations worth reviewing first

1. **No parity oracle yet.** The current tests check modeled expectations and
   invariants, not a side-by-side run of instrumented engine MB2.
2. **Trace provenance is assumed.** Windows, version, allocator, profile,
   and target memory are not proven by a successful replay.
3. **Incomplete startup state.** Missing allocations, free events, cache
   contents, and prior page ownership cannot be reconstructed exactly.
4. **Missing lifecycle transitions.** Thread cache creation/destruction,
   flushes, trims, forks, and other non-alloc/free behavior are not inferred.
5. **Concurrency is linearized.** Provider indexes define replay order, but
   internal scheduling and synchronization are not modeled.
6. **Realloc is not a first-class operation.** Provider-produced pairs do
   not establish all in-place/moving/failed realloc semantics.
7. **Backend and OS differ.** Actual cached-page behavior, HAL behavior,
   committed/resident memory, and syscall counts are not modeled.
8. **Metadata is synthetic.** Address placement can wrap without occupancy
   tracking, and the collision estimate has the in-range limitation described
   above.
9. **Pool header generality is limited.** The model subtracts at most one
   slot, so unusual custom header settings may overstate capacity.
10. **Bundle byte threshold differs in a non-divisible case.** See the
    explicit 64-byte/48-byte example above.
11. **Scalability and cancellation.** The adapter materializes and sorts
    events; the simulator retains slot/page records, and replay cannot be
    cancelled from the UI.
12. **No time-series output.** A final snapshot and one global requested-byte
    peak do not support all graphs or optimizer objectives.

The model labels itself `5.9.1`; check the actual engine revision, target
platform, and allocator build settings separately. In particular, running
the model under an arbitrary profile is a hypothetical exercise, not proof
that a stock engine can be configured with that profile.

## 12. Tests and how to run them

### 12.1 What is currently covered

The registered automation test
`MallocBinnedInsights.Simulation.Replay` calls the individual synthetic cases
in [SimulationTests.cpp][sim-tests]. They share small, deliberately chosen
configurations so that counters are easy to calculate:

| Test | Main behavior checked |
|---|---|
| [`TestBinAccountingAndReuse`][test-reuse] | Size-class accounting, same-thread cache reuse, final global totals |
| [`TestAlignmentPromotionAndAggressiveBins`][test-alignment] | Alignment promotion, aggressive table, large classification |
| [`TestRuntimeBinTableChangesPlacement`][test-custom-bins] | An alternate bin table changes modeled placement |
| [`TestCrossThreadFreeAndRecycler`][test-cross-thread] | Freeing thread can reuse a slot allocated by another thread |
| [`TestPoolMissPrefillsThreadCache`][test-prefill] | Extra slots are prefetched on a pool miss |
| [`TestPoolPrefillAndSharedRecyclerAccounting`][test-recycler] | Local prefill, recycler bundles, and page retention |
| [`TestCacheReturnsSlotsFromMultiplePages`][test-multi-page] | A returned bundle releases slots from multiple owning pages |
| [`TestLargeBackendRequestAccounting`][test-large] | Large request size, release, and non-syscall status |
| [`TestUnknownFreeIsExplicit`][test-unknown-free] | Partial versus supposedly complete streams, full-width sequence diagnostic |
| [`TestRepeatedMetadataKeys`][test-metadata-keys] | Reusing metadata keys does not duplicate pool-info arrays |
| [`TestEnvironmentChangesMetadataEstimate`][test-environment] | Address span changes the modeled initial metadata size |
| [`TestPowerOfTwoBoundaries`][test-power-two] | Rounding/overflow boundaries and invalid alignment |
| [`TestCheckedAlignmentBoundaries`][test-checked-alignment] | Arbitrary-granularity rounding and overflow handling |
| [`TestInvalidEventOrderIsRejected`][test-order] | Duplicate event sequences are rejected |

The [Insights test file][adapter-tests] additionally covers temporary profile
editing and sample-card ordering; module integration; conversion, sorting,
placeholder and unknown-alignment behavior; and an opt-in active-trace
replay. `ActiveTrace` logs a skip and returns success unless the explicit
`-MallocBinnedTestActiveTrace` flag is present. Do not count that skipped
case as real-trace validation.

An automated replay has completed successfully on one locally supplied memory
trace after handling provider placeholders. This establishes that this input
could be processed, not that every metric agrees with engine internals or
that other traces are supported. Human review and independent parity
validation remain pending.

### 12.2 Build

Example PowerShell for an engine source checkout on Windows. Set the paths
for your machine:

```powershell
$EngineRoot = 'D:\UnrealEngine\Engine'
$PluginRoot = Join-Path $EngineRoot 'Plugins\MallocBinnedInsights'
& (Join-Path $EngineRoot 'Build\BatchFiles\Build.bat') `
    UnrealInsights Win64 Development `
    "-Plugin=$PluginRoot\MallocBinnedInsights.uplugin" `
    -WaitMutex -NoHotReloadFromIDE
```

This builds the Insights target with the plugin. It does not modify the
engine source. Check the build's reported result and exit code.

### 12.3 Run the plugin automation suite

Unreal Insights automation needs an opened trace. This example uses the
engine's bundled viewer trace to start the runner; it is **not** a substitute
for a representative memory-allocation trace:

```powershell
$EngineRoot = 'D:\UnrealEngine\Engine'
$Insights = Join-Path $EngineRoot 'Binaries\Win64\UnrealInsights.exe'
$Trace = Join-Path $EngineRoot 'Source\Programs\AutomationTool\Insights\Resources\ViewerMode.utrace'
$Log = Join-Path $env:TEMP 'MallocBinnedInsights-tests.log'
$Arguments = @(
    '-InsightsTest', '-NoUI', '-AutoQuit', '-unattended', '-nosplash',
    "-OpenTraceFile=`"$Trace`"",
    "-ABSLOG=`"$Log`"",
    '-ExecOnAnalysisCompleteCmd="Automation RunTests MallocBinnedInsights;Quit"'
)
$Process = Start-Process -FilePath $Insights -ArgumentList $Arguments -PassThru
$Process.WaitForExit()
Select-String -Path $Log -Pattern 'Test Completed\. Result=|Skipped:'
```

Inspect the individual test result lines, not just the process exit code.
The bundled-trace run should report the regular tests as successful and
explicitly skip `ActiveTrace` without its opt-in flag.

### 12.4 Run against a memory trace

Use the same runner, replacing `$Trace` with the full path of a completed,
memory-enabled `.utrace`, adding `-MallocBinnedTestActiveTrace`, and changing
the automation command to:

```text
Automation RunTests MallocBinnedInsights.Simulation.ActiveTrace;Quit
```

The test checks that replay succeeds, that records/events were produced, and
that completeness was not assumed. It does not compare the values to an
independent allocator measurement. Keep trace data local and choose a trace
whose provenance you are authorized to inspect.

## 13. Suggested human review

For a careful top-to-bottom review, consider this order:

1. **API:** Read [Simulation.h][sim-api]. Check that each input has a clear
   provenance and that result fields do not promise OS measurements.
2. **Synthetic walkthrough:** Step through
   [`TestBinAccountingAndReuse`][test-reuse] and manually verify the table in
   section 5.
3. **Selection boundaries:** Compare [`FindBin`][find-bin] against the
   [engine decision and promotion paths][engine-malloc], including zero
   size, threshold, aggressive builds, and alignment boundaries.
4. **Caches and pages:** Follow one slot from page to caller, across a
   cross-thread free, through a full bundle, and back to its original page.
   Compare the model's bundle capacity with [engine bundle logic][engine-bundles].
5. **Backend/metadata:** Verify what is counted at each boundary, including
   initial metadata on an empty input, synthetic placement, wraparound,
   collisions, and the absence of OS-page-cache simulation.
6. **Trace provenance:** Check filtering, time interval, event indexes,
   duplicate detection, placeholder conversion, and the completeness flag
   in [the adapter][trace-adapter].
7. **Presentation:** Confirm snapshot values are visibly separate from
   sample graphs/cards and that stale results and errors are understandable.
8. **Independent validation:** Design controlled engine workloads and
   collect independently observed bin, pool, cache, backend, and metadata
   statistics. State tolerances per metric and compare several workloads,
   platforms, and build configurations before claiming parity.

Questions particularly worth answering in a follow-up validation effort:

- Does a captured allocation correspond to MB2 in the target build, and was
  tracing active before relevant allocations?
- Are engine bundle thresholds and recycle timing reproduced for every bin
  size, including sizes that do not divide the byte threshold?
- Are page release, page-cache retention, and thread lifecycle events
  independently observable?
- Which metadata structures and addresses can be measured, rather than
  inferred from synthetic placement?
- Which discrepancies are deliberate approximations, bugs, unsupported
  scenarios, or missing trace information?

## 14. Glossary

- **Allocation identity:** The trace address used to associate an alloc with
  a free; it is not the model's synthetic backend address.
- **Bin / size class:** A configured slot size used for small requests.
- **Slot:** One modeled block of a bin's size within a pool page.
- **Pool page:** A modeled backend-sized page containing slots of one bin.
- **Thread cache:** Per-thread, per-bin partial and full bundles of free slots.
- **Recycler:** Per-bin shared store for full free-slot bundles.
- **Backend request:** A modeled request at the allocator's backend boundary,
  not necessarily a platform call or syscall.
- **Internal waste:** Live slot capacity minus live requested bytes.
- **Page slack:** Modeled reserved page bytes not accounted for by usable
  slot capacity.
- **Provider placeholder:** A zero-size/zero-alignment provider record used
  for unknown allocation state; not a real zero-alignment request.
- **Complete input:** A caller claim that the stream covers allocator startup,
  not a conclusion inferred by `Replay`.
- **Synthetic address:** A model-generated address-like value used only for
  metadata placement estimates.

<!-- Repository links -->
[sim-api]: ../../../Source/MallocBinnedSimulation/Public/MallocBinnedSimulation/Simulation.h
[event-api]: ../../../Source/MallocBinnedSimulation/Public/MallocBinnedSimulation/Simulation.h#L9
[config-api]: ../../../Source/MallocBinnedSimulation/Public/MallocBinnedSimulation/Simulation.h#L68
[bin-metrics]: ../../../Source/MallocBinnedSimulation/Public/MallocBinnedSimulation/Simulation.h#L94
[result-api]: ../../../Source/MallocBinnedSimulation/Public/MallocBinnedSimulation/Simulation.h#L161
[sim-build]: ../../../Source/MallocBinnedSimulation/MallocBinnedSimulation.Build.cs
[sim-core]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp
[bundle-capacity]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L59
[replay-entry]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L1007
[sim-state]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L919
[initialize]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L188
[metadata-init]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L277
[process-alloc]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L327
[find-bin]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L358
[allocate-small]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L394
[allocate-large]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L440
[process-free]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L479
[take-cache]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L554
[prefill]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L579
[push-partial]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L603
[free-cache]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L620
[create-page]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L678
[return-slots]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L722
[synthetic-address]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L765
[metadata-address]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L790
[build-summaries]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L813
[windows-env]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L962
[standard-config]: ../../../Source/MallocBinnedSimulation/Private/Simulation/5.9.1/Simulation.cpp#L987
[sim-tests]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp
[test-reuse]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L30
[test-alignment]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L61
[test-custom-bins]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L89
[test-cross-thread]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L109
[test-prefill]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L133
[test-recycler]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L150
[test-multi-page]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L178
[test-large]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L206
[test-unknown-free]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L226
[test-metadata-keys]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L253
[test-environment]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L268
[test-power-two]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L285
[test-checked-alignment]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L320
[test-order]: ../../../Source/MallocBinnedSimulation/Private/Tests/SimulationTests.cpp#L345
[trace-header]: ../../../Source/MallocBinnedInsights/Private/Trace/MallocBinnedTraceReplay.h
[trace-adapter]: ../../../Source/MallocBinnedInsights/Private/Trace/MallocBinnedTraceReplay.cpp
[trace-convert]: ../../../Source/MallocBinnedInsights/Private/Trace/MallocBinnedTraceReplay.cpp#L15
[trace-replay]: ../../../Source/MallocBinnedInsights/Private/Trace/MallocBinnedTraceReplay.cpp#L86
[ui]: ../../../Source/MallocBinnedInsights/Private/Views/SMallocBinnedInsights.cpp
[ui-replay]: ../../../Source/MallocBinnedInsights/Private/Views/SMallocBinnedInsights.cpp#L369
[view-model]: ../../../Source/MallocBinnedInsights/Private/ViewModels/MallocBinnedInsightsViewModel.cpp
[adapter-tests]: ../../../Source/MallocBinnedInsights/Private/Tests/MallocBinnedInsightsProfileTests.cpp
[design]: ../plan/README.md

<!-- Epic Games' GitHub repository requires an authorized linked account. -->
[engine-revision]: https://github.com/EpicGames/UnrealEngine/commit/0ffb65576301015e6e87961c2a6cf41e95a20344
[engine-bins]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Private/HAL/MallocBinned2.cpp#L49
[engine-limits]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Public/HAL/MallocBinned2.h#L24
[engine-malloc]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Private/HAL/MallocBinned2.cpp#L567
[engine-small]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Private/HAL/MallocBinned2.cpp#L591
[engine-large]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Private/HAL/MallocBinned2.cpp#L721
[engine-free]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Private/HAL/MallocBinned2.cpp#L867
[engine-new-pool]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Private/HAL/MallocBinned2.cpp#L393
[engine-pool-header]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Public/HAL/MallocBinned2.h#L110
[engine-bundles]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Public/HAL/MallocBinnedCommon.h#L300
[engine-mapping]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Public/HAL/MallocBinnedCommon.h#L207
[engine-metadata]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Public/HAL/MallocBinnedCommon.h#L648
[engine-promotion]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Public/HAL/MallocBinnedCommon.h#L869
[engine-windows]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Runtime/Core/Private/Windows/WindowsPlatformMemory.cpp#L422
[engine-provider]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Developer/TraceServices/Public/TraceServices/Model/AllocationsProvider.h
[engine-query]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Developer/TraceInsights/Private/Insights/MemoryProfiler/Widgets/SMemAllocTableTreeView.cpp#L452
[engine-missing-free]: https://github.com/EpicGames/UnrealEngine/blob/0ffb65576301015e6e87961c2a6cf41e95a20344/Engine/Source/Developer/TraceServices/Private/Model/AllocationsProvider.cpp#L1791
