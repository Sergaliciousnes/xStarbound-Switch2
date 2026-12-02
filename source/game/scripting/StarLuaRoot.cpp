#include "StarLuaRoot.hpp"
#include "StarSwitch2IoProfile.hpp"
#include "StarAssets.hpp"
#include "StarSwitch2ExplorationProfile.hpp"
#ifdef STAR_SWITCH2_WORLD_MEMORY_PROFILE
#include "StarMemorySnapshotRegistry.hpp"
#include <array>
#endif

#ifdef TRACY_ENABLE
  #include "tracy/Tracy.hpp"
  #include "tracy/TracyLua.hpp"
#else
  #define ZoneScoped
  #define ZoneScopedN(name)
#endif

namespace Star {

#ifdef STAR_SWITCH2_WORLD_MEMORY_PROFILE
namespace {
MemorySnapshotRegistry<void,512>& scriptMemoryRegistry() {
  // Process-lifetime metadata, including during late Lua/context destruction.
  static auto* registry=new MemorySnapshotRegistry<void,512>;
  return *registry;
}
}
#endif

LuaRoot::ScriptCache::ScriptCache() {
#ifdef STAR_SWITCH2_WORLD_MEMORY_PROFILE
  scriptMemoryRegistry().add(this);
#endif
}
LuaRoot::ScriptCache::~ScriptCache() {
#ifdef STAR_SWITCH2_WORLD_MEMORY_PROFILE
  scriptMemoryRegistry().remove(this);
#endif
}

LuaRoot::ScriptMemorySnapshot LuaRoot::scriptMemorySnapshot() noexcept {
  ScriptMemorySnapshot result;
#ifdef STAR_SWITCH2_WORLD_MEMORY_PROFILE
  try {
    size_t overflow=0;
    result.available=scriptMemoryRegistry().tryVisit([&](void* pointer){
      auto cache=static_cast<ScriptCache*>(pointer);++result.caches;
      RecursiveMutexLocker lock(cache->mutex,false);
      if(!lock.tryLock()){++result.busy;return;}
      result.entries+=cache->scripts.size();
      for(auto const& script:cache->scripts){result.codeBytes+=script.second.size();result.codeCapacity+=script.second.capacity();}
    },overflow);
    result.overflow=overflow;
    auto shared=LuaBytecodeCache::allMemorySnapshots();
    result.sharedAvailable=shared.available;result.sharedCaches=shared.caches;result.sharedBusy=shared.busy;result.sharedOverflow=shared.overflow;
    result.sharedEntries=shared.entries;result.sharedSourceBytes=shared.sourceBytes;result.sharedCodeBytes=shared.codeBytes;
  }catch(...){return {};}
#endif
  return result;
}

LuaRoot::LuaRoot() {
  auto& root = Root::singleton();
  m_scriptCache = make_shared<ScriptCache>();

  restart();

  STAR_EXPLORATION_SCOPE(rootBookkeeping,Switch2ExplorationProfile::Kind::VmRootBookkeeping);
  m_rootReloadListener = make_shared<CallbackListener>([cache = m_scriptCache]() {
      cache->clear();
    });
  root.registerReloadListener(m_rootReloadListener);

  m_storageDirectory = root.toStoragePath("lua");
}

LuaRoot::~LuaRoot() {
  shutdown();
}

void LuaRoot::setBytecodeCache(shared_ptr<LuaBytecodeCache> cache) {
  RecursiveMutexLocker locker(m_scriptCache->mutex);
  m_scriptCache->sharedBytecode = std::move(cache);
}

void LuaRoot::loadScript(String const& assetPath) {
  if(m_scriptCache->sharedBytecode)m_scriptCache->sharedBytecode->erase(m_scriptCache->sharedKey(assetPath));
  m_scriptCache->loadScript(*m_luaEngine, assetPath);
}

bool LuaRoot::scriptLoaded(String const& assetPath) const {
  return m_scriptCache->scriptLoaded(assetPath);
}

void LuaRoot::unloadScript(String const& assetPath) {
  m_scriptCache->unloadScript(assetPath);
}

void LuaRoot::restart() {
  shutdown();

  auto& root = Root::singleton();

  STAR_EXPLORATION_SCOPE(rootConfig,Switch2ExplorationProfile::Kind::VmRootConfig,"before-engine");
  m_scriptCache->safeMode = root.configuration()->get("safeScripts").toBool();
  rootConfig.stop();
  m_luaEngine = LuaEngine::create(m_scriptCache->safeMode);
  STAR_EXPLORATION_SCOPE(rootLimits,Switch2ExplorationProfile::Kind::VmRootConfig,"engine-limits");

  m_luaEngine->setRecursionLimit(root.configuration()->get("scriptRecursionLimit").toUInt());
  m_luaEngine->setInstructionLimit(root.configuration()->get("scriptInstructionLimit").toUInt());
  m_luaEngine->setProfilingEnabled(root.configuration()->get("scriptProfilingEnabled").toBool());
  m_luaEngine->setInstructionMeasureInterval(root.configuration()->get("scriptInstructionMeasureInterval").toUInt());
}

void LuaRoot::shutdown() {
  // Per-root teardown must not discard the statistics-owned serialized store.
  m_scriptCache->clear();

  if (!m_luaEngine)
    return;

  auto profile = m_luaEngine->getProfile();
  if (!profile.empty()) {
    profile.sort([](auto const& a, auto const& b) {
        return a.totalTime > b.totalTime;
      });

    std::function<Json (LuaProfileEntry const&)> jsonFromProfileEntry = [&](LuaProfileEntry const& entry) -> Json {
        JsonObject profile;
        profile.set("function", entry.name.value("<function>"));
        profile.set("scope", entry.nameScope.value("?"));
        profile.set("source", strf("{}:{}", entry.source, entry.sourceLine));
        profile.set("self", entry.selfTime);
        profile.set("total", entry.totalTime);
        List<LuaProfileEntry> calls;
        for (auto p : entry.calls)
          calls.append(*p.second);
        profile.set("calls", calls.sorted([](auto const& a, auto const& b) { return a.totalTime > b.totalTime; }).transformed(jsonFromProfileEntry));
        return profile;
      };

    String profileSummary = Json(profile.transformed(jsonFromProfileEntry)).repr(1);

    if (!File::isDirectory(m_storageDirectory)) {
      Logger::info("Creating Pluto/Lua storage directory");
      File::makeDirectory(m_storageDirectory);
    }

    String filename = strf("{}.luaprofile", Time::printCurrentDateAndTime("<year>-<month>-<day>-<hours>-<minutes>-<seconds>-<millis>"));
    String path = File::relativeTo(m_storageDirectory, filename);
    Logger::info("Writing Pluto/Lua profile {}", filename);
    File::writeFile(profileSummary, path);
  }

  collectGarbage();
  // FezzedOne: Hacky, but fixes a major memory leak.
  // Had to remove the `zero` hack. Argh.
  m_luaEngine.reset();
}

LuaContext LuaRoot::createContext(String const& script) {
  return createContext(StringList{script});
}

LuaContext LuaRoot::createContext(StringList const& scriptPaths) {
  // FezzedOne: Fix for a segfault that happens when the game attempts to initialise a pane script context while the player
  // is in the middle of warping to another (or the same) world. Also fixes various other segfaults related
  // to Lua script context initialisation.
  if (!m_luaEngine)
    throw LuaException("Pluto/Lua engine not initialised");

  auto newContext = m_luaEngine->createContext();

  auto cache = m_scriptCache;
  newContext.setRequireFunction([cache](LuaContext& context, LuaString const& module) {
    if (!context.get("_SBLOADED").is<LuaTable>())
      context.set("_SBLOADED", context.createTable());
    auto t = context.get<LuaTable>("_SBLOADED");
    if (!t.contains(module)) {
      t.set(module, true);
      cache->loadContextScript(context, module.toString());
    }
  });

  /* FezzedOne: Removed this safeScripts version of `loadstring`, since fixing the memory leak it caused makes
     all `loadstring` calls cause segfaults (if that wasn't the behaviour before). `/run` will now require `safeScripts` to be off in order to do anything. */
  // newContext.set("loadstring", m_luaEngine->createFunction([&newContext](String const& source, Maybe<String> const& name, Maybe<LuaValue> const& env) -> LuaFunction {
  //   String functionName = name ? strf("loadstring: {}", *name) : "loadstring";
  //   return newContext.engine().createFunctionFromSource(newContext.handleIndex(), source.utf8Ptr(), source.utf8Size(), functionName.utf8Ptr());
  // }));

  auto assets = Root::singleton().assets();

  for (auto const& scriptPath : scriptPaths) {
    if (assets->assetExists(scriptPath))
      cache->loadContextScript(newContext, scriptPath);
    else
      Logger::error("Script '{}' does not exist", scriptPath);
  }

  for (auto const& callbackPair : m_luaCallbacks)
    newContext.setCallbacks(callbackPair.first, callbackPair.second);

  return newContext;
}

void LuaRoot::collectGarbage(Maybe<unsigned> steps) {
  if (m_luaEngine)
    m_luaEngine->collectGarbage(steps);
}

void LuaRoot::setAutoGarbageCollection(bool autoGarbageCollection) {
  if (m_luaEngine)
    m_luaEngine->setAutoGarbageCollection(autoGarbageCollection);
}

void LuaRoot::tuneAutoGarbageCollection(float pause, float stepMultiplier) {
  if (m_luaEngine)
    m_luaEngine->tuneAutoGarbageCollection(pause, stepMultiplier);
}

size_t LuaRoot::luaMemoryUsage() const {
  return m_luaEngine ? m_luaEngine->memoryUsage() : 0;
}

size_t LuaRoot::scriptCacheMemoryUsage() const {
  return m_luaEngine ? m_scriptCache->memoryUsage() : 0;
}

void LuaRoot::clearScriptCache() const {
  if(m_scriptCache->sharedBytecode)m_scriptCache->sharedBytecode->clear();
  return m_scriptCache->clear();
}

void LuaRoot::addCallbacks(String const& groupName, LuaCallbacks const& callbacks) {
  m_luaCallbacks[groupName] = callbacks;
}

LuaEngine& LuaRoot::luaEngine() const {
  return *m_luaEngine;
}

void LuaRoot::ScriptCache::loadScript(LuaEngine& engine, String const& assetPath) {
  auto assets = Root::singleton().assets();
  RecursiveMutexLocker locker(mutex);
  if(sharedBytecode) {
    STAR_EXPLORATION_SCOPE(lookupTrace,Switch2ExplorationProfile::Kind::StatsBytecodeLookup,assetPath.utf8Ptr());
    auto source=assets->bytes(assetPath);
    auto result=sharedBytecode->get(sharedKey(assetPath),source,[&](ByteArray const& bytes) {
      STAR_EXPLORATION_COUNT(Switch2ExplorationProfile::Counter::StatsBytecodeMiss);
      STAR_EXPLORATION_SCOPE(compileTrace,Switch2ExplorationProfile::Kind::StatsCompile,assetPath.utf8Ptr(),bytes.size());
      return engine.compile(bytes,assetPath);
    });
    if(result.hit)STAR_EXPLORATION_COUNT(Switch2ExplorationProfile::Counter::StatsBytecodeHit);
    STAR_EXPLORATION_COUNT(Switch2ExplorationProfile::Counter::StatsBytecodeEvict,result.evicted);
    Switch2IoProfile::cache(result.hit ? Switch2IoProfile::Cache::ScriptHit : Switch2IoProfile::Cache::ScriptMiss);
    scripts[assetPath]=*result.code;
  } else {
    Switch2IoProfile::cache(Switch2IoProfile::Cache::ScriptMiss);
    scripts[assetPath] = engine.compile(*assets->bytes(assetPath), assetPath);
  }
}

bool LuaRoot::ScriptCache::scriptLoaded(String const& assetPath) const {
  RecursiveMutexLocker locker(mutex);
  return scripts.contains(assetPath);
}

void LuaRoot::ScriptCache::unloadScript(String const& assetPath) {
  RecursiveMutexLocker locker(mutex);
  if(sharedBytecode)sharedBytecode->erase(sharedKey(assetPath));
  scripts.remove(assetPath);
}

void LuaRoot::ScriptCache::clear() {
  RecursiveMutexLocker locker(mutex);
  scripts.clear();
}

void LuaRoot::ScriptCache::loadContextScript(LuaContext& context, String const& assetPath) {
  ZoneScoped;
  RecursiveMutexLocker locker(mutex);
  if (!scriptLoaded(assetPath))
    loadScript(context.engine(), assetPath);
  else
    Switch2IoProfile::cache(Switch2IoProfile::Cache::ScriptHit);
  if(sharedBytecode) {
    STAR_EXPLORATION_SCOPE(loadTrace,Switch2ExplorationProfile::Kind::StatsBytecodeLoad,assetPath.utf8Ptr());
    context.load(scripts.get(assetPath));
  } else context.load(scripts.get(assetPath));
}

size_t LuaRoot::ScriptCache::memoryUsage() const {
  RecursiveMutexLocker locker(mutex);
  size_t total = 0;
  for (auto const& p : scripts)
    total += p.second.size();
  return total;
}

}
