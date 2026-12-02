#include "../game/StarWorldMemoryProfile.hpp"

int main() {
  bool evaluated=false;
  STAR_WORLD_MEMORY_SNAPSHOT("disabled",nullptr,(evaluated=true,static_cast<Star::Assets*>(nullptr)));
  Star::Switch2WorldMemory::periodic(nullptr);
  Star::Switch2WorldMemory::worldUnloaded("disabled",true,nullptr);
  return evaluated?1:0;
}
