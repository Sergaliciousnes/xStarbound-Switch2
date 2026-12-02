#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace Star::RetainedMemory {
enum class Kind:size_t {LuaVm,LuaGc,TextureImages,ClientTiles,ServerTiles,Count};
struct Group {
  uint64_t owners=0,bytes=0,entries=0,secondaryBytes=0,oldestAgeMs=0,stale=0;
};
struct Snapshot {
  std::array<Group,size_t(Kind::Count)> groups{};
  uint64_t skipped=0,overflow=0;
  bool available=false;
};
// Values are published on the owner's thread. Sampling never dereferences an
// owner pointer or reads another thread's VM/container. Pointer is identity only.
template<size_t Capacity>
class Tracker {
public:
  void publish(void const* owner,Kind kind,uint64_t now,uint64_t bytes,uint64_t entries,uint64_t secondary=0) {
    std::unique_lock<std::mutex> lock(m_mutex,std::try_to_lock);
    if(!lock.owns_lock()){++m_skipped;return;}
    Record* empty=nullptr;
    for(auto& record:m_records){
      if(record.owner==owner&&record.kind==kind){record={owner,kind,now,bytes,entries,secondary};return;}
      if(!record.owner&&!empty)empty=&record;
    }
    if(empty)*empty={owner,kind,now,bytes,entries,secondary};else ++m_overflow;
  }
  void remove(void const* owner,Kind kind) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for(auto& record:m_records)if(record.owner==owner&&record.kind==kind){record={};return;}
  }
  Snapshot snapshot(uint64_t now) {
    std::unique_lock<std::mutex> lock(m_mutex,std::try_to_lock);
    if(!lock.owns_lock())return {};
    Snapshot result;result.available=true;result.skipped=m_skipped.load();result.overflow=m_overflow;
    for(auto const& record:m_records)if(record.owner){
      auto& group=result.groups[size_t(record.kind)];++group.owners;group.bytes+=record.bytes;group.entries+=record.entries;group.secondaryBytes+=record.secondary;
      auto age=now>=record.time?now-record.time:0;
      if(age>group.oldestAgeMs)group.oldestAgeMs=age;
      if(age>30000)++group.stale;
    }
    return result;
  }
private:
  struct Record {void const* owner=nullptr;Kind kind{};uint64_t time=0,bytes=0,entries=0,secondary=0;};
  std::mutex m_mutex;
  std::array<Record,Capacity> m_records{};
  std::atomic<uint64_t> m_skipped{0};
  uint64_t m_overflow=0;
};
inline Tracker<1024>& tracker(){static auto* instance=new Tracker<1024>;return *instance;}
inline void publish(void const* owner,Kind kind,uint64_t now,uint64_t bytes,uint64_t entries,uint64_t secondary=0) noexcept {
  try{tracker().publish(owner,kind,now,bytes,entries,secondary);}catch(...){}
}
inline void remove(void const* owner,Kind kind) noexcept {try{tracker().remove(owner,kind);}catch(...){} }
inline Snapshot snapshot(uint64_t now) noexcept {try{return tracker().snapshot(now);}catch(...){return {};} }
}
