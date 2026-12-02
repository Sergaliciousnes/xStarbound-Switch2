#include "../application/StarSwitch2RpmallocCandidate.hpp"
#include "../extern/rpmalloc-switch2/rpmalloc.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <mutex>
#include <new>
#include <malloc.h>
namespace Star::RpmallocCandidate {
namespace {
constexpr size_t Alignment=65536,OwnerSlots=262144;
#ifndef STAR_SWITCH2_RPMALLOC_MAP_SPANS
#define STAR_SWITCH2_RPMALLOC_MAP_SPANS 16
#endif
constexpr size_t MapSpans=STAR_SWITCH2_RPMALLOC_MAP_SPANS;
static_assert(MapSpans==4 || MapSpans==16,"Supported backing groups: 4 or 16 spans");
// 6 GiB / (256 KiB + 64 KiB charge) needs up to 19661 slots. Keep margin.
constexpr size_t MappingSlots=MapSpans==4?32768:8192;
struct Mapping {void* base=nullptr;size_t requested=0,rounded=0,partialBytes=0;};
struct State {
  std::array<Mapping,MappingSlots> mappings{};
  std::array<std::atomic<uintptr_t>,OwnerSlots> owners{};
  std::mutex mutex;Backing stats;size_t budget=0;bool reject=false,initialized=false;
  MemoryFailureSnapshot failures;
};
// Intentionally process-lifetime SDK storage, also during static destruction.
std::atomic<State*> state{nullptr};
size_t hash(uintptr_t key){return ((key>>16)*uintptr_t(11400714819323198485ULL))&(OwnerSlots-1);}
bool insert(State& s,uintptr_t key){
  size_t tomb=OwnerSlots;
  for(size_t n=0;n<OwnerSlots;++n){auto index=(hash(key)+n)&(OwnerSlots-1);auto k=s.owners[index].load(std::memory_order_relaxed);
    if(k==key)return false;
    if(k==1&&tomb==OwnerSlots)tomb=index;
    if(!k){s.owners[tomb==OwnerSlots?index:tomb].store(key,std::memory_order_release);return true;}}
  if(tomb<OwnerSlots){s.owners[tomb].store(key,std::memory_order_release);return true;}return false;
}
bool erase(State& s,uintptr_t key){
  for(size_t n=0;n<OwnerSlots;++n){auto& slot=s.owners[(hash(key)+n)&(OwnerSlots-1)];auto k=slot.load(std::memory_order_relaxed);if(!k)return false;if(k==key){slot.store(1,std::memory_order_release);return true;}}return false;
}
void backingFree(void* p){
#ifdef _WIN32
  _aligned_free(p);
#else
  std::free(p);
#endif
}
void* map(size_t bytes,size_t* offset){
  auto& s=*state.load(std::memory_order_acquire);
  if(bytes>SIZE_MAX-(Alignment-1)){
    {std::lock_guard<std::mutex> guard(s.mutex);++s.stats.rejected;++s.failures.overflowRejected;}
    errno=ENOMEM;reportMemoryFailure("backing-size-overflow",bytes,Alignment);return nullptr;
  }
  size_t rounded=(bytes+Alignment-1)&~(Alignment-1),charged=rounded+Alignment,slot=s.mappings.size();
  char const* failure=nullptr;
  {std::lock_guard<std::mutex> guard(s.mutex);
    if(s.reject){failure="injected-backing-rejection";++s.failures.injectedRejected;}
    else if(charged<rounded){failure="backing-size-overflow";++s.failures.overflowRejected;}
    else if(s.stats.current>s.budget||charged>s.budget-s.stats.current){failure="backing-budget";++s.failures.budgetRejected;}
    else {
      for(size_t i=0;i<s.mappings.size();++i)if(!s.mappings[i].requested){slot=i;break;}
      if(slot==s.mappings.size()){failure="mapping-table-full";++s.failures.slotsRejected;}
    }
    if(failure)++s.stats.rejected;
    else {s.mappings[slot].requested=bytes;s.mappings[slot].rounded=rounded;s.stats.current+=charged;s.stats.peak=std::max(s.stats.peak,s.stats.current);}}
  if(failure){errno=ENOMEM;reportMemoryFailure(failure,bytes,Alignment,rounded,charged);return nullptr;}
  // The entire SDK allocation is rounded to ownership-cell boundaries, so its
  // last cell cannot also contain an unrelated live SDK allocation.
#ifdef _WIN32
  void* p=_aligned_malloc(rounded,Alignment);
#else
  void* p=::memalign(Alignment,rounded);
#endif
  bool registered=p!=nullptr;
  {std::lock_guard<std::mutex> guard(s.mutex);size_t done=0;
    if(p)for(;done<rounded;done+=Alignment)if(!insert(s,reinterpret_cast<uintptr_t>(p)+done)){registered=false;++s.stats.errors;break;}
    if(!registered){for(size_t n=0;n<done;n+=Alignment)erase(s,reinterpret_cast<uintptr_t>(p)+n);s.mappings[slot]={};s.stats.current-=charged;++s.stats.rejected;
      if(p)++s.failures.ownershipRejected;else ++s.failures.sdkRejected;}
    else{s.mappings[slot].base=p;++s.stats.maps;++s.stats.active;}}
  if(!registered){failure=p?"ownership-table-registration":"sdk-backing-memalign";if(p)backingFree(p);errno=ENOMEM;reportMemoryFailure(failure,bytes,Alignment,rounded,charged);return nullptr;}*offset=0;return p;
}
void unmap(void* address,size_t size,size_t offset,size_t bytes){
  auto& s=*state.load(std::memory_order_acquire);
  if(!bytes){
    std::lock_guard<std::mutex> guard(s.mutex);++s.stats.partial;
#ifdef STAR_SWITCH2_WORLD_MEMORY_PROFILE
    auto at=reinterpret_cast<uintptr_t>(address);bool found=false;
    for(auto& m:s.mappings){
      auto start=reinterpret_cast<uintptr_t>(m.base);
      if(m.base&&at>=start&&at-start<=m.requested&&size<=m.requested-(at-start)){
        if(size<=m.requested-m.partialBytes){
          m.partialBytes+=size;s.failures.partialRetainedBytes+=size;
          s.failures.partialRetainedPeak=std::max(s.failures.partialRetainedPeak,s.failures.partialRetainedBytes);
        }else ++s.failures.partialAccountingErrors;
        found=true;break;
      }
    }
    if(!found)++s.failures.partialAccountingErrors;
#endif
    return;
  }void* p=nullptr;
  {std::lock_guard<std::mutex> guard(s.mutex);
    for(auto& m:s.mappings)if(m.base==address&&m.requested==bytes&&offset==0){p=m.base;for(size_t n=0;n<m.rounded;n+=Alignment)if(!erase(s,reinterpret_cast<uintptr_t>(p)+n))++s.stats.errors;s.stats.current-=m.rounded+Alignment;s.failures.partialRetainedBytes-=m.partialBytes;m={};++s.stats.releases;--s.stats.active;break;}
    if(!p){++s.stats.errors;return;}}
  // Publish ownership removal before SDK free makes this range reusable.
  backingFree(p);
}
}
bool owns(void const* p) noexcept {
  if(!p)return false;
  auto s=state.load(std::memory_order_acquire);if(!s)return false;auto key=reinterpret_cast<uintptr_t>(p)&~uintptr_t(Alignment-1);
  for(size_t n=0;n<OwnerSlots;++n){auto k=s->owners[(hash(key)+n)&(OwnerSlots-1)].load(std::memory_order_acquire);if(!k)return false;if(k==key)return true;}return false;
}
bool initializeForGame(size_t budget){
  auto s=state.load(std::memory_order_acquire);
  if(!s){void* raw=std::malloc(sizeof(State));if(!raw){reportMemoryFailure("allocator-state-sdk",sizeof(State));return false;}s=new(raw) State();state.store(s,std::memory_order_release);}
  if(s->initialized)return true;
  s->budget=budget;
  rpmalloc_config_t config{};config.memory_map=map;config.memory_unmap=unmap;config.page_size=4096;config.span_size=Alignment;config.span_map_count=MapSpans;
  s->initialized=rpmalloc_initialize_config(&config)==0&&rpmalloc_is_thread_initialized();return s->initialized;
}
bool initialize(){return initializeForGame(128*1024*1024);}
void shutdown(){auto s=state.load();if(s&&s->initialized){rpmalloc_finalize();s->initialized=false;}}
void enter(){rpmalloc_thread_initialize();}
void leave(){rpmalloc_thread_finalize(1);}
void* allocate(size_t n){return rpmalloc(n);}
void* zero(size_t n,size_t size){return rpcalloc(n,size);}
void* resize(void* p,size_t n){return rprealloc(p,n);}
void* aligned(size_t alignment,size_t n){return rpaligned_alloc(alignment,n);}
void release(void* p){rpfree(p);}
Backing backing(){auto s=state.load();if(!s)return {};std::lock_guard<std::mutex> guard(s->mutex);return s->stats;}
MemoryFailureSnapshot memoryFailureSnapshot() noexcept {
  auto s=state.load(std::memory_order_acquire);if(!s)return {};
  try {
    std::unique_lock<std::mutex> guard(s->mutex,std::try_to_lock);
    if(!guard.owns_lock())return {};
    auto result=s->failures;result.backing=s->stats;result.budget=s->budget;result.slotsCapacity=s->mappings.size();
    result.mapSpans=MapSpans;
#ifdef STAR_SWITCH2_REUSABLE_SPANS
    result.reusableSpans=true;
#endif
    for(auto const& m:s->mappings)if(m.requested){
      ++result.slotsUsed;
      if(m.base){
        result.sdkBackingBytes+=m.rounded;
        result.unretiredBytes+=m.requested-m.partialBytes;
        auto percent=uint64_t(m.partialBytes)*100/m.requested;
        auto bucket=!m.partialBytes?0:percent<25?1:percent<50?2:percent<75?3:percent<100?4:5;
        ++result.retiredBuckets[bucket];
        if(percent>=75)result.mostlyRetiredBackingBytes+=m.rounded;
      }
      if(m.partialBytes)++result.partiallyRetiredMappings;
    }
#ifdef STAR_SWITCH2_WORLD_MEMORY_PROFILE
    result.partialTracking=true;
#endif
    result.available=true;return result;
  }catch(...){return {};}
}
void rejectNewBacking(bool value){auto s=state.load();std::lock_guard<std::mutex> guard(s->mutex);s->reject=value;}
#ifdef STAR_GAME_ALLOCATOR_HOST
bool testPartialMappingAccounting(){
  auto before=memoryFailureSnapshot();size_t offset=0;void* p=map(1024*1024,&offset);if(!p)return false;
  unmap(static_cast<char*>(p)+Alignment,Alignment,0,0);
  auto partial=memoryFailureSnapshot();
  bool ok=partial.partialTracking&&partial.partialRetainedBytes==before.partialRetainedBytes+Alignment&&partial.partiallyRetiredMappings==before.partiallyRetiredMappings+1&&owns(static_cast<char*>(p)+Alignment);
  ok=ok&&partial.retiredBuckets[1]==before.retiredBuckets[1]+1&&partial.unretiredBytes==before.unretiredBytes+15*Alignment;
  unmap(static_cast<char*>(p)+2*Alignment,11*Alignment,0,0);
  auto mostly=memoryFailureSnapshot();
  ok=ok&&mostly.retiredBuckets[4]==before.retiredBuckets[4]+1&&mostly.mostlyRetiredBackingBytes==before.mostlyRetiredBackingBytes+1024*1024;
  unmap(p,1024*1024,offset,1024*1024);
  auto after=memoryFailureSnapshot();
  return ok&&after.backing.current==before.backing.current&&after.partialRetainedBytes==before.partialRetainedBytes&&after.partiallyRetiredMappings==before.partiallyRetiredMappings&&!owns(p);
}
#endif
}
