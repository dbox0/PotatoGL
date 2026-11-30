#include "ScriptRunner.h"

#include "engine/script/ScriptRegistry.h"

#include <algorithm>

ScriptRunner::~ScriptRunner()
{
    for (auto& entry : m_entries)
        entry->disconnect(m_scene.registry(), *entry);
}

void ScriptRunner::registerAll(const std::vector<ScriptRegistration>& more)
{
    std::vector<ScriptRegistration> registrations = scriptRegistrations();
    registrations.insert(registrations.end(), more.begin(), more.end());
    std::sort(registrations.begin(), registrations.end(),
              [](const ScriptRegistration& a, const ScriptRegistration& b) { return a.name < b.name; });
    for (const ScriptRegistration& r : registrations)
        r.add(*this);
}

void ScriptRunner::clear()
{
    for (auto& entry : m_entries)
        entry->disconnect(m_scene.registry(), *entry);
    m_entries.clear();
    m_anyPendingStart = false;
    m_components.removeScripts();
}

std::vector<ScriptRunner::ScriptType> ScriptRunner::types() const
{
    std::vector<ScriptType> out;
    out.reserve(m_entries.size());
    for (const auto& entry : m_entries)
        out.push_back({entry->type, entry->id});
    return out;
}

void ScriptRunner::runStarts()
{
    if (!m_anyPendingStart)
        return;
    m_anyPendingStart = false;
    for (auto& entry : m_entries) {
        if (entry->pendingStart.empty())
            continue;
        std::vector<entt::entity> pending;
        pending.swap(entry->pendingStart);
        for (const entt::entity e : pending)
            entry->start(m_scene, e);
    }
}

void ScriptRunner::run(HookFn Entry::*hook, float dt)
{
    runStarts();
    for (auto& entry : m_entries) {
        if (const HookFn fn = (*entry).*hook)
            fn(m_scene, dt);
    }
    m_scene.flushDeferred();
}

void ScriptRunner::triggers(const std::vector<TriggerEvent>& events)
{
    if (events.empty())
        return;
    for (const TriggerEvent& event : events) {
        for (auto& entry : m_entries) {
            if (entry->trigger)
                entry->trigger(m_scene, event);
        }
    }
    m_scene.flushDeferred();
}

void ScriptRunner::collisions(const std::vector<CollisionEvent>& events)
{
    if (events.empty())
        return;
    for (const CollisionEvent& event : events) {
        for (auto& entry : m_entries) {
            if (entry->collision)
                entry->collision(m_scene, event);
        }
    }
    m_scene.flushDeferred();
}
