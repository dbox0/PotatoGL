#pragma once

// Physics on Jolt (https://github.com/jrouwe/JoltPhysics). No Jolt types appear here, so
// games and the editor don't compile against it; everything Jolt lives in PhysicsWorld.cpp.

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

class Scene;
struct BoxCollider;
struct CapsuleCollider;
struct CharacterController;
struct SphereCollider;

struct RaycastHit
{
    entt::entity entity = entt::null;     // the object whose collider was hit
    entt::entity rigidbody = entt::null;  // the object with the Rigidbody that collider is part of; null if static
    glm::vec3 point = glm::vec3(0.0f);
    glm::vec3 normal = glm::vec3(0.0f);
    float distance = 0.0f;
};

// Queries see colliders where the last sync put them: at the end of the last fixed step or
// the end of the last frame, whichever came later (PhysicsWorld::step / syncFrame). Objects
// tagged Disabled are skipped. A ray that starts inside a collider doesn't hit it.
// A scene without a PhysicsWorld in its registry context has no colliders: queries miss.
namespace physics
{
inline constexpr std::uint32_t AllLayers = 0xffffffffu;
inline constexpr float Infinity = std::numeric_limits<float>::infinity();
// Rays longer than this are cut short (Jolt casts a finite segment)
inline constexpr float MaxRayDistance = 100000.0f;

enum class Triggers
{
    Ignore,
    Hit,
};

// How addForce / addTorque interpret their vector, like Unity's ForceMode
enum class ForceMode
{
    Force,           // N, spread over the next step; call every fixed step for a steady push
    Acceleration,    // m/s^2, the same for any mass
    Impulse,         // N*s, applied at once
    VelocityChange,  // m/s, applied at once, the same for any mass
};

constexpr std::uint32_t layerBit(int layer) { return 1u << (static_cast<unsigned>(layer) & 31u); }

// The nearest hit
bool raycast(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction, RaycastHit& hit,
             float maxDistance = Infinity, std::uint32_t layerMask = AllLayers, Triggers triggers = Triggers::Ignore);
// Every hit, nearest first; an object with several colliders can appear more than once
std::vector<RaycastHit> raycastAll(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction,
                                   float maxDistance = Infinity, std::uint32_t layerMask = AllLayers,
                                   Triggers triggers = Triggers::Ignore);
// Each object once, sorted by entity
std::vector<entt::entity> overlapSphere(const Scene& scene, const glm::vec3& center, float radius,
                                        std::uint32_t layerMask = AllLayers, Triggers triggers = Triggers::Ignore);

enum class ShapeKind
{
    Box,
    Sphere,
    Capsule,
};

// A collider in world space, for editor gizmos. axes are unit length; scale is folded into
// the sizes the same way the Jolt shapes get it.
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
// Always upright: axes is the identity
WorldShape worldShape(const CharacterController& controller, const glm::mat4& world);

// Sizes a collider to local bounds, e.g. its object's mesh
void fitToBounds(BoxCollider& collider, const glm::vec3& min, const glm::vec3& max);
void fitToBounds(SphereCollider& collider, const glm::vec3& min, const glm::vec3& max);
void fitToBounds(CapsuleCollider& collider, const glm::vec3& min, const glm::vec3& max);
}  // namespace physics

enum class ContactPhase
{
    Enter,
    Stay,
    Exit,
};
using TriggerPhase = ContactPhase;

// One per object of an overlapping pair. other may be gone already on Exit.
struct TriggerEvent
{
    entt::entity self = entt::null;
    entt::entity other = entt::null;
    ContactPhase phase = ContactPhase::Enter;
};

// One per body of a touching pair; self and other are the objects owning the bodies (the
// Rigidbody's object, or the static collider's). Point and normal are from the latest
// contact (zero on Exit); normal points from other towards self.
struct CollisionEvent
{
    entt::entity self = entt::null;
    entt::entity other = entt::null;
    ContactPhase phase = ContactPhase::Enter;
    glm::vec3 point = glm::vec3(0.0f);
    glm::vec3 normal = glm::vec3(0.0f);
    glm::vec3 relativeVelocity = glm::vec3(0.0f);  // self's minus other's, at the point
};

// What PhysicsWorld::debugDraw draws (Scene view > Physics)
struct PhysicsDebugSettings
{
    bool shapes = true;
    bool triggers = true;            // sensor bodies; off hides them
    bool sleepColors = false;        // static grey, kinematic green, awake yellow, asleep red; else Jolt's per-body colors
    bool boundingBoxes = false;
    bool centerOfMass = false;
    bool velocities = false;
    bool contacts = false;           // points and normals of the touching pairs
};

struct PhysicsDebugLine
{
    glm::vec3 from;
    glm::vec3 to;
    std::uint32_t color;  // 0xAABBGGRR, the byte order of ImU32
};

struct PhysicsStats
{
    std::size_t bodies = 0;
    std::size_t activeBodies = 0;
    std::size_t contactPairs = 0;
    float stepMs = 0.0f;  // the last step: sync, simulation, write back and events
};

// Per scene, in its registry's context. Mirrors the scene's colliders into a Jolt
// PhysicsSystem and simulates its Rigidbodies.
//
// Bodies: each object with solid colliders and no Rigidbody above it gets a static body;
// each Rigidbody gets one body made of its own and its descendants' solid colliders; each
// object with trigger colliders gets a sensor body of them. Bodies are made, rebuilt (when
// a collider, the scale or a Rigidbody field changes) and removed by the syncs, which
// compare the scene against what they built last time. Nothing needs registering.
//
// Triggers aren't Jolt contacts: each step every sensor is overlap-tested against all
// bodies, so two triggers or a trigger and a static collider still meet, like before Jolt.
class PhysicsWorld
{
public:
    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;

public:
    PhysicsWorld();
    ~PhysicsWorld();
    PhysicsWorld(PhysicsWorld&&) noexcept;
    PhysicsWorld& operator=(PhysicsWorld&&) noexcept;
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // --- The engine loop (App) ---

    // One fixed step, after onFixedUpdate and Scene::updateWorldTransforms: syncs bodies,
    // applies queued forces, simulates dt, writes dynamic poses to Transforms (and updates
    // world transforms), then gathers trigger and collision events.
    void step(Scene& scene, float dt);
    const std::vector<TriggerEvent>& triggerEvents() const;
    const std::vector<CollisionEvent>& collisionEvents() const;
    // Each frame after Scene::updateWorldTransforms. Adds, rebuilds and removes bodies and
    // moves static and trigger ones to their WorldTransform, so queries between steps see
    // them. With simulating false (Edit, Paused) Rigidbodies are moved there too.
    void syncFrame(Scene& scene, bool simulating);
    // Render-only: moves each interpolated dynamic body's WorldTransform (and its subtree's)
    // between its last two step poses. alpha = time since the last step / step length.
    void interpolate(Scene& scene, float alpha);
    // When Play starts: forgets overlaps, contacts and queued forces, stops every body
    void reset();

    // --- Settings ---

    void setGravity(const glm::vec3& gravity);  // (0, -9.81, 0) by default
    glm::vec3 gravity() const;
    // Whether Rigidbodies on layer a collide with colliders on layer b (and back), and
    // triggers on one see objects on the other. All pairs collide by default. Queries
    // ignore this: they take a layer mask.
    void setLayerCollision(int a, int b, bool collide);
    bool layersCollide(int a, int b) const;

    // --- Rigidbodies, by the entity that has the Rigidbody ---
    // Calls on an object whose body doesn't exist yet (added this frame) are kept and
    // applied at the next fixed step. Static objects and unknown entities ignore them.

    glm::vec3 velocity(entt::entity e) const;
    void setVelocity(entt::entity e, const glm::vec3& velocity);
    glm::vec3 angularVelocity(entt::entity e) const;  // rad/s, world space
    void setAngularVelocity(entt::entity e, const glm::vec3& velocity);
    void addForce(entt::entity e, const glm::vec3& force, physics::ForceMode mode = physics::ForceMode::Force);
    void addForceAtPosition(entt::entity e, const glm::vec3& force, const glm::vec3& point,
                            physics::ForceMode mode = physics::ForceMode::Force);
    void addTorque(entt::entity e, const glm::vec3& torque, physics::ForceMode mode = physics::ForceMode::Force);
    bool isSleeping(entt::entity e) const;
    void wakeUp(entt::entity e);

    // --- Character controllers, by the entity that has the CharacterController ---
    // Each one gets a Jolt CharacterVirtual, made, rebuilt and removed by the syncs like the
    // bodies, plus a kinematic inner body so Rigidbodies, queries and triggers see it.

    // Moves the character by motion (world space, m) now, sliding along what it hits; dt
    // (> 0, normally Time::deltaTime()) gives its velocity, for pushing bodies and climbing
    // steps. Writes the Transform (and the object's own WorldTransform) and the controller's
    // isGrounded, collisionFlags, velocity and groundNormal. Returns the collision flags; 0
    // for an object without a CharacterController.
    std::uint8_t moveCharacter(Scene& scene, entt::entity e, const glm::vec3& motion, float dt);
    // Moves at speed (m/s) horizontally, falling with gravity while not grounded; speed.y is
    // ignored. Returns isGrounded.
    bool simpleMoveCharacter(Scene& scene, entt::entity e, const glm::vec3& speed, float dt);

    // --- Queries; physics::raycast etc. forward here ---

    bool raycast(const entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction,
                 RaycastHit& hit, float maxDistance, std::uint32_t layerMask, physics::Triggers triggers) const;
    std::vector<RaycastHit> raycastAll(const entt::registry& registry, const glm::vec3& origin,
                                       const glm::vec3& direction, float maxDistance, std::uint32_t layerMask,
                                       physics::Triggers triggers) const;
    std::vector<entt::entity> overlapSphere(const entt::registry& registry, const glm::vec3& center, float radius,
                                            std::uint32_t layerMask, physics::Triggers triggers) const;

    // --- Debug ---

    // False in builds without Jolt's debug renderer (players built without the editor)
    static bool debugDrawAvailable();
    // Appends world-space lines; cameraPosition picks the level of detail of round shapes
    void debugDraw(const PhysicsDebugSettings& settings, const glm::vec3& cameraPosition,
                   std::vector<PhysicsDebugLine>& lines);
    PhysicsStats stats() const;
};
