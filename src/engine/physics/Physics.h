#pragma once

#include <entt/entity/entity.hpp>
#include <glm/glm.hpp>

#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

class Scene;
struct BoxCollider;
struct CapsuleCollider;
struct SphereCollider;

struct RaycastHit
{
    entt::entity entity = entt::null;
    glm::vec3 point = glm::vec3(0.0f);
    glm::vec3 normal = glm::vec3(0.0f);
    float distance = 0.0f;
};

// Queries see colliders where WorldTransform put them: at the last fixed step or the end
// of the last frame, whichever came later. Objects tagged Disabled are skipped. A ray that
// starts inside a collider doesn't hit it.
namespace physics
{
inline constexpr std::uint32_t AllLayers = 0xffffffffu;
inline constexpr float Infinity = std::numeric_limits<float>::infinity();

enum class Triggers
{
    Ignore,
    Hit,
};

constexpr std::uint32_t layerBit(int layer) { return 1u << (static_cast<unsigned>(layer) & 31u); }

// The nearest hit
bool raycast(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction, RaycastHit& hit,
             float maxDistance = Infinity, std::uint32_t layerMask = AllLayers, Triggers triggers = Triggers::Ignore);
// Every hit, nearest first; an object with several colliders can appear more than once
std::vector<RaycastHit> raycastAll(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction,
                                   float maxDistance = Infinity, std::uint32_t layerMask = AllLayers,
                                   Triggers triggers = Triggers::Ignore);
// Each object once
std::vector<entt::entity> overlapSphere(const Scene& scene, const glm::vec3& center, float radius,
                                        std::uint32_t layerMask = AllLayers, Triggers triggers = Triggers::Ignore);

enum class ShapeKind
{
    Box,
    Sphere,
    Capsule,
};

// A collider in world space. axes are unit length; scale is folded into the sizes.
struct WorldShape
{
    ShapeKind kind = ShapeKind::Box;
    glm::vec3 center = glm::vec3(0.0f);
    glm::mat3 axes = glm::mat3(1.0f);
    glm::vec3 halfExtents = glm::vec3(0.0f);  // Box
    float radius = 0.0f;                      // Sphere, Capsule
    float halfHeight = 0.0f;                  // Capsule: half its segment, along axes[1]
};

WorldShape worldShape(const BoxCollider& collider, const glm::mat4& world);
WorldShape worldShape(const SphereCollider& collider, const glm::mat4& world);
WorldShape worldShape(const CapsuleCollider& collider, const glm::mat4& world);

// Sizes a collider to local bounds, e.g. its object's mesh
void fitToBounds(BoxCollider& collider, const glm::vec3& min, const glm::vec3& max);
void fitToBounds(SphereCollider& collider, const glm::vec3& min, const glm::vec3& max);
void fitToBounds(CapsuleCollider& collider, const glm::vec3& min, const glm::vec3& max);

bool overlaps(const WorldShape& a, const WorldShape& b);
// Distance along a unit direction, or a negative value for a miss or a start inside
float raycast(const WorldShape& shape, const glm::vec3& origin, const glm::vec3& direction, glm::vec3* normal);
}  // namespace physics

enum class TriggerPhase
{
    Enter,
    Stay,
    Exit,
};

// One per object of an overlapping pair. other may be gone already on Exit.
struct TriggerEvent
{
    entt::entity self = entt::null;
    entt::entity other = entt::null;
    TriggerPhase phase = TriggerPhase::Enter;
};

// Per scene, in its registry's context. Two objects overlap when a trigger collider of one
// touches any collider of the other.
class PhysicsWorld
{
private:
    std::vector<std::pair<entt::entity, entt::entity>> m_overlaps;  // sorted, first < second
    std::vector<TriggerEvent> m_events;

public:
    // At the end of each fixed step, after world transforms are updated
    const std::vector<TriggerEvent>& step(const Scene& scene);
    // Forgets every overlap, so entering Play starts them over
    void reset();
};
