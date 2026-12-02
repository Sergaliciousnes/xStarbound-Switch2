# Switch 2 allocation failure diagnostics

Release builds disable dedicated memory captures and the memory overlay.
Enable `STAR_SWITCH2_MEMORY_FAILURE_LOG=ON` to write the failure log,
`STAR_SWITCH2_WORLD_MEMORY_PROFILE=ON` for snapshots, and
`STAR_SWITCH2_MEMORY_OVERLAY=ON` for the on-screen memory readings.
All three default OFF; the FPS display stays enabled independently.

With failure diagnostics enabled, the game writes `sdmc:/xstarbound-memory-failures.log` only when allocations
fail. The same records go to stderr as a fallback if opening that log fails.
Reports use fixed stack storage and raw writes, avoid the engine logger, guard
against recursion, and retain the first 32 events followed by powers of two.
The dedicated file appends across launches. No periodic allocation profiling
or successful-allocation recording is enabled.

Records distinguish the requested game allocation from the rounded SDK backing
allocation. Backing failure reasons include `backing-budget`,
`mapping-table-full`, `sdk-backing-memalign`, `ownership-table-registration`,
and size overflow. Budget, charged/peak backing bytes, mapping counts and
capacities, rejection counters, ownership errors, and thread heap counts help
separate the causes. `injected-backing-rejection` is used by allocator tests.

On the console, records include the system tick, thread ID, process memory
limit/usage and SDK heap total/free measurements. SDK free space is a **lower
bound**, not the largest available contiguous allocation. Process usage includes
heap reservation and is not the game's live allocation count. A busy snapshot
lock produces `snapshot=0`; do not interpret its zero counters as actual usage.
The game backing budget is 6 GiB, increased from 4 GiB after
diagnostics confirmed budget rejection while the SDK still reported about
3.9 GiB free. This is an allocation ceiling, not a physical RAM limit or an
upfront reservation. The release retains typed memory-error save-recovery guards
even when the dedicated captures are compiled out.

The bottom-right overlay samples twice per second. `Backing` shows reserved
game allocator backing against that budget, including allocator overhead and
retained spans, rather than live object bytes. `SDK free` shows the SDK heap's
free-space lower bound. The overlay uses cached text and a non-blocking backing
snapshot so it does not wait for the allocator's metadata lock on the render
thread. These readings are separate from the console's total physical RAM.

`StarException` preserves typed allocation-failure information when wrapping a
`std::bad_alloc` or `MemoryException`. World recovery rethrows those failures
before renaming saved worlds or attempting replacement generation. This covers
celestial, ship, persistent/temporary instance and system loads. Entity loading
also propagates memory failure instead of silently omitting the saved entity.
Existing non-memory recovery remains in place. This prevents those deliberate
recovery actions; it does not guarantee that an exhausted process can continue
running, or reverse writes already performed before a failure.

For a reproduction, back up `storage`, preserve existing `.fail` files, and
record the planet, mod list and whether it fails immediately or after travel.
After quitting, collect `xclient.log`, `xstarbound-startup.log`,
`xstarbound-stderr.log` and `xstarbound-memory-failures.log` if present.
If no allocations fail, the dedicated failure log may not be created.

The `xallocator-routing-test_nro` target tests budget rejection, realloc
preservation and allocator lifecycle behavior. `xmemory-error-test_nro` tests
typed/wrapped error classification and the recovery guard using disposable
fixture files, without opening game saves. Their logs are
`sdmc:/xstarbound-rpmalloc-routing.log` and
`sdmc:/xstarbound-memory-policy-test.log` respectively.

## World retention snapshots

The opt-in `STAR_SWITCH2_WORLD_MEMORY_PROFILE=ON` build writes
`sdmc:/xstarbound-world-memory.log`. It samples before/after planet load or
initial generation, after world setup and ship arrival, around unload, every
15 seconds on the client, and 30/90 seconds after the latest unload. A weak
reference distinguishes a destroyed world from one still referenced elsewhere.
The profiler does not force cache eviction, garbage collection or world cleanup.
The 6 GiB budget and allocator cache settings stay unchanged.

`partial-retained` is the amount rpmalloc reported for partial decommit that
our malloc-backed adapter must retain until its complete mapping is released.
It is measured from callbacks, not inferred from resident memory or the peak.
`partial-mappings` counts affected mappings; `partial-errors` should remain zero.
`sdk-backing` counts completed rounded SDK backing allocations. `charged` also
includes our conservative mapping overhead and reservations still in flight.

`global-span-cache` is the allocator's global cache. The two `current-thread`
cache readings are sampled only on their owning thread; they do not cover other
live threads. Full per-allocation rpmalloc statistics remain disabled. These
cache readings and backing measurements are not one atomic snapshot and must
not be subtracted to invent an exact live-allocation count.

Assets are sampled under a non-blocking cache lock, without refreshing access
times. Counts cover cached entries, persistence, queues and types. Image bytes
are deduplicated by image object using fixed scratch storage for 8192 images;
`image-payload-complete=0` marks a truncated lower bound. Raw-byte capacities are
an entry sum, not a deduplicated total. JSON/audio/font payloads, metadata, Lua
VMs, GPU memory and other owners remain unmeasured. Busy snapshots are marked
unavailable rather than reported as zero. Sampling does not walk other threads'
heaps or enable detailed allocation timing.

Repeat the same route, then return to the ship and wait at least 90 seconds
without pausing to capture delayed samples. Preserve both the full game log
and the world-memory log. To summarize on the PC:

```sh
python scripts/switch2/analyze_world_memory.py /path/to/xstarbound-world-memory.log
```

### Backing-group comparison and script caches

`STAR_SWITCH2_RPMALLOC_MAP_SPANS` defaults to 16 (1 MiB groups of 64 KiB
spans). The experimental value 4 uses 256 KiB groups; large requests can
still require larger mappings. It also increases the mapping table from
8192 to 32768 entries (about 768 KiB extra metadata). The ownership table,
6 GiB ceiling and allocator cache policies stay unchanged. Each mapping is
still conservatively charged an additional 64 KiB, so compare `sdk-backing`
as well as `charged`; more small mappings increase this accounting overhead.
Smaller groups may reduce pinned memory while increasing map/SDK-allocation
cost. This is an experiment, not the production default.

The log records `map-spans`, mapping table usage/capacity, counts grouped by
retired percentage, and the SDK backing in mappings with at least 75% retired.
`unretired-backing` includes active spans, cached spans, reserves and allocator
metadata; it is **not** live application payload. Mostly retired mappings
cannot safely be freed while their remaining spans are still owned by rpmalloc.

Lua measurements now cover:

- `.lua` / `.pluto` source bytes in the asset byte cache (entry sums).
- Per-`LuaRoot` serialized script entries, payload and ByteArray capacities.
- Shared compiled-script caches, including source/code payload kept by the
  statistics cache even between temporary LuaRoot instances.
- Built-in bootstrap bytecode: published bytes and its fixed BSS capacity
  (three 128 KiB buffers plus publication metadata).

Registry and cache reads use try-locks. Busy or overflowing registries mark
the result unavailable or a lower bound through the corresponding flags/counts.
Registration/removal occurs only on cache lifetime events; no Lua allocation
hooks or instruction timing are enabled. Live VM tables, closures, strings,
GC state, C++ metadata and source held by other owners remain unmeasured.
The Pluto filesystem parser cache is disabled in this tree; these measurements
do not count a disk bytecode cache. No script eviction/GC behavior is changed.

For a comparison, launch each NRO separately with the same mods, character and
route. Use a planet already generated for both runs to reduce world-generation
differences. Return to the ship and wait unpaused about two minutes after the
previous world unloads; then save and quit. Preserve each full world-memory log
separately and note FPS/hitches. A second lap over the same route helps show
whether backing stabilizes and whether previously cached scripts are reused.

### Live-owner measurements (version 3)

This diagnostic returns to the standard 16-span / 1 MiB backing groups.
It adds copied owner-thread measurements to the same world-memory records:

- `lua-vm-bytes`: most recent Lua GC-accounted bytes across live LuaEngines.
  Each owner publishes at creation and at most once per second after a top-level
  script call or an existing explicit GC call. No extra GC is requested and no
  Lua allocation hooks, instruction tracing or other-thread VM reads are added.
- `lua-gc-bytes` / `lua-gc-secondary`: after/before the last sampled existing
  explicit GC call, respectively. These are asynchronous historical pairs,
  not a simultaneous reading of all VMs. Automatic Lua GC is not intercepted.
- `texture-images-bytes`: CPU image payload referenced by asset texture groups'
  deduplication maps, sampled on their rendering thread every 15 seconds during
  normal cleanup. Unique within each group, but shared images can appear in
  several groups and in the asset cache. This is not GPU residency.
- `client-tiles-bytes` / `server-tiles-bytes`: loaded sector count times the
  actual sector-array struct size, sampled by the world owner every 15 seconds.
  This excludes sector-index grids, dynamic per-tile data, entities and scripts.
  `server-tiles-secondary` is the RAM-backed working database's buffer capacity;
  disk-backed databases contribute zero to this field.
- `db-bytes`: aggregate committed-block read-cache payload, collected under
  try-locks. Entries/budgets/busy/overflow counts accompany it. Database index
  caches, uncommitted writes and general metadata remain unmeasured.
- `encoded-audio-capacity` / `pcm-audio-capacity`: asset-cache audio payload
  capacities, summed per entry. They exclude decoder state, audio working
  buffers and streams retained elsewhere; shared payloads may be counted twice.

Owner records are removed when the owner is destroyed, and client tile records
are removed when its world is cleared. The logger never dereferences owner
pointers. `*-owners`, `*-entries`, `*-oldest-ms` and `*-stale` report scope and
freshness; stale means older than 30 seconds, not that memory has been freed.
Inactive owners can keep stale last-known readings. `retained-snapshot=0` means
the registry was busy. Skipped publications and capacity-overflow events are
recorded separately; a nonzero overflow means coverage may be incomplete.
The fixed registry holds 1024 owner records and uses no per-publication memory
allocation. Publication uses try-locks; destruction only locks this metadata.

These figures overlap and are not an accounting identity. They are intended
to identify a large owner category before changing its retention policy. JSON
containers, general C++ ownership/metadata, GPU allocations and other caches
remain outside this measurement. Use the same route and wait unpaused on the
ship for at least two minutes, then include a save/quit back to the title screen
and wait another 30 seconds before exiting to capture remaining owners.

### Reusable overflow-span experiment

`STAR_SWITCH2_REUSABLE_SPANS=ON` enables rpmalloc's existing
`ENABLE_UNLIMITED_CACHE=1` global overflow list. It now defaults ON after
four console sessions totaling about 89 minutes showed zero retired backing
and improved repeated-travel reuse. This keeps
overflow spans available to later compatible allocations instead of retiring
them through a partial-unmap callback that our SDK-backed adapter cannot
physically release. `DISABLE_UNMAP` stays off; huge allocations can still be
returned through their whole-mapping path. No vendor algorithm is replaced.

The word "unlimited" refers to the global span-cache entry count, not process
memory. The same 6 GiB backing ceiling, 1 MiB backing groups, ownership table,
mapping-table limits and allocation failure handling remain in force. Cached
memory can stay high and different span-size demands may still need fresh
backing; this is not a guarantee that all free memory can satisfy every request.
An increased `global-span-cache` alongside reduced `partial-retained` is an
expected result. Judge repeated-route backing growth and FPS/hitches rather
than requiring the overlay to return to its menu baseline.

Every new snapshot reports `reusable-spans=1` in this build. Detailed allocation
statistics remain disabled. Global cache sampling walks the overflow list while
holding its normal per-size cache lock; it occurs at snapshot cadence, not on
each allocation, and could add diagnostic overhead with a very large cache.

Host tests exercise both cache modes with 6000 single-span blocks, beyond the
fixed 3200-span global cache limit, then reject new backing and repeat the burst.
A second workload retains one block out of every sixteen to check that reused
spans preserve adjacent live data and avoid stranded partial mappings. Existing
cross-thread ownership, TLS exit, budget/failure/realloc and save-recovery tests
also run. Full allocator finalization must return all backing in these fixtures.
The game itself keeps its established process-lifetime allocator lifecycle.
