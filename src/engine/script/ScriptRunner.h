#pragma once

#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/script/ScriptContext.h"
#include "engine/script/ScriptRegistry.h"

#include <entt/entt.hpp>

#include <memory>
#include <string>
#include <type_traits>
#include <vector>

// A script is a plain struct stored as a component. Every hook is optional:
//   void onCreate(ScriptContext&);              when added
//   void onStart(ScriptContext&);               before its first update
//   void onUpdate(ScriptContext&);              every frame
//   void onFixedUpdate(ScriptContext&);         every fixed step
//   void onLateUpdate(ScriptContext&);          after all updates
//   void onDestroy(ScriptContext&);             when removed or its entity is destroyed
//   void onTriggerEnter(ScriptContext&, GameObject other);  a trigger collider of either
//   void onTriggerStay(ScriptContext&, GameObject other);   object started, keeps, or
//   void onTriggerExit(ScriptContext&, GameObject other);   stopped touching the other's colliders
//   void onCollisionEnter(ScriptContext&, const Collision&);  this object's body (its Rigidbody's or its
//   void onCollisionStay(ScriptContext&, const Collision&);   static colliders') started, keeps, or
//   void onCollisionExit(ScriptContext&, const Collision&);   stopped touching another body. Needs a
//                                                              dynamic Rigidbody on one of the two.
// The update hooks may also take the step as a second parameter, (ScriptContext&, float dt);
// it's the same value as Time::deltaTime().
// Optional statics:
//   static constexpr int order = 0;              lower runs first
//   static void fields(ComponentInfo&);          inspector fields

template<typename T>
concept HasOnCreate = requires(T& t, ScriptContext& c) { t.onCreate(c); };
template<typename T>
concept HasOnStart = requires(T& t, ScriptContext& c) { t.onStart(c); };
template<typename T>
concept HasOnDestroy = requires(T& t, ScriptContext& c) { t.onDestroy(c); };
// Update hooks come with or without dt
template<typename T>
concept HasOnUpdate = requires(T& t, ScriptContext& c, float dt) { t.onUpdate(c, dt); } ||
                      requires(T& t, ScriptContext& c) { t.onUpdate(c); };
template<typename T>
concept HasOnFixedUpdate = requires(T& t, ScriptContext& c, float dt) { t.onFixedUpdate(c, dt); } ||
                           requires(T& t, ScriptContext& c) { t.onFixedUpdate(c); };
template<typename T>
concept HasOnLateUpdate = requires(T& t, ScriptContext& c, float dt) { t.onLateUpdate(c, dt); } ||
                          requires(T& t, ScriptContext& c) { t.onLateUpdate(c); };
template<typename T>
concept HasFields = requires(ComponentInfo& info) { T::fields(info); };
template<typename T>
concept HasOnTriggerEnter = requires(T& t, ScriptContext& c, GameObject o) { t.onTriggerEnter(c, o); };
template<typename T>
concept HasOnTriggerStay = requires(T& t, ScriptContext& c, GameObject o) { t.onTriggerStay(c, o); };
template<typename T>
concept HasOnTriggerExit = requires(T& t, ScriptContext& c, GameObject o) { t.onTriggerExit(c, o); };
template<typename T>
concept HasOnCollisionEnter = requires(T& t, ScriptContext& c, const Collision& o) { t.onCollisionEnter(c, o); };
template<typename T>
concept HasOnCollisionStay = requires(T& t, ScriptContext& c, const Collision& o) { t.onCollisionStay(c, o); };
template<typename T>
concept HasOnCollisionExit = requires(T& t, ScriptContext& c, const Collision& o) { t.onCollisionExit(c, o); };

template<typename T>
constexpr int scriptOrder()
{
    if constexpr (requires { T::order; })
        return T::order;
    else
        return 0;
}

// One loop per script type per hook: contiguous storage, direct (inlinable) calls.
// A type without a hook gets no loop for it.
class ScriptRunner
{
private:
    using HookFn = void (*)(Scene&, float);

    struct Entry
    {
        Scene* scene = nullptr;
        int order = 0;
        entt::id_type type = 0;  // entt::type_hash of the script, its storage's id
        std::string id;          // its ComponentInfo id
        HookFn update = nullptr;
        HookFn fixedUpdate = nullptr;
        HookFn lateUpdate = nullptr;
        void (*start)(Scene&, entt::entity) = nullptr;
        void (*trigger)(Scene&, const TriggerEvent&) = nullptr;
        void (*collision)(Scene&, const CollisionEvent&) = nullptr;
        void (*disconnect)(entt::registry&, Entry&) = nullptr;
        std::vector<entt::entity> pendingStart;
        bool* anyPendingStart = nullptr;
    };

    Scene& m_scene;
    ComponentRegistry& m_components;
    std::vector<std::unique_ptr<Entry>> m_entries;  // sorted by order; signals point into them
    bool m_anyPendingStart = false;

    template<typename T>
    static void onConstruct(Entry& entry, entt::registry& registry, entt::entity e)
    {
        if constexpr (HasOnCreate<T>) {
            ScriptContext ctx{*entry.scene, e};
            registry.get<T>(e).onCreate(ctx);
        }
        if constexpr (HasOnStart<T>) {
            entry.pendingStart.push_back(e);
            *entry.anyPendingStart = true;
        }
    }

    template<typename T>
    static void onDestroy(Entry& entry, entt::registry& registry, entt::entity e)
    {
        ScriptContext ctx{*entry.scene, e};
        registry.get<T>(e).onDestroy(ctx);
    }

    template<typename T>
    static void onRemoved(Entry& entry, entt::registry& registry, entt::entity e)
    {
        // A recreated entity can reuse the id; it must not start twice
        std::erase(entry.pendingStart, e);
        if (Scheduler* scheduler = registry.ctx().find<Scheduler>())
            scheduler->onScriptRemoved(e, entt::type_hash<T>::value());
        if (EventListeners* listeners = registry.try_get<EventListeners>(e))
            listeners->removeScript(entt::type_hash<T>::value());
    }

    void runStarts();
    void run(HookFn Entry::*hook, float dt);

public:
    ScriptRunner(Scene& scene, ComponentRegistry& components) : m_scene(scene), m_components(components) {}
    ~ScriptRunner();

    ScriptRunner(const ScriptRunner&) = delete;
    ScriptRunner& operator=(const ScriptRunner&) = delete;

    // Lower order runs first. Returns the reflection entry so more fields can be chained on.
    template<typename T>
    ComponentInfo& add(std::string name, int order = scriptOrder<T>());

    // Adds every REGISTER_SCRIPT type, plus more (a script library's, see ScriptModule),
    // sorted by name so the editor lists them stably
    void registerAll(const std::vector<ScriptRegistration>& more = {});

    // Forgets every script type: disconnects their hooks and drops their reflection entries.
    // Leaves the components in the registry; see ScriptHotReload, which discards them.
    void clear();
    struct ScriptType
    {
        entt::id_type type;  // entt::type_hash, the id of its storage
        std::string id;      // its ComponentInfo id
    };
    // Every script type, in run order
    std::vector<ScriptType> types() const;

    void update(float dt)      { run(&Entry::update, dt); }
    void fixedUpdate(float dt) { run(&Entry::fixedUpdate, dt); }
    void lateUpdate(float dt)  { run(&Entry::lateUpdate, dt); }
    // A fixed step's trigger and collision events, from PhysicsWorld::step
    void triggers(const std::vector<TriggerEvent>& events);
    void collisions(const std::vector<CollisionEvent>& events);
};

template<typename T>
ComponentInfo& ScriptRunner::add(std::string name, int order)
{
    static_assert(!std::is_empty_v<T>, "a script needs at least one data member");

    auto entry = std::make_unique<Entry>();
    entry->scene = &m_scene;
    entry->order = order;
    entry->type = entt::type_hash<T>::value();
    entry->id = name;
    entry->anyPendingStart = &m_anyPendingStart;

    if constexpr (HasOnUpdate<T>) {
        entry->update = [](Scene& scene, float dt) {
            auto& transforms = scene.registry().storage<Transform>();
            for (auto [e, script] : scene.registry().view<T>(entt::exclude<Disabled>).each()) {
                ScriptContext ctx{scene, e, &transforms};
                if constexpr (requires { script.onUpdate(ctx, dt); })
                    script.onUpdate(ctx, dt);
                else
                    script.onUpdate(ctx);
            }
        };
    }
    if constexpr (HasOnFixedUpdate<T>) {
        entry->fixedUpdate = [](Scene& scene, float dt) {
            auto& transforms = scene.registry().storage<Transform>();
            for (auto [e, script] : scene.registry().view<T>(entt::exclude<Disabled>).each()) {
                ScriptContext ctx{scene, e, &transforms};
                if constexpr (requires { script.onFixedUpdate(ctx, dt); })
                    script.onFixedUpdate(ctx, dt);
                else
                    script.onFixedUpdate(ctx);
            }
        };
    }
    if constexpr (HasOnLateUpdate<T>) {
        entry->lateUpdate = [](Scene& scene, float dt) {
            auto& transforms = scene.registry().storage<Transform>();
            for (auto [e, script] : scene.registry().view<T>(entt::exclude<Disabled>).each()) {
                ScriptContext ctx{scene, e, &transforms};
                if constexpr (requires { script.onLateUpdate(ctx, dt); })
                    script.onLateUpdate(ctx, dt);
                else
                    script.onLateUpdate(ctx);
            }
        };
    }
    if constexpr (HasOnTriggerEnter<T> || HasOnTriggerStay<T> || HasOnTriggerExit<T>) {
        entry->trigger = [](Scene& scene, const TriggerEvent& event) {
            entt::registry& registry = scene.registry();
            if (!registry.valid(event.self) || registry.all_of<Disabled>(event.self))
                return;
            T* script = registry.try_get<T>(event.self);
            if (!script)
                return;
            ScriptContext ctx{scene, event.self};
            const GameObject other(scene, event.other);
            switch (event.phase) {
            case TriggerPhase::Enter:
                if constexpr (HasOnTriggerEnter<T>)
                    script->onTriggerEnter(ctx, other);
                break;
            case TriggerPhase::Stay:
                if constexpr (HasOnTriggerStay<T>)
                    script->onTriggerStay(ctx, other);
                break;
            case TriggerPhase::Exit:
                if constexpr (HasOnTriggerExit<T>)
                    script->onTriggerExit(ctx, other);
                break;
            }
        };
    }
    if constexpr (HasOnCollisionEnter<T> || HasOnCollisionStay<T> || HasOnCollisionExit<T>) {
        entry->collision = [](Scene& scene, const CollisionEvent& event) {
            entt::registry& registry = scene.registry();
            if (!registry.valid(event.self) || registry.all_of<Disabled>(event.self))
                return;
            T* script = registry.try_get<T>(event.self);
            if (!script)
                return;
            ScriptContext ctx{scene, event.self};
            const Collision collision{GameObject(scene, event.other), event.point, event.normal,
                                      event.relativeVelocity};
            switch (event.phase) {
            case ContactPhase::Enter:
                if constexpr (HasOnCollisionEnter<T>)
                    script->onCollisionEnter(ctx, collision);
                break;
            case ContactPhase::Stay:
                if constexpr (HasOnCollisionStay<T>)
                    script->onCollisionStay(ctx, collision);
                break;
            case ContactPhase::Exit:
                if constexpr (HasOnCollisionExit<T>)
                    script->onCollisionExit(ctx, collision);
                break;
            }
        };
    }
    if constexpr (HasOnStart<T>) {
        entry->start = [](Scene& scene, entt::entity e) {
            entt::registry& registry = scene.registry();
            if (!registry.valid(e) || !registry.all_of<T>(e))
                return;
            ScriptContext ctx{scene, e};
            registry.get<T>(e).onStart(ctx);
        };
    }

    entt::registry& registry = m_scene.registry();
    if constexpr (HasOnCreate<T> || HasOnStart<T>)
        registry.on_construct<T>().template connect<&ScriptRunner::onConstruct<T>>(*entry);
    if constexpr (HasOnDestroy<T>)
        registry.on_destroy<T>().template connect<&ScriptRunner::onDestroy<T>>(*entry);
    registry.on_destroy<T>().template connect<&ScriptRunner::onRemoved<T>>(*entry);
    entry->disconnect = [](entt::registry& r, Entry& en) {
        r.on_construct<T>().disconnect(&en);
        r.on_destroy<T>().disconnect(&en);
    };

    auto pos = m_entries.begin();
    while (pos != m_entries.end() && (*pos)->order <= order)
        ++pos;
    m_entries.insert(pos, std::move(entry));

    ComponentInfo& info = m_components.add<T>(std::move(name));
    info.isScript = true;
    if constexpr (HasFields<T>)
        T::fields(info);
    return info;
}
