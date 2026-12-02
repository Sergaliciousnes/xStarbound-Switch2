#pragma once
#include <array>
#include <cstddef>
#include <mutex>

namespace Star {
// Diagnostic registry only. Visit never waits; callers must also try-lock each
// object's data. remove must run before destruction of any visited members.
template <typename T, size_t Capacity>
class MemorySnapshotRegistry {
public:
  void add(T* pointer) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for(auto& slot:m_slots)if(!slot){slot=pointer;return;}
    ++m_overflow;
  }
  void remove(T* pointer) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for(auto& slot:m_slots)if(slot==pointer){slot=nullptr;return;}
    if(m_overflow)--m_overflow;
  }
  template <typename Visitor>
  bool tryVisit(Visitor visitor, size_t& overflow) {
    std::unique_lock<std::mutex> lock(m_mutex,std::try_to_lock);
    if(!lock.owns_lock())return false;
    overflow=m_overflow;
    for(auto pointer:m_slots)if(pointer)visitor(pointer);
    return true;
  }
private:
  std::mutex m_mutex;
  std::array<T*,Capacity> m_slots{};
  size_t m_overflow=0;
};
}
