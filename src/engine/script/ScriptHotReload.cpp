#include "ScriptHotReload.h"

#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/scene/SceneSerializer.h"
#include "engine/script/EventListeners.h"
#include "engine/script/Scheduler.h"
#include "engine/script/ScriptRunner.h"

#include <algorithm>
#include <cstdio>

void ScriptHotReload::prepareStorage(entt::registry& registry) const
{
    // What script templates (ScriptRunner, ScriptContext, GameObject) touch beyond the
    // registered components
    (void)registry.storage<Transform>();
    (void)registry.storage<WorldTransform>();
    (void)registry.storage<Name>();
    (void)registry.storage<Relationship>();
    (void)registry.storage<Tag>();
    (void)registry.storage<Layer>();
    (void)registry.storage<Disabled>();
    (void)registry.storage<Dead>();
    (void)registry.storage<EventListeners>();
    for (const auto& info : m_components.all()) {
        if (!info->isScript && info->prepare)
            info->prepare(registry);
    }
}

void ScriptHotReload::rebuildLibraryStorage(entt::registry& registry, Scene* scene, const ScriptModule& library) const
{
    std::vector<entt::id_type> owned;
    for (auto [id, pool] : registry.storage()) {
        if (library.owns(*reinterpret_cast<void* const*>(&pool)))
            owned.push_back(id);
    }
    for (const entt::id_type id : owned) {
        const auto* pool = registry.storage(id);
        const ComponentInfo* info = nullptr;
        for (const auto& candidate : m_components.all()) {
            if (!candidate->isScript && candidate->type == id)
                info = candidate.get();
        }
        // A registered component: carry its values over to storage the executable builds
        std::vector<std::pair<entt::entity, std::string>> values;
        if (info && scene) {
            for (const entt::entity e : *pool)
                values.emplace_back(e, saveComponent(*info, *scene, e));
        } else if (!pool->empty()) {
            std::printf("Script reload: dropped %zu %.*s, storage made by script code\n", pool->size(),
                        static_cast<int>(pool->info().name().size()), pool->info().name().data());
        }
        registry.reset(id);
        if (info) {
            info->prepare(registry);
            for (const auto& [e, data] : values)
                loadComponent(*info, *scene, e, data);
        }
    }
}

bool ScriptHotReload::loadInitial(std::string* error)
{
    if (!available())
        return true;
    prepareStorage(m_scene.registry());
    auto module = std::make_unique<ScriptModule>(m_path, ++m_loads);
    const bool ok = module->load(error);
    if (ok)
        m_module = std::move(module);
    m_scripts.registerAll(m_module ? m_module->registrations() : std::vector<ScriptRegistration>{});
    return ok;
}

ScriptHotReload::Result ScriptHotReload::reload(const std::vector<entt::registry*>& others)
{
    Result result;
    if (!available()) {
        result.error = "Scripts are linked into the executable; there's no library to reload";
        return result;
    }

    // 1. The new code first: a library that won't load leaves the old one running
    auto next = std::make_unique<ScriptModule>(m_path, ++m_loads);
    if (!next->load(&result.error))
        return result;

    // Queued work may be script code
    m_scene.flushDeferred();

    // 2. Save every script component, by object uuid so nothing depends on entity ids
    struct Saved
    {
        entt::entity entity;
        std::uint64_t uuid;
        std::string id;
        std::string data;
    };
    std::vector<Saved> saved;
    entt::registry& registry = m_scene.registry();
    const std::vector<ScriptRunner::ScriptType> types = m_scripts.types();
    Scheduler* scheduler = registry.ctx().find<Scheduler>();
    for (const ScriptRunner::ScriptType& type : types) {
        const ComponentInfo* info = m_components.find(type.id);
        const auto* pool = registry.storage(type.type);
        if (!info || !pool)
            continue;
        const std::vector<entt::entity> entities(pool->begin(), pool->end());
        for (const entt::entity e : entities) {
            if (!registry.valid(e))
                continue;
            saved.push_back({e, m_scene.uuidOf(e), type.id, saveComponent(*info, m_scene, e)});
            // Timers, coroutines and event handlers the script started live in its code
            if (scheduler)
                scheduler->onScriptRemoved(e, type.type);
            if (EventListeners* listeners = registry.try_get<EventListeners>(e))
                listeners->removeScript(type.type);
        }
    }

    // 3. Nothing may point into the old code once it's unloaded: hooks, reflection, and
    //    the storage (its vtable and destructor are the library's)
    m_scripts.clear();
    for (const ScriptRunner::ScriptType& type : types) {
        registry.reset(type.type);
        for (entt::registry* other : others) {
            if (other)
                other->reset(type.type);
        }
    }

    // 4. Storage the old code built, before its vtables go
    if (m_module) {
        rebuildLibraryStorage(registry, &m_scene, *m_module);
        for (entt::registry* other : others) {
            if (other)
                rebuildLibraryStorage(*other, nullptr, *m_module);
        }
    }
    prepareStorage(registry);

    // 5. Swap
    if (m_module)
        m_module->unload();
    m_module = std::move(next);
    m_scripts.registerAll(m_module->registrations());
    result.scripts = static_cast<int>(m_scripts.types().size());

    // 6. Put the components back. onCreate runs as each is added, as when a scene loads.
    const auto restore = [&](entt::entity e, const std::string& id, const std::string& data) {
        const ComponentInfo* info = m_components.find(id);
        if (!info || !info->isScript || !registry.valid(e))
            return false;
        if (loadComponent(*info, m_scene, e, data))
            ++result.restored;
        return true;
    };
    for (const Saved& s : saved) {
        if (restore(s.entity, s.id, s.data))
            continue;
        if (registry.valid(s.entity) && s.uuid != 0)
            m_orphans[{s.uuid, s.id}] = s.data;
        if (std::find(result.missing.begin(), result.missing.end(), s.id) == result.missing.end())
            result.missing.push_back(s.id);
    }
    // Scripts that vanished on an earlier reload and are back
    for (auto it = m_orphans.begin(); it != m_orphans.end();) {
        const entt::entity e = m_scene.findByUuid(it->first.first);
        const bool alive = e != entt::null && e != m_scene.root() && registry.valid(e);
        const ComponentInfo* info = m_components.find(it->first.second);
        if (!alive) {
            it = m_orphans.erase(it);
        } else if (info && info->isScript) {
            if (!info->has(registry, e))  // else it was added again by hand meanwhile
                restore(e, it->first.second, it->second);
            it = m_orphans.erase(it);
        } else {
            ++it;
        }
    }
    result.ok = true;
    return result;
}
