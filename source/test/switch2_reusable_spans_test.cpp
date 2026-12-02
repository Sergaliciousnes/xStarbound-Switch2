#include "../application/StarSwitch2RpmallocCandidate.hpp"
#include "../extern/rpmalloc-switch2/rpmalloc.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <thread>
#ifndef STAR_EXPECT_REUSE
#define STAR_EXPECT_REUSE 0
#endif
namespace RP=Star::RpmallocCandidate;
int main(){
  assert(RP::initializeForGame(512ULL*1024*1024));
  constexpr size_t Count=6000,Bytes=40000;
  static std::array<void*,Count> pointers{};
  auto burst=[&]{
    size_t allocated=0;
    std::thread worker([&]{
      RP::enter();
      for(;allocated<Count;++allocated){
        auto p=static_cast<unsigned char*>(RP::allocate(Bytes));if(!p)break;
        assert(RP::owns(p));p[0]=0x35;p[Bytes-1]=0x79;pointers[allocated]=p;
      }
      for(size_t i=0;i<allocated;++i){auto p=static_cast<unsigned char*>(pointers[i]);assert(p[0]==0x35&&p[Bytes-1]==0x79);RP::release(p);pointers[i]=nullptr;}
      RP::leave();
    });
    worker.join();return allocated;
  };
  assert(burst()==Count);
  auto warm=RP::memoryFailureSnapshot();assert(warm.available&&warm.partialAccountingErrors==0);
  rpmalloc_global_statistics_t cache{};rpmalloc_global_statistics(&cache);
  // The fixed single-span global cache holds 3200 spans; 6000 forces overflow.
  RP::rejectNewBacking(true);
  auto reused=burst();
  RP::rejectNewBacking(false);
  auto after=RP::memoryFailureSnapshot();
  if(STAR_EXPECT_REUSE){
    assert(warm.reusableSpans&&reused==Count&&after.backing.maps==warm.backing.maps);
    assert(after.partialRetainedBytes==warm.partialRetainedBytes&&cache.cached>=Count*65536ULL);
  }else{assert(!warm.reusableSpans&&reused<Count&&warm.partialRetainedBytes>0);}
  assert(after.backing.errors==0&&after.partialAccountingErrors==0);
  std::printf("reusable-span-test=verified mode=%u reused=%zu/%zu warm-maps=%llu repeat-maps=%llu retired=%llu cached=%zu\n",unsigned(warm.reusableSpans),reused,Count,(unsigned long long)warm.backing.maps,(unsigned long long)after.backing.maps,(unsigned long long)warm.partialRetainedBytes,cache.cached);
  // Keep long-lived blocks mixed with short-lived blocks, as during travel.
  // This also checks that cached/reused spans cannot overwrite their neighbors.
  size_t pinnedReused=0;RP::MemoryFailureSnapshot pinnedWarm,pinnedAfter;
  std::thread pinned([&]{
    RP::enter();
    for(size_t i=0;i<Count;++i){auto p=static_cast<unsigned char*>(RP::allocate(Bytes));assert(p);p[0]=0x42;p[Bytes-1]=0x57;pointers[i]=p;}
    for(size_t i=0;i<Count;++i)if(i%16){RP::release(pointers[i]);pointers[i]=nullptr;}
    pinnedWarm=RP::memoryFailureSnapshot();assert(pinnedWarm.available);
    RP::rejectNewBacking(true);
    for(size_t i=0;i<Count;++i)if(i%16){
      auto p=static_cast<unsigned char*>(RP::allocate(Bytes));if(!p)break;
      p[0]=0x23;p[Bytes-1]=0x68;pointers[i]=p;++pinnedReused;
    }
    pinnedAfter=RP::memoryFailureSnapshot();assert(pinnedAfter.available);
    RP::rejectNewBacking(false);
    for(size_t i=0;i<Count;++i)if(auto p=static_cast<unsigned char*>(pointers[i])){
      assert(p[0]==(i%16?0x23:0x42)&&p[Bytes-1]==(i%16?0x68:0x57));RP::release(p);pointers[i]=nullptr;
    }
    RP::leave();
  });pinned.join();
  constexpr auto FreeCount=Count-Count/16;
  if(STAR_EXPECT_REUSE){assert(pinnedReused==FreeCount&&pinnedAfter.backing.maps==pinnedWarm.backing.maps&&pinnedAfter.partialRetainedBytes==pinnedWarm.partialRetainedBytes);}
  else{assert(pinnedReused<FreeCount&&pinnedWarm.partialRetainedBytes>0);}
  assert(RP::backing().errors==0);
  std::printf("pinned-span-test=verified mode=%u reused=%zu/%zu retired=%llu live-neighbor-data=preserved\n",unsigned(pinnedWarm.reusableSpans),pinnedReused,FreeCount,(unsigned long long)pinnedWarm.partialRetainedBytes);
  RP::shutdown();assert(RP::backing().current==0);
  std::puts("reusable-span-finalize=verified: all backing released");
}
