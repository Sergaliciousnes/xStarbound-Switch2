#pragma once
namespace Star {
class Assets;
namespace Switch2WorldMemory {
#if defined(STAR_SYSTEM_SWITCH2) && defined(STAR_SWITCH2_WORLD_MEMORY_PROFILE)
#define STAR_WORLD_MEMORY_SNAPSHOT(...) ::Star::Switch2WorldMemory::snapshot(__VA_ARGS__)
void snapshot(char const* phase,char const* world,Assets const* assets) noexcept;
void worldUnloaded(char const* kind,bool destroyed,Assets const* assets) noexcept;
void periodic(Assets const* assets) noexcept;
#else
#define STAR_WORLD_MEMORY_SNAPSHOT(...) ((void)0)
inline void snapshot(char const*,char const*,Assets const*) noexcept {}
inline void worldUnloaded(char const*,bool,Assets const*) noexcept {}
inline void periodic(Assets const*) noexcept {}
#endif
}
}
