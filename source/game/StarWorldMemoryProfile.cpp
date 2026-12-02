#include "StarWorldMemoryProfile.hpp"
#include "StarAssets.hpp"
#include "StarTime.hpp"
#include "StarSwitch2GameAllocator.hpp"
#include "StarLuaRoot.hpp"
#include "StarRetainedMemory.hpp"
#include "StarReadBlockCache.hpp"
#include "../extern/lua/StarBootstrapBytecode.hpp"
#include "../application/StarSwitch2RpmallocCandidate.hpp"
#include "../extern/rpmalloc-switch2/rpmalloc.h"
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <switch.h>
#if __has_include(<switch2/memory/heap.h>)
extern "C" {
#include <switch2/memory/heap.h>
}
#define STAR_WORLD_MEMORY_HEAP_METRICS
#endif

namespace Star::Switch2WorldMemory {
namespace {
std::atomic_flag writing=ATOMIC_FLAG_INIT;
std::atomic<uint64_t> skipped{0},sequence{0};
std::atomic<int64_t> lastUnload{0};
// Shared scratch is protected by writing. Never inspect another thread's heap.
std::array<Image const*,8192> imageScratch{};
rpmalloc_thread_statistics_t threadStats;
void writeLine(int fd,char const* data,size_t size) noexcept {
  while(size){auto n=::write(fd,data,size);if(n<0&&errno==EINTR)continue;if(n<=0)break;data+=n;size-=size_t(n);}
}
struct ReportGuard {
  int savedErrno=errno;
  ~ReportGuard(){errno=savedErrno;writing.clear(std::memory_order_release);}
};
}
void snapshot(char const* phase,char const* world,Assets const* assets) noexcept {
  if(writing.test_and_set(std::memory_order_acquire)){++skipped;return;}
  ReportGuard guard;
  try {
    auto backing=RpmallocCandidate::memoryFailureSnapshot();
    auto threads=Switch2GameAllocator::threads();
    bool currentHeap=rpmalloc_is_thread_initialized()!=0;
    rpmalloc_global_statistics_t global{};
    rpmalloc_global_statistics(&global);
    std::memset(&threadStats,0,sizeof(threadStats));
    if(currentHeap)rpmalloc_thread_statistics(&threadStats);
    Assets::MemoryCacheSnapshot cache;
    if(assets)cache=assets->memoryCacheSnapshot(imageScratch.data(),imageScratch.size());
    auto scripts=LuaRoot::scriptMemorySnapshot();
    auto retained=RetainedMemory::snapshot(Time::monotonicMilliseconds());
    auto database=ReadBlockCache::memorySnapshot();
    uint64_t bootstrapEntries=0,bootstrapBytes=0,bootstrapCapacity=0;
#ifdef STAR_PLUTO_BOOTSTRAP_CACHE
    bootstrapCapacity=sizeof(StarPlutoBootstrap::slots);
    for(auto const& slot:StarPlutoBootstrap::slots){auto published=slot.publication.load(std::memory_order_acquire);if(published>=2){++bootstrapEntries;bootstrapBytes+=published-2;}}
#endif
    u64 processTotal=0,processUsed=0,threadId=0,sdkTotal=0,sdkFree=0;
    auto rt=svcGetInfo(&processTotal,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0);
    auto ru=svcGetInfo(&processUsed,InfoType_UsedMemorySize,CUR_PROCESS_HANDLE,0);
    auto ri=svcGetThreadId(&threadId,CUR_THREAD_HANDLE);
    unsigned heapMetrics=0;
#ifdef STAR_WORLD_MEMORY_HEAP_METRICS
    sdkTotal=heapGetTotalSize();sdkFree=heapGetFreeSize();heapMetrics=1;
#endif
    char worldTag[256];size_t tagLength=0;
    if(!world)world="-";
    for(;world[tagLength]&&tagLength<sizeof(worldTag)-1;++tagLength){
      char c=world[tagLength];worldTag[tagLength]=(c=='"'||c=='\n'||c=='\r'||c=='\\')?'_':c;
    }
    worldTag[tagLength]=0;
    char line[4096];
    int n=std::snprintf(line,sizeof(line),
      "[world-memory] event=%llu epoch-ms=%lld phase=%s world=\"%s\" thread=%llu thread-result=0x%x skipped=%llu snapshot=%u budget=%llu charged=%llu peak=%llu sdk-backing=%llu maps=%llu releases=%llu active=%llu partial-tracking=%u partial-retained=%llu partial-peak=%llu partial-mappings=%llu partial-errors=%llu global-span-cache=%llu current-thread-heap=%u current-thread-free-blocks=%llu current-thread-span-cache=%llu thread-cache-scope=current-only thread-heaps=%llu exited-thread-heaps=%llu assets-snapshot=%u asset-entries=%llu queued=%llu null-entries=%llu persistent=%llu forced-persistent=%llu json=%llu images=%llu audio=%llu fonts=%llu bytes=%llu unique-images=%llu image-payload=%llu image-payload-complete=%u image-scratch-capacity=%llu raw-capacity-entry-sum=%llu aliases=%llu references=%llu unmeasured=json/audio/font/metadata/gpu/other-threads process-total=%llu process-used=%llu process-results=0x%x/0x%x sdk-metrics=%u sdk-total=%llu sdk-free-lower-bound=%llu\n",
      (unsigned long long)++sequence,(long long)Time::millisecondsSinceEpoch(),phase,worldTag,
      (unsigned long long)threadId,ri,(unsigned long long)skipped.load(),unsigned(backing.available),
      (unsigned long long)backing.budget,(unsigned long long)backing.backing.current,(unsigned long long)backing.backing.peak,(unsigned long long)backing.sdkBackingBytes,
      (unsigned long long)backing.backing.maps,(unsigned long long)backing.backing.releases,(unsigned long long)backing.backing.active,
      unsigned(backing.partialTracking),(unsigned long long)backing.partialRetainedBytes,(unsigned long long)backing.partialRetainedPeak,(unsigned long long)backing.partiallyRetiredMappings,(unsigned long long)backing.partialAccountingErrors,
      (unsigned long long)global.cached,unsigned(currentHeap),(unsigned long long)threadStats.sizecache,(unsigned long long)threadStats.spancache,
      (unsigned long long)threads.registered,(unsigned long long)threads.exited,unsigned(cache.available),
      (unsigned long long)cache.entries,(unsigned long long)cache.queued,(unsigned long long)cache.nullEntries,(unsigned long long)cache.persistent,(unsigned long long)cache.forcedPersistent,
      (unsigned long long)cache.json,(unsigned long long)cache.images,(unsigned long long)cache.audio,(unsigned long long)cache.fonts,(unsigned long long)cache.bytes,
      (unsigned long long)cache.uniqueImages,(unsigned long long)cache.imagePayloadBytes,unsigned(cache.imagePayloadComplete),(unsigned long long)imageScratch.size(),
      (unsigned long long)cache.rawCapacityEntrySum,(unsigned long long)cache.aliases,(unsigned long long)cache.references,
      (unsigned long long)processTotal,(unsigned long long)processUsed,rt,ru,heapMetrics,(unsigned long long)sdkTotal,(unsigned long long)sdkFree);
    if(n>0&&size_t(n)<sizeof(line)){
      // Replace the first newline, keeping each snapshot one complete record.
      auto used=size_t(n)-1;
      int extra=std::snprintf(line+used,sizeof(line)-used,
        " map-spans=%llu map-slots=%llu map-slots-capacity=%llu unretired-backing=%llu mostly-retired-backing=%llu retired-0=%llu retired-1-24=%llu retired-25-49=%llu retired-50-74=%llu retired-75-99=%llu retired-100=%llu script-sources=%llu script-source-bytes=%llu script-source-capacity=%llu lua-cache-snapshot=%u lua-caches=%llu lua-caches-busy=%llu lua-caches-overflow=%llu lua-cache-entries=%llu lua-code-bytes=%llu lua-code-capacity=%llu lua-shared-snapshot=%u lua-shared-caches=%llu lua-shared-busy=%llu lua-shared-overflow=%llu lua-shared-entries=%llu lua-shared-source-bytes=%llu lua-shared-code-bytes=%llu bootstrap-entries=%llu bootstrap-bytes=%llu bootstrap-capacity=%llu lua-scope=serialized-caches-only\n",
        (unsigned long long)backing.mapSpans,(unsigned long long)backing.slotsUsed,(unsigned long long)backing.slotsCapacity,(unsigned long long)backing.unretiredBytes,(unsigned long long)backing.mostlyRetiredBackingBytes,
        (unsigned long long)backing.retiredBuckets[0],(unsigned long long)backing.retiredBuckets[1],(unsigned long long)backing.retiredBuckets[2],(unsigned long long)backing.retiredBuckets[3],(unsigned long long)backing.retiredBuckets[4],(unsigned long long)backing.retiredBuckets[5],
        (unsigned long long)cache.scriptSources,(unsigned long long)cache.scriptSourceBytes,(unsigned long long)cache.scriptSourceCapacity,
        unsigned(scripts.available),(unsigned long long)scripts.caches,(unsigned long long)scripts.busy,(unsigned long long)scripts.overflow,(unsigned long long)scripts.entries,(unsigned long long)scripts.codeBytes,(unsigned long long)scripts.codeCapacity,
        unsigned(scripts.sharedAvailable),(unsigned long long)scripts.sharedCaches,(unsigned long long)scripts.sharedBusy,(unsigned long long)scripts.sharedOverflow,(unsigned long long)scripts.sharedEntries,(unsigned long long)scripts.sharedSourceBytes,(unsigned long long)scripts.sharedCodeBytes,
        (unsigned long long)bootstrapEntries,(unsigned long long)bootstrapBytes,(unsigned long long)bootstrapCapacity);
      if(extra<0||size_t(extra)>=sizeof(line)-used){++skipped;return;}
      auto size=used+size_t(extra);
      --size;
      int tail=std::snprintf(line+size,sizeof(line)-size,
        " encoded-audio-capacity=%llu pcm-audio-capacity=%llu reusable-spans=%u retained-snapshot=%u retained-skipped=%llu retained-overflow=%llu db-snapshot=%u db-caches=%llu db-busy=%llu db-overflow=%llu db-bytes=%llu db-entries=%llu db-budget=%llu",
        (unsigned long long)cache.encodedAudioCapacity,(unsigned long long)cache.pcmAudioCapacity,
        unsigned(backing.reusableSpans),
        unsigned(retained.available),(unsigned long long)retained.skipped,(unsigned long long)retained.overflow,unsigned(database.available),
        (unsigned long long)database.caches,(unsigned long long)database.busy,(unsigned long long)database.overflow,(unsigned long long)database.bytes,(unsigned long long)database.entries,(unsigned long long)database.budget);
      if(tail<0||size_t(tail)>=sizeof(line)-size){++skipped;return;}size+=size_t(tail);
      char const* names[]={"lua-vm","lua-gc","texture-images","client-tiles","server-tiles"};
      for(size_t i=0;i<retained.groups.size();++i){
        auto const& group=retained.groups[i];
        tail=std::snprintf(line+size,sizeof(line)-size,
          " %s-owners=%llu %s-bytes=%llu %s-entries=%llu %s-secondary=%llu %s-oldest-ms=%llu %s-stale=%llu",
          names[i],(unsigned long long)group.owners,names[i],(unsigned long long)group.bytes,names[i],(unsigned long long)group.entries,
          names[i],(unsigned long long)group.secondaryBytes,names[i],(unsigned long long)group.oldestAgeMs,names[i],(unsigned long long)group.stale);
        if(tail<0||size_t(tail)>=sizeof(line)-size){++skipped;return;}size+=size_t(tail);
      }
      if(size+1>=sizeof(line)){++skipped;return;}line[size++]='\n';
      int fd=::open("sdmc:/xstarbound-world-memory.log",O_WRONLY|O_CREAT|O_APPEND,0644);
      if(fd>=0){writeLine(fd,line,size);::close(fd);}else writeLine(2,line,size);
    }
  }catch(...){++skipped;}
}
void worldUnloaded(char const* kind,bool destroyed,Assets const* assets) noexcept {
  snapshot(destroyed?"world-after-destroy":"world-detached-still-referenced",kind,assets);
  lastUnload.store(Time::monotonicMilliseconds(),std::memory_order_relaxed);
}
void periodic(Assets const* assets) noexcept {
  // Called only by the client render thread; no timer checks on allocation paths.
  static int64_t next=0,seenUnload=0;static bool after30=false,after90=false;
  auto now=Time::monotonicMilliseconds();auto unload=lastUnload.load(std::memory_order_relaxed);
  if(unload!=seenUnload){seenUnload=unload;after30=false;after90=false;}
  char const* phase=nullptr;
  if(unload&&!after30&&now-unload>=30000){after30=true;phase="post-unload-30s";}
  else if(unload&&!after90&&now-unload>=90000){after90=true;phase="post-unload-90s";}
  else if(now>=next)phase="client-periodic";
  if(phase){next=now+15000;snapshot(phase,nullptr,assets);}
}
}
