#include "../application/StarSwitch2RpmallocCandidate.hpp"
#if defined(STAR_SWITCH2_MEMORY_FAILURE_LOG) || defined(STAR_GAME_ALLOCATOR_HOST)
#include "StarSwitch2GameAllocator.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#ifdef STAR_GAME_ALLOCATOR_HOST
#include <io.h>
#include <sys/stat.h>
#else
#include <switch.h>
#include <unistd.h>
#if __has_include(<switch2/memory/heap.h>)
extern "C" {
#include <switch2/memory/heap.h>
}
#define STAR_MEMORY_HEAP_METRICS
#endif
#endif

namespace Star::RpmallocCandidate {
namespace {
std::atomic<uint64_t> events{0};
std::atomic_flag writing=ATOMIC_FLAG_INIT;
thread_local bool reporting=false;
void writeLine(int fd,char const* data,size_t size) noexcept {
  while(size){
#ifdef STAR_GAME_ALLOCATOR_HOST
    int n=::_write(fd,data,static_cast<unsigned>(size));
#else
    auto n=::write(fd,data,size);
#endif
    if(n<0&&errno==EINTR)continue;
    if(n<=0)break;
    data+=n;size-=static_cast<size_t>(n);
  }
}
}

void reportMemoryFailure(char const* reason,size_t requested,size_t alignment,size_t backingBytes,size_t chargedBytes) noexcept {
  if(reporting)return;
  auto event=events.fetch_add(1,std::memory_order_relaxed)+1;
  // Keep early failures and later powers of two. No work on successful allocations.
  if(event>32&&(event&(event-1)))return;
  if(writing.test_and_set(std::memory_order_acquire))return;
  reporting=true;
  int savedErrno=errno;
  auto snapshot=memoryFailureSnapshot();
  auto threads=Switch2GameAllocator::threads();
  uint64_t processTotal=0,processUsed=0,sdkTotal=0,sdkFree=0,tick=0,thread=0;
  unsigned totalResult=0,usedResult=0,threadResult=0;
  int heapMetrics=0;
#ifndef STAR_GAME_ALLOCATOR_HOST
  totalResult=svcGetInfo(&processTotal,InfoType_TotalMemorySize,CUR_PROCESS_HANDLE,0);
  usedResult=svcGetInfo(&processUsed,InfoType_UsedMemorySize,CUR_PROCESS_HANDLE,0);
  threadResult=svcGetThreadId(&thread,CUR_THREAD_HANDLE);
  tick=armGetSystemTick();
#ifdef STAR_MEMORY_HEAP_METRICS
  sdkTotal=heapGetTotalSize();sdkFree=heapGetFreeSize();heapMetrics=1;
#endif
#endif
  char line[2048];
  int count=std::snprintf(line,sizeof(line),
    "[memory-failure] event=%llu tick=%llu thread=%llu reason=%s request=%llu alignment=%llu backing-request=%llu backing-charge=%llu errno=%d snapshot=%d budget=%llu charged=%llu peak=%llu active=%llu slots=%llu/%llu maps=%llu releases=%llu partial-unmaps=%llu thread-heaps=%llu exited-thread-heaps=%llu rejected=%llu budget-rejections=%llu sdk-rejections=%llu slot-rejections=%llu ownership-rejections=%llu overflow-rejections=%llu injected-rejections=%llu ownership-errors=%llu process-total=%llu process-used=%llu process-results=0x%x/0x%x thread-result=0x%x sdk-metrics=%d sdk-heap-total=%llu sdk-heap-free-lower-bound=%llu\n",
    (unsigned long long)event,(unsigned long long)tick,(unsigned long long)thread,reason,
    (unsigned long long)requested,(unsigned long long)alignment,(unsigned long long)backingBytes,(unsigned long long)chargedBytes,savedErrno,
    snapshot.available,(unsigned long long)snapshot.budget,(unsigned long long)snapshot.backing.current,(unsigned long long)snapshot.backing.peak,
    (unsigned long long)snapshot.backing.active,(unsigned long long)snapshot.slotsUsed,(unsigned long long)snapshot.slotsCapacity,
    (unsigned long long)snapshot.backing.maps,(unsigned long long)snapshot.backing.releases,(unsigned long long)snapshot.backing.partial,
    (unsigned long long)threads.registered,(unsigned long long)threads.exited,
    (unsigned long long)snapshot.backing.rejected,(unsigned long long)snapshot.budgetRejected,(unsigned long long)snapshot.sdkRejected,
    (unsigned long long)snapshot.slotsRejected,(unsigned long long)snapshot.ownershipRejected,(unsigned long long)snapshot.overflowRejected,
    (unsigned long long)snapshot.injectedRejected,(unsigned long long)snapshot.backing.errors,
    (unsigned long long)processTotal,(unsigned long long)processUsed,totalResult,usedResult,threadResult,heapMetrics,
    (unsigned long long)sdkTotal,(unsigned long long)sdkFree);
  if(count>0){
    size_t size=std::min(static_cast<size_t>(count),sizeof(line)-1);
    writeLine(2,line,size);
#ifdef STAR_GAME_ALLOCATOR_HOST
    int fd=::_open("xstarbound-memory-failures.log",_O_CREAT|_O_APPEND|_O_WRONLY|_O_BINARY,_S_IREAD|_S_IWRITE);
#else
    int fd=::open("sdmc:/xstarbound-memory-failures.log",O_CREAT|O_APPEND|O_WRONLY,0644);
#endif
    if(fd>=0){writeLine(fd,line,size);
#ifdef STAR_GAME_ALLOCATOR_HOST
      ::_close(fd);
#else
      ::close(fd);
#endif
    }
  }
  errno=savedErrno;reporting=false;writing.clear(std::memory_order_release);
}
}
#else
namespace Star::RpmallocCandidate {
void reportMemoryFailure(char const*,size_t,size_t,size_t,size_t) noexcept {}
}
#endif
