#ifndef STAR_LUA_ROOT_HPP
#define STAR_LUA_ROOT_HPP

#include "StarThread.hpp"
#include "StarCompiledScriptCache.hpp"
#include "StarLua.hpp"
#include "StarRoot.hpp"

namespace Star {

STAR_CLASS(LuaRoot);
using LuaBytecodeCache = CompiledScriptCache<String, ByteArray>;

// Loads and caches lua scripts from assets.  Automatically clears cache on
// root reload.  Uses an internal LuaEngine, so this and all contexts are meant
// for single threaded access and have no locking.
class LuaRoot {
public:
  LuaRoot();
  ~LuaRoot();

  void setBytecodeCache(shared_ptr<LuaBytecodeCache> cache);
  void loadScript(String const& assetPath);
  bool scriptLoaded(String const& assetPath) const;
  void unloadScript(String const& assetPath);

  void restart();
  void shutdown();

  // A script context can be created from the combination of several scripts,
  // the functions / data in each script will be loaded in order, so that later
  // specified scripts will overwrite previous ones.
  //
  // The LuaContext that is returned will have its 'require' function
  // overloaded to take absolute asset paths and load that asset path as a lua
  // module, with protection from duplicate loading.
  LuaContext createContext(String const& script);
  LuaContext createContext(StringList const& scriptPaths = {});

  void collectGarbage(Maybe<unsigned> steps = {});
  void setAutoGarbageCollection(bool autoGarbageColleciton);
  void tuneAutoGarbageCollection(float pause, float stepMultiplier);
  size_t luaMemoryUsage() const;

  size_t scriptCacheMemoryUsage() const;
  void clearScriptCache() const;
  struct ScriptMemorySnapshot {
    uint64_t caches=0,busy=0,overflow=0,entries=0,codeBytes=0,codeCapacity=0;
    uint64_t sharedCaches=0,sharedBusy=0,sharedOverflow=0,sharedEntries=0,sharedSourceBytes=0,sharedCodeBytes=0;
    bool available=false,sharedAvailable=false;
  };
  // Cached serialized scripts only; never inspects another thread's Lua state.
  static ScriptMemorySnapshot scriptMemorySnapshot() noexcept;

  void addCallbacks(String const& groupName, LuaCallbacks const& callbacks);

  LuaEngine& luaEngine() const;
private:
  class ScriptCache {
  public:
    ScriptCache();
    ~ScriptCache();
    void loadScript(LuaEngine& engine, String const& assetPath);
    bool scriptLoaded(String const& assetPath) const;
    void unloadScript(String const& assetPath);
    void clear();
    void loadContextScript(LuaContext& context, String const& assetPath);
    size_t memoryUsage() const;

  private:
    friend class LuaRoot;
    shared_ptr<LuaBytecodeCache> sharedBytecode;
    bool safeMode = true;
    String sharedKey(String const& path) const {return (safeMode ? String("safe:") : String("unsafe:")) + path;}
    mutable RecursiveMutex mutex;
    StringMap<ByteArray> scripts;
  };

  LuaEnginePtr m_luaEngine;
  StringMap<LuaCallbacks> m_luaCallbacks;
  shared_ptr<ScriptCache> m_scriptCache;

  ListenerPtr m_rootReloadListener;

  String m_storageDirectory;
};

}

#endif
