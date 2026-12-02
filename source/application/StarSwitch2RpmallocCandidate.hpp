#pragma once
#include <cstddef>
#include <cstdint>
namespace Star::RpmallocCandidate {
struct Backing {
  uint64_t current=0,peak=0,maps=0,releases=0,partial=0,rejected=0,errors=0,active=0;
};
// Single-threaded explicit lifecycle; all workers must exit before shutdown.
bool initialize();
void shutdown();
void enter();
void leave();
void* allocate(size_t);
void* zero(size_t,size_t);
void* resize(void*,size_t);
void* aligned(size_t,size_t);
void release(void*);
Backing backing();
struct MemoryFailureSnapshot {
  Backing backing;
  uint64_t budget=0,slotsUsed=0,slotsCapacity=0;
  uint64_t budgetRejected=0,sdkRejected=0,slotsRejected=0,ownershipRejected=0,overflowRejected=0,injectedRejected=0;
  uint64_t sdkBackingBytes=0,partialRetainedBytes=0,partialRetainedPeak=0,partiallyRetiredMappings=0,partialAccountingErrors=0;
  uint64_t mapSpans=0,unretiredBytes=0,mostlyRetiredBackingBytes=0;
  // Retired percentage: zero, (0,25), [25,50), [50,75), [75,100), 100.
  uint64_t retiredBuckets[6]{};
  bool partialTracking=false;
  bool reusableSpans=false;
  bool available=false;
};
MemoryFailureSnapshot memoryFailureSnapshot() noexcept;
#ifdef STAR_GAME_ALLOCATOR_HOST
bool testPartialMappingAccounting();
#endif
// Failure path only: bounded, recursion guarded, with no engine logging/formatting.
void reportMemoryFailure(char const* reason,size_t requested,size_t alignment=0,size_t backingBytes=0,size_t chargedBytes=0) noexcept;
void rejectNewBacking(bool);
// Game backend only: no arbitrary-pointer header reads or metadata mutex.
bool initializeForGame(size_t budget);
bool owns(void const*) noexcept;
}
