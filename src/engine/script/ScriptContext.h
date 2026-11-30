#pragma once

#include "engine/core/EventBus.h"
#include "engine/core/Input.h"
#include "engine/physics/Physics.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"
#include "engine/script/EventListeners.h"
#include "engine/script/GameObject.h"

#include <Potato/Core/Time.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace detail
{
template<typename>
struct MethodClass;

template<typename Class, typename Ret, typename... Args>
struct MethodClass<Ret (Class::*)(Args...)>
{
    using Type = Class;
};
}  // namespace detail

// What a script hook gets: its own entity plus the scene. Built on the stack per call.
struct ScriptContext
{
    using TransformStorage = entt::storage_for_t<Transform>;

    Scene& scene;
    entt::entity self;

private:
    TransformStorage* m_transforms;
    // Stays valid for one hook: Transforms are only added mid-hook (pages don't move),
    // never removed, since destruction is deferred
    Transform* m_transform = nullptr;

public:
    ScriptContext(Scene& s, entt::entity e, TransformStorage* transforms = nullptr)
        : scene(s), self(e), m_transforms(transforms) {}

    entt::registry& registry() { return scene.registry(); }

    // --- Unity style. See GameObject for everything an object handle can do. ---

    // This script's object, or a handle for another one (an entt::entity field, say)
    GameObject gameObject() const { return GameObject(scene, self); }
    GameObject gameObject(entt::entity e) const { return GameObject(scene, e); }

    // On this script's object; nullptr if it doesn't have one
    template<typename T>
    T* getComponent() { return scene.registry().try_get<T>(self); }
    template<typename T>
    bool hasComponent() { return scene.registry().all_of<T>(self); }
    // Replaces one it already has. Never add the calling script's own type here.
    template<typename T, typename... Args>
    T& addComponent(Args&&... args) { return gameObject().addComponent<T>(std::forward<Args>(args)...); }
    // Once the current hooks finish, so a script can remove itself
    template<typename T>
    void removeComponent() { gameObject().removeComponent<T>(); }
    template<typename T>
    T* getComponentInParent() { return gameObject().getComponentInParent<T>(); }
    template<typename T>
    T* getComponentInChildren() { return gameObject().getComponentInChildren<T>(); }

    // First object with this name anywhere in the scene; empty if there's none
    GameObject find(std::string_view name)
    {
        for (auto [e, n] : scene.registry().view<Name>().each()) {
            if (e != scene.root() && n.value == name)
                return GameObject(scene, e);
        }
        return {};
    }

    // Any object's T (the first one found), or nullptr: ctx.findObjectOfType<PlayerHealth>()
    template<typename T>
    T* findObjectOfType()
    {
        auto view = scene.registry().view<T>();
        return view.begin() == view.end() ? nullptr : &view.template get<T>(*view.begin());
    }

    // Every object that has a T
    template<typename T>
    std::vector<GameObject> findObjectsOfType()
    {
        std::vector<GameObject> out;
        for (const entt::entity e : scene.registry().view<T>())
            out.emplace_back(scene, e);
        return out;
    }

    // A new empty object (with a Transform); empty parent = top level
    GameObject createGameObject(std::string name = "GameObject", GameObject parent = {})
    {
        return GameObject(scene, scene.createGameObject(std::move(name), parent ? parent.entity() : entt::null));
    }

    // --- Physics queries (see engine/physics/Physics.h) ---

    bool raycast(const glm::vec3& origin, const glm::vec3& direction, RaycastHit& hit,
                 float maxDistance = physics::Infinity, std::uint32_t layerMask = physics::AllLayers,
                 physics::Triggers triggers = physics::Triggers::Ignore) const
    {
        return physics::raycast(scene, origin, direction, hit, maxDistance, layerMask, triggers);
    }
    std::vector<RaycastHit> raycastAll(const glm::vec3& origin, const glm::vec3& direction,
                                       float maxDistance = physics::Infinity, std::uint32_t layerMask = physics::AllLayers,
                                       physics::Triggers triggers = physics::Triggers::Ignore) const
    {
        return physics::raycastAll(scene, origin, direction, maxDistance, layerMask, triggers);
    }
    std::vector<GameObject> overlapSphere(const glm::vec3& center, float radius,
                                          std::uint32_t layerMask = physics::AllLayers,
                                          physics::Triggers triggers = physics::Triggers::Ignore) const
    {
        std::vector<GameObject> out;
        for (const entt::entity e : physics::overlapSphere(scene, center, radius, layerMask, triggers))
            out.emplace_back(scene, e);
        return out;
    }

    // --- Rigidbody of this object (see PhysicsWorld). Apply forces in onFixedUpdate: a
    // Force lasts one step, and frames can run zero or several steps. ---

    PhysicsWorld& physics() const { return scene.registry().ctx().get<PhysicsWorld>(); }
    glm::vec3 velocity() const { return physics().velocity(self); }
    void setVelocity(const glm::vec3& v) const { physics().setVelocity(self, v); }
    glm::vec3 angularVelocity() const { return physics().angularVelocity(self); }
    void setAngularVelocity(const glm::vec3& v) const { physics().setAngularVelocity(self, v); }
    void addForce(const glm::vec3& force, physics::ForceMode mode = physics::ForceMode::Force) const
    {
        physics().addForce(self, force, mode);
    }
    void addForceAtPosition(const glm::vec3& force, const glm::vec3& point,
                            physics::ForceMode mode = physics::ForceMode::Force) const
    {
        physics().addForceAtPosition(self, force, point, mode);
    }
    void addTorque(const glm::vec3& torque, physics::ForceMode mode = physics::ForceMode::Force) const
    {
        physics().addTorque(self, torque, mode);
    }

    // --- CharacterController of this object (see PhysicsWorld::moveCharacter) ---

    // Moves by motion (world space, m) now, sliding along what it hits; no gravity.
    // Returns CollisionFlags bits. The controller's isGrounded, velocity etc. follow.
    std::uint8_t move(const glm::vec3& motion) const
    {
        return physics().moveCharacter(scene, self, motion, potato::Time::deltaTime());
    }
    // Moves at speed (m/s) horizontally and falls with gravity; returns isGrounded
    bool simpleMove(const glm::vec3& speed) const
    {
        return physics().simpleMoveCharacter(scene, self, speed, potato::Time::deltaTime());
    }

    // --- Lower level: the raw registry, for the calling object ---

    template<typename T>
    T& get() { return scene.registry().get<T>(self); }

    template<typename T>
    T* tryGet() { return scene.registry().try_get<T>(self); }

    template<typename T>
    bool has() { return scene.registry().all_of<T>(self); }

    // Never add the calling script's own type here; use defer() for that
    template<typename T, typename... Args>
    decltype(auto) add(Args&&... args)
    {
        return scene.registry().emplace_or_replace<T>(self, std::forward<Args>(args)...);
    }

    Transform& transform()
    {
        if (!m_transform)
            m_transform = m_transforms ? &m_transforms->get(self) : &get<Transform>();
        return *m_transform;
    }
    const Input& input() { return scene.registry().ctx().get<Input>(); }

    // An Input Action of the PlayerInput on this object (or its nearest ancestor with one,
    // else the scene's first): "Jump" in its current map, or "Map/Jump". Reads zero if
    // there's no such action. See engine/input/InputActions.h.
    const InputActionState& action(std::string_view name)
    {
        const PlayerInput* player = findPlayerInput(scene, self);
        return player ? player->action(name) : noInputAction();
    }
    PlayerInput* playerInput() { return findPlayerInput(scene, self); }

    void destroy() { scene.registry().emplace_or_replace<Dead>(self); }

    EventBus* events() { return scene.registry().ctx().find<EventBus>(); }

    // Listeners run now
    template<typename E>
    void emit(const E& e)
    {
        if (EventBus* bus = events())
            bus->emit(e);
    }

    // Delivered when App flushes the bus, after the game update
    template<typename E>
    void enqueue(E e)
    {
        if (EventBus* bus = events())
            bus->enqueue(std::move(e));
    }

    // Calls (script.*Method)(ctx, event) on this entity's script while it exists and isn't
    // Disabled: ctx.on<PlayerDamaged, &Hud::onDamaged>(). Call from onStart, not onCreate,
    // so loading a scene in Edit mode doesn't subscribe.
    template<typename E, auto Method>
    void on()
    {
        using Script = typename detail::MethodClass<decltype(Method)>::Type;
        EventBus* bus = events();
        if (!bus)
            return;
        Scene* target = &scene;
        const entt::entity e = self;
        Connection connection = bus->on<E>([target, e](const E& event) {
            entt::registry& r = target->registry();
            if (!r.valid(e) || r.all_of<Disabled>(e))
                return;
            if (Script* script = r.try_get<Script>(e)) {
                ScriptContext ctx{*target, e};
                (script->*Method)(ctx, event);
            }
        });
        scene.registry().get_or_emplace<EventListeners>(self).entries.push_back(
            {entt::type_hash<Script>::value(), std::move(connection)});
    }

    // Captures must fit Scene::Deferred (64 bytes); no heap allocation
    template<typename F>
    void defer(F&& fn) { scene.defer(std::forward<F>(fn)); }
};
