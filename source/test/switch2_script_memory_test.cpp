#include "../core/StarCompiledScriptCache.hpp"
#include "../core/StarMemorySnapshotRegistry.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>

using Cache=Star::CompiledScriptCache<std::string,std::string>;
int main() {
  Star::MemorySnapshotRegistry<int,2> registry;
  int a=1,b=2,c=3;size_t overflow=0,count=0;
  registry.add(&a);registry.add(&b);registry.add(&c);
  assert(registry.tryVisit([&](int* p){count+=*p;},overflow)&&count==3&&overflow==1);
  registry.remove(&c);registry.remove(&a);
  assert(registry.tryVisit([&](int*){},overflow)&&overflow==0);
  // Another thread's diagnostic call must not wait behind a current visit.
  bool available=true;
  registry.tryVisit([&](int*){std::thread other([&]{size_t ignored=0;available=registry.tryVisit([](int*){},ignored);});other.join();},overflow);
  assert(!available);

  auto empty=Cache::allMemorySnapshots();assert(empty.available&&empty.caches==0);
  {
    Cache cache(64,2);
    auto get=[&](std::string key,std::string source){return cache.get(key,std::make_shared<std::string const>(source),[](auto const& s){return s+s;});};
    get("a","ab");get("b","c");
    auto s=cache.memorySnapshot();assert(s.available&&s.entries==2&&s.sourceBytes==3&&s.codeBytes==6&&s.payloadBytes==9);
    auto total=Cache::allMemorySnapshots();assert(total.available&&total.caches==1&&total.sourceBytes==3&&total.codeBytes==6);
    get("a","abcd");s=cache.memorySnapshot();assert(s.sourceBytes==5&&s.codeBytes==10);
    get("c","z");s=cache.memorySnapshot();assert(s.entries==2&&s.sourceBytes==5&&s.codeBytes==10);
    cache.erase("a");s=cache.memorySnapshot();assert(s.entries==1&&s.sourceBytes==1);
    cache.clear();s=cache.memorySnapshot();assert(s.entries==0&&s.payloadBytes==0);
  }
  assert(Cache::allMemorySnapshots().caches==0);
  std::atomic<bool> done{false};
  std::thread writer([&]{for(int i=0;i<5000;++i){Cache cache(1024,4);cache.get("a",std::make_shared<std::string const>("source"),[](auto const& s){return s;});cache.clear();}done=true;});
  while(!done.load()){auto s=Cache::allMemorySnapshots();assert(s.overflow==0);}
  writer.join();assert(Cache::allMemorySnapshots().caches==0);
  std::puts("script-memory-tests=verified: payload, replacement, eviction, clear, lifetime, overflow and concurrent nonblocking snapshots");
}
