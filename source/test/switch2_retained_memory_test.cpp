#include "../core/StarRetainedMemory.hpp"
#include "../core/StarReadBlockCache.hpp"
#include "../extern/lua/lua.h"
#include "../extern/lua/lauxlib.h"
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <thread>
using namespace Star::RetainedMemory;
void* allocate(void*,void* p,size_t,size_t n){if(!n){std::free(p);return nullptr;}return std::realloc(p,n);}
size_t memory(lua_State* L){return size_t(lua_gc(L,LUA_GCCOUNT,0))*1024+lua_gc(L,LUA_GCCOUNTB,0);}
int main(){
  Tracker<2> tracker;int a,b,c;
  tracker.publish(&a,Kind::LuaVm,100,10,1);tracker.publish(&b,Kind::ClientTiles,200,20,2);
  auto s=tracker.snapshot(30101);assert(s.available&&s.groups[0].bytes==10&&s.groups[0].stale==1);
  assert(s.groups[size_t(Kind::ClientTiles)].stale==0);
  tracker.publish(&c,Kind::ServerTiles,300,30,3);assert(tracker.snapshot(300).overflow==1);
  tracker.remove(&a,Kind::LuaVm);tracker.publish(&c,Kind::ServerTiles,300,30,3);
  assert(tracker.snapshot(300).groups[0].owners==0);
  tracker.remove(&c,Kind::ServerTiles);tracker.remove(&b,Kind::ClientTiles);
  // Real VM bytes are read exclusively by this owning thread. The observer
  // sees copied metadata; it never calls Lua or touches this state.
  auto L=lua_newstate(allocate,nullptr,1);assert(L);
  assert(luaL_loadstring(L,"large={}; for i=1,20000 do large[i]=i end")==LUA_OK);
  assert(lua_pcall(L,0,0,0)==LUA_OK);auto before=memory(L);
  tracker.publish(L,Kind::LuaVm,400,before,1);
  std::thread observer([&]{auto x=tracker.snapshot(400);assert(x.groups[0].bytes==before);});observer.join();
  lua_pushnil(L);lua_setglobal(L,"large");lua_gc(L,LUA_GCCOLLECT,0);auto after=memory(L);assert(after<before);
  tracker.publish(L,Kind::LuaVm,500,after,1);tracker.publish(L,Kind::LuaGc,500,after,1,before);
  s=tracker.snapshot(500);assert(s.groups[0].bytes==after&&s.groups[1].secondaryBytes==before);
  lua_close(L);tracker.remove(L,Kind::LuaVm);tracker.remove(L,Kind::LuaGc);
  assert(tracker.snapshot(500).groups[0].owners==0);
  std::atomic<bool> done{false};
  std::thread writer([&]{for(unsigned i=0;i<10000;++i){tracker.publish(&a,Kind::LuaVm,i,123,1);tracker.remove(&a,Kind::LuaVm);}done=true;});
  while(!done.load()){auto x=tracker.snapshot(10000);if(x.available)assert(x.groups[0].bytes==0||x.groups[0].bytes==123);}
  writer.join();assert(tracker.snapshot(10000).groups[0].owners==0);
  Star::ReadBlockCache cache;cache.registerMemoryProfile();cache.setBudget(8);cache.store(1,"abcd",4);
  auto db=Star::ReadBlockCache::memorySnapshot();assert(db.available&&db.caches==1&&db.bytes==4&&db.entries==1&&db.budget==8);
  cache.clear();assert(Star::ReadBlockCache::memorySnapshot().bytes==0);
  cache.unregisterMemoryProfile();assert(Star::ReadBlockCache::memorySnapshot().caches==0);
  std::puts("retained-memory-tests=verified: real Lua bytes/GC, owner-only reads, stale samples, removal, overflow, concurrency, DB payload and lifecycle");
}
