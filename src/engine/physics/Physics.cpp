#include "Physics.h"

// Shape helpers for the editor and the public query functions. The Jolt side is
// PhysicsWorld.cpp.

#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"

#include <algorithm>
#include <cmath>

namespace physics
{
namespace
{
void decompose(const glm::mat4& world, glm::vec3& scale, glm::mat3& axes)
{
    for (int i = 0; i < 3; ++i) {
        const glm::vec3 column(world[i]);
        scale[i] = glm::length(column);
        axes[i] = scale[i] > 1e-6f ? column / scale[i] : glm::mat3(1.0f)[i];
    }
}

glm::vec3 centerOf(const glm::mat4& world, const glm::vec3& local)
{
    return glm::vec3(world * glm::vec4(local, 1.0f));
}
}  // namespace

WorldShape worldShape(const BoxCollider& collider, const glm::mat4& world)
{
    WorldShape s;
    glm::vec3 scale;
    decompose(world, scale, s.axes);
    s.kind = ShapeKind::Box;
    s.center = centerOf(world, collider.center);
    s.halfExtents = glm::abs(collider.size) * 0.5f * scale;
    return s;
}

WorldShape worldShape(const SphereCollider& collider, const glm::mat4& world)
{
    WorldShape s;
    glm::vec3 scale;
    decompose(world, scale, s.axes);
    s.kind = ShapeKind::Sphere;
    s.center = centerOf(world, collider.center);
    s.radius = std::abs(collider.radius) * std::max({scale.x, scale.y, scale.z});
    return s;
}

WorldShape worldShape(const CapsuleCollider& collider, const glm::mat4& world)
{
    WorldShape s;
    glm::vec3 scale;
    decompose(world, scale, s.axes);
    s.kind = ShapeKind::Capsule;
    s.center = centerOf(world, collider.center);
    s.radius = std::abs(collider.radius) * std::max(scale.x, scale.z);
    s.halfHeight = std::max(0.0f, std::abs(collider.height) * 0.5f * scale.y - s.radius);
    return s;
}

WorldShape worldShape(const CharacterController& controller, const glm::mat4& world)
{
    WorldShape s;
    glm::vec3 scale;
    glm::mat3 axes;
    decompose(world, scale, axes);
    s.kind = ShapeKind::Capsule;
    s.center = centerOf(world, controller.center);
    s.radius = std::abs(controller.radius) * std::max(scale.x, scale.z);
    s.halfHeight = std::max(0.0f, std::abs(controller.height) * 0.5f * scale.y - s.radius);
    return s;
}

void fitToBounds(BoxCollider& collider, const glm::vec3& min, const glm::vec3& max)
{
    collider.center = (min + max) * 0.5f;
    collider.size = max - min;
}

void fitToBounds(SphereCollider& collider, const glm::vec3& min, const glm::vec3& max)
{
    const glm::vec3 half = (max - min) * 0.5f;
    collider.center = (min + max) * 0.5f;
    collider.radius = std::max({half.x, half.y, half.z});
}

void fitToBounds(CapsuleCollider& collider, const glm::vec3& min, const glm::vec3& max)
{
    const glm::vec3 size = max - min;
    collider.center = (min + max) * 0.5f;
    collider.radius = std::max(size.x, size.z) * 0.5f;
    collider.height = std::max(size.y, collider.radius * 2.0f);
}

bool raycast(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction, RaycastHit& hit,
             float maxDistance, std::uint32_t layerMask, Triggers triggers)
{
    const PhysicsWorld* world = scene.registry().ctx().find<PhysicsWorld>();
    return world && world->raycast(scene.registry(), origin, direction, hit, maxDistance, layerMask, triggers);
}

std::vector<RaycastHit> raycastAll(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction,
                                   float maxDistance, std::uint32_t layerMask, Triggers triggers)
{
    const PhysicsWorld* world = scene.registry().ctx().find<PhysicsWorld>();
    if (!world)
        return {};
    return world->raycastAll(scene.registry(), origin, direction, maxDistance, layerMask, triggers);
}

std::vector<entt::entity> overlapSphere(const Scene& scene, const glm::vec3& center, float radius,
                                        std::uint32_t layerMask, Triggers triggers)
{
    const PhysicsWorld* world = scene.registry().ctx().find<PhysicsWorld>();
    if (!world)
        return {};
    return world->overlapSphere(scene.registry(), center, radius, layerMask, triggers);
}
}  // namespace physics
