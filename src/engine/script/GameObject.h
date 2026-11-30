#pragma once

#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"

#include <entt/entt.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A handle to an object in the scene, like Unity's GameObject. Cheap to copy and compare.
// An empty handle, or one whose object was destroyed, is false: if (GameObject o = ctx.find("Player")).
//
//   if (Health* health = other.getComponent<Health>())
//       health->current -= 10.0f;
class GameObject
{
private:
    Scene* m_scene = nullptr;
    entt::entity m_entity = entt::null;

    // Depth-first through the children of e, not e itself
    template<typename T>
    T* findInDescendants(entt::entity e) const
    {
        T* found = nullptr;
        m_scene->forEachChild(e, [&](entt::entity child) {
            if (found)
                return;
            found = m_scene->registry().try_get<T>(child);
            if (!found)
                found = findInDescendants<T>(child);
        });
        return found;
    }

public:
    GameObject() = default;
    GameObject(Scene& scene, entt::entity e) : m_scene(&scene), m_entity(e) {}

    bool valid() const
    {
        return m_scene && m_entity != entt::null && m_entity != m_scene->root() && m_scene->registry().valid(m_entity);
    }
    explicit operator bool() const { return valid(); }
    bool operator==(const GameObject& other) const { return m_entity == other.m_entity && m_scene == other.m_scene; }

    entt::entity entity() const { return m_entity; }
    Scene& scene() const { return *m_scene; }

    // --- Components. All of these need a valid() object. ---

    // nullptr if the object doesn't have one
    template<typename T>
    T* getComponent() const { return m_scene->registry().try_get<T>(m_entity); }

    template<typename T>
    bool hasComponent() const { return m_scene->registry().all_of<T>(m_entity); }

    // Replaces one it already has. Don't add the calling script's own type from its hooks.
    template<typename T, typename... Args>
    T& addComponent(Args&&... args) const
    {
        return m_scene->registry().emplace_or_replace<T>(m_entity, std::forward<Args>(args)...);
    }

    // Removed once the current script hooks finish, so it's safe on the calling script itself
    template<typename T>
    void removeComponent() const
    {
        m_scene->defer([e = m_entity](Scene& scene) {
            if (scene.registry().valid(e))
                scene.registry().remove<T>(e);
        });
    }

    // This object's, or the nearest parent's that has one
    template<typename T>
    T* getComponentInParent() const
    {
        for (entt::entity e = m_entity; e != entt::null && e != m_scene->root(); e = m_scene->parentOf(e)) {
            if (T* found = m_scene->registry().try_get<T>(e))
                return found;
        }
        return nullptr;
    }

    // This object's, or the first one found among its children, grandchildren, ...
    template<typename T>
    T* getComponentInChildren() const
    {
        if (T* found = getComponent<T>())
            return found;
        return findInDescendants<T>(m_entity);
    }

    // --- Object ---

    Transform& transform() const { return m_scene->registry().get<Transform>(m_entity); }

    const std::string& name() const
    {
        static const std::string none;
        const Name* name = m_scene->registry().try_get<Name>(m_entity);
        return name ? name->value : none;
    }
    void setName(std::string name) const { m_scene->registry().get_or_emplace<Name>(m_entity).value = std::move(name); }

    // Every object has a tag ("Untagged" by default) and a layer (0, "Default"); their names are
    // the project's Tags & Layers (engine/scene/TagsAndLayers.h)
    const std::string& tag() const
    {
        static const std::string untagged = "Untagged";
        const Tag* tag = m_scene->registry().try_get<Tag>(m_entity);
        return tag ? tag->value : untagged;
    }
    bool compareTag(std::string_view tag) const { return this->tag() == tag; }
    void setTag(std::string tag) const { m_scene->registry().get_or_emplace<Tag>(m_entity).value = std::move(tag); }
    int layer() const
    {
        const Layer* layer = m_scene->registry().try_get<Layer>(m_entity);
        return layer ? layer->index : 0;
    }
    // 0-31; physics picks the change up on its next sync
    void setLayer(int layer) const { m_scene->registry().get_or_emplace<Layer>(m_entity).index = layer & 31; }

    // An inactive object's scripts and gameplay systems don't run
    bool activeSelf() const { return !m_scene->registry().all_of<Disabled>(m_entity); }
    void setActive(bool active) const
    {
        if (active)
            m_scene->registry().remove<Disabled>(m_entity);
        else
            m_scene->registry().emplace_or_replace<Disabled>(m_entity);
    }

    // With its children, at the end of the gameplay step
    void destroy() const { m_scene->registry().emplace_or_replace<Dead>(m_entity); }

    // --- Hierarchy ---

    // Empty for a top-level object
    GameObject parent() const
    {
        const entt::entity p = m_scene->parentOf(m_entity);
        return p == m_scene->root() ? GameObject() : GameObject(*m_scene, p);
    }

    std::vector<GameObject> children() const
    {
        std::vector<GameObject> out;
        m_scene->forEachChild(m_entity, [&](entt::entity child) { out.emplace_back(*m_scene, child); });
        return out;
    }

    // A child by name; a path like "Arm/Hand" goes deeper. Empty if not found.
    GameObject findChild(std::string_view path) const
    {
        entt::entity current = m_entity;
        while (!path.empty() && current != entt::null) {
            const std::size_t slash = path.find('/');
            const std::string_view part = path.substr(0, slash);
            entt::entity next = entt::null;
            m_scene->forEachChild(current, [&](entt::entity child) {
                if (next == entt::null && GameObject(*m_scene, child).name() == part)
                    next = child;
            });
            current = next;
            path = slash == std::string_view::npos ? std::string_view() : path.substr(slash + 1);
        }
        return current == entt::null ? GameObject() : GameObject(*m_scene, current);
    }

    // Keeps the local transform. Empty parent = top level. Happens once the current script
    // hooks finish, like removeComponent().
    void setParent(GameObject parent) const
    {
        m_scene->defer([e = m_entity, p = parent.m_entity](Scene& scene) {
            if (scene.registry().valid(e))
                scene.setParent(e, p != entt::null && scene.registry().valid(p) ? p : entt::null);
        });
    }
};

// What onCollisionEnter / Stay / Exit get about the other body (see CollisionEvent)
struct Collision
{
    GameObject other;  // the object owning the other body: its Rigidbody's, or the static collider's
    glm::vec3 point = glm::vec3(0.0f);   // latest contact, world space; zero on Exit
    glm::vec3 normal = glm::vec3(0.0f);  // from other towards this object; zero on Exit
    glm::vec3 relativeVelocity = glm::vec3(0.0f);  // this object's minus other's, at the point
};
