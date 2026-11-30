// PhysicsWorld on Jolt. The only file that includes Jolt.
//
// Each sync walks the scene's colliders, groups them into the bodies they should form
// (see PhysicsWorld in Physics.h), builds a signature of everything that shapes each body
// and compares it with what was built last time: a new body is created, a changed one is
// recreated (keeping its velocity), a missing one is removed, and the pose is moved to the
// scene's for the bodies the scene drives.

#include "Physics.h"

#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>
#ifdef JPH_DEBUG_RENDERER
#include <Jolt/Renderer/DebugRendererSimple.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace
{
// --- Limits. CreateBody fails past MaxBodies; a warning is printed once. ---
constexpr JPH::uint MaxBodies = 32768;
constexpr JPH::uint MaxBodyPairs = 32768;
constexpr JPH::uint MaxContactConstraints = 16384;
constexpr std::size_t TempAllocatorBytes = 16u * 1024u * 1024u;
constexpr float CollisionStepLength = 1.0f / 60.0f;  // a longer fixed step is split into collision steps

// Degenerate sizes Jolt can't take: zero-thickness boxes (the Plane primitive) and zero radii
constexpr float MinHalfExtent = 0.005f;
constexpr float MinRadius = 0.001f;
constexpr float MinCapsuleHalfHeight = 1e-4f;  // below this a capsule is a sphere

constexpr float SignatureTolerance = 1e-5f;  // relative; float noise in owner-relative matrices

JPH::Vec3 toJolt(const glm::vec3& v) { return JPH::Vec3(v.x, v.y, v.z); }
JPH::Quat toJolt(const glm::quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w); }
glm::vec3 toGlm(JPH::Vec3Arg v) { return glm::vec3(v.GetX(), v.GetY(), v.GetZ()); }
glm::quat toGlm(JPH::QuatArg q) { return glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ()); }

// Rotation of a matrix that may carry scale or shear: Gram-Schmidt on its axes. A mirrored
// matrix (negative determinant) loses its mirroring; the primitives are symmetric anyway.
glm::quat rotationOf(const glm::mat4& m)
{
    glm::vec3 x(m[0]), y(m[1]);
    const float lx = glm::length(x);
    x = lx > 1e-12f ? x / lx : glm::vec3(1.0f, 0.0f, 0.0f);
    y -= x * glm::dot(x, y);
    const float ly = glm::length(y);
    if (ly > 1e-12f) {
        y /= ly;
    } else {
        y = std::abs(x.y) < 0.9f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
        y = glm::normalize(y - x * glm::dot(x, y));
    }
    const glm::vec3 z = glm::cross(x, y);
    return glm::normalize(glm::quat_cast(glm::mat3(x, y, z)));
}

glm::mat4 rigidMatrix(const glm::vec3& pos, const glm::quat& rot)
{
    glm::mat4 m = glm::mat4_cast(rot);
    m[3] = glm::vec4(pos, 1.0f);
    return m;
}

glm::mat4 inverseRigid(const glm::vec3& pos, const glm::quat& rot)
{
    const glm::quat inv = glm::conjugate(rot);
    glm::mat4 m = glm::mat4_cast(inv);
    m[3] = glm::vec4(inv * -pos, 1.0f);
    return m;
}

std::uint64_t entityData(entt::entity e) { return static_cast<std::uint64_t>(entt::to_integral(e)); }
entt::entity entityFrom(std::uint64_t data) { return static_cast<entt::entity>(static_cast<entt::id_type>(data)); }

int layerOf(const entt::registry& registry, entt::entity e)
{
    const Layer* layer = registry.try_get<Layer>(e);
    return layer ? std::clamp(layer->index, 0, 31) : 0;
}

// --- Jolt's global state: allocator, factory, job threads. Counted so it lives as long as
// any PhysicsWorld. ---

void trace(const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::fputs("[Jolt] ", stderr);
    std::vfprintf(stderr, format, args);
    std::fputc('\n', stderr);
    va_end(args);
}

#ifdef JPH_ENABLE_ASSERTS
// Prints and carries on: a breakpoint would kill the editor outside a debugger
bool assertFailed(const char* expression, const char* message, const char* file, JPH::uint line)
{
    std::fprintf(stderr, "[Jolt] assert %s:%u: %s %s\n", file, line, expression, message ? message : "");
    return false;
}
#endif

#ifdef JPH_DEBUG_RENDERER
// Jolt allows one debug renderer at a time (DebugRenderer::sInstance); it's shared
class LineRenderer final : public JPH::DebugRendererSimple
{
public:
    std::vector<PhysicsDebugLine>* out = nullptr;

    void DrawLine(JPH::RVec3Arg from, JPH::RVec3Arg to, JPH::ColorArg color) override
    {
        if (out)
            out->push_back({toGlm(from), toGlm(to),
                            static_cast<std::uint32_t>(color.r) | static_cast<std::uint32_t>(color.g) << 8 |
                                static_cast<std::uint32_t>(color.b) << 16 | static_cast<std::uint32_t>(color.a) << 24});
    }
    void DrawText3D(JPH::RVec3Arg, const std::string_view&, JPH::ColorArg, float) override {}
};
#endif

struct Runtime
{
    int users = 0;
    std::unique_ptr<JPH::TempAllocatorImpl> temp;
    std::unique_ptr<JPH::JobSystemThreadPool> jobs;
#ifdef JPH_DEBUG_RENDERER
    std::unique_ptr<LineRenderer> lines;  // made on the first debugDraw
#endif
};

Runtime& runtime()
{
    static Runtime r;
    return r;
}

void acquireRuntime()
{
    Runtime& r = runtime();
    if (r.users++ > 0)
        return;
    JPH::RegisterDefaultAllocator();
    JPH::Trace = trace;
    JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = assertFailed;)
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    r.temp = std::make_unique<JPH::TempAllocatorImpl>(TempAllocatorBytes);
    // The main thread works too; leave it one core
    const int threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 1, 8);
    r.jobs = std::make_unique<JPH::JobSystemThreadPool>(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, threads);
}

void releaseRuntime()
{
    Runtime& r = runtime();
    if (--r.users > 0)
        return;
#ifdef JPH_DEBUG_RENDERER
    r.lines.reset();
#endif
    r.jobs.reset();
    r.temp.reset();
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
}

// --- Layers ---
// ObjectLayer = group * 32 + the owner's Layer index. The group is also the broad phase
// layer, so queries can skip sensors without touching them.

enum class Group : std::uint8_t
{
    Static = 0,
    Moving = 1,  // dynamic and kinematic
    Sensor = 2,  // triggers: in queries only, never in the simulation
};
constexpr JPH::uint GroupCount = 3;

JPH::ObjectLayer objectLayer(Group group, int layer)
{
    return static_cast<JPH::ObjectLayer>(static_cast<int>(group) * 32 + (layer & 31));
}
Group groupOf(JPH::ObjectLayer layer) { return static_cast<Group>(layer / 32); }

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface
{
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return GroupCount; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
    {
        return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(layer / 32));
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override
    {
        static constexpr const char* names[] = {"Static", "Moving", "Sensor"};
        return names[layer.GetValue() % GroupCount];
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter
{
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broadPhase) const override
    {
        const auto other = static_cast<Group>(broadPhase.GetValue());
        switch (groupOf(layer)) {
        case Group::Static:
            return other == Group::Moving;
        case Group::Moving:
            return other != Group::Sensor;
        case Group::Sensor:
            break;
        }
        return false;
    }
};

class LayerPairs final : public JPH::ObjectLayerPairFilter
{
public:
    const std::array<std::uint32_t, 32>* matrix = nullptr;

    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override
    {
        const Group ga = groupOf(a), gb = groupOf(b);
        if (ga == Group::Sensor || gb == Group::Sensor || (ga == Group::Static && gb == Group::Static))
            return false;
        return ((*matrix)[a % 32] >> (b % 32) & 1u) != 0;
    }
};

// Queries: everything, or everything but sensors
class QueryBroadPhaseFilter final : public JPH::BroadPhaseLayerFilter
{
public:
    bool sensors = false;
    explicit QueryBroadPhaseFilter(bool withSensors) : sensors(withSensors) {}
    bool ShouldCollide(JPH::BroadPhaseLayer layer) const override
    {
        return sensors || static_cast<Group>(layer.GetValue()) != Group::Sensor;
    }
};

// --- Contacts, recorded from Jolt's worker threads and read after the update ---

std::uint64_t pairKey(const JPH::BodyID& a, const JPH::BodyID& b)
{
    return static_cast<std::uint64_t>(a.GetIndexAndSequenceNumber()) << 32 | b.GetIndexAndSequenceNumber();
}

struct ContactReport
{
    JPH::BodyID body1, body2;  // body1 < body2, as Jolt sorts them
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f};    // moves body 2 out of body 1
    glm::vec3 velocity1{0.0f}, velocity2{0.0f};  // at the point
};

struct RemovedReport
{
    JPH::BodyID body1, body2;
};

class ContactRecorder final : public JPH::ContactListener
{
public:
    std::mutex mutex;
    std::vector<ContactReport> contacts;
    std::vector<RemovedReport> removed;

    void OnContactAdded(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m,
                        JPH::ContactSettings&) override
    {
        record(b1, b2, m);
    }
    void OnContactPersisted(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m,
                            JPH::ContactSettings&) override
    {
        record(b1, b2, m);
    }
    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
    {
        const std::lock_guard lock(mutex);
        removed.push_back({pair.GetBody1ID(), pair.GetBody2ID()});
    }

private:
    void record(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& m)
    {
        ContactReport r;
        r.body1 = b1.GetID();
        r.body2 = b2.GetID();
        const JPH::uint count = static_cast<JPH::uint>(m.mRelativeContactPointsOn1.size());
        JPH::RVec3 point = m.mBaseOffset;
        if (count > 0) {
            JPH::Vec3 sum = JPH::Vec3::sZero();
            for (JPH::uint i = 0; i < count; ++i)
                sum += m.mRelativeContactPointsOn1[i];
            point = m.mBaseOffset + sum / static_cast<float>(count);
        }
        r.point = toGlm(point);
        r.normal = toGlm(m.mWorldSpaceNormal);
        r.velocity1 = toGlm(b1.GetPointVelocity(point));
        r.velocity2 = toGlm(b2.GetPointVelocity(point));
        const std::lock_guard lock(mutex);
        contacts.push_back(r);
    }
};

// --- Bodies ---

enum class Kind : std::uint8_t
{
    Static,
    Kinematic,
    Dynamic,
    Trigger,
};

enum class ColliderType : std::uint8_t
{
    Box,
    Sphere,
    Capsule,
};

// One collider going into a body
struct Part
{
    entt::entity entity = entt::null;
    ColliderType type = ColliderType::Box;
    glm::vec3 center{0.0f};
    glm::vec3 size{1.0f};  // Box
    float radius = 0.5f;   // Sphere, Capsule
    float height = 2.0f;   // Capsule
};

// What a body is built from, compared between syncs. ids must match exactly; values
// (sizes, owner-relative matrices, settings) within SignatureTolerance.
struct Signature
{
    std::vector<std::uint32_t> ids;
    std::vector<float> values;

    void clear()
    {
        ids.clear();
        values.clear();
    }
    bool matches(const Signature& other) const
    {
        if (ids != other.ids || values.size() != other.values.size())
            return false;
        for (std::size_t i = 0; i < values.size(); ++i) {
            const float a = values[i], b = other.values[i];
            if (std::abs(a - b) > SignatureTolerance * std::max({1.0f, std::abs(a), std::abs(b)}))
                return false;
        }
        return true;
    }
};

// The bodies a sync wants, by key: owner entity, plus a bit for the trigger body
struct Bucket
{
    entt::entity owner = entt::null;
    entt::entity rigidbody = entt::null;  // Rigidbody object: the owner, or a trigger's ancestor
    Kind kind = Kind::Static;
    std::vector<Part> parts;
};

std::uint64_t bodyKey(entt::entity owner, bool trigger)
{
    return entityData(owner) | (trigger ? 1ull << 32 : 0ull);
}

struct BodyRecord
{
    JPH::BodyID id;
    entt::entity owner = entt::null;
    entt::entity rigidbody = entt::null;
    Kind kind = Kind::Static;
    Signature signature;
    float mass = 1.0f;
    bool interpolate = false;
    // Pose last given to Jolt or read back from it, and the one before the last step
    glm::vec3 pos{0.0f};
    glm::quat rot{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 prevPos{0.0f};
    glm::quat prevRot{1.0f, 0.0f, 0.0f, 0.0f};
    // Dynamic: the owner's local Transform as last written or seen. Differing at a sync means
    // gameplay moved it: teleport.
    glm::vec3 writtenPos{0.0f};
    glm::quat writtenRot{1.0f, 0.0f, 0.0f, 0.0f};
    bool seen = false;
};

// Per touching body pair. Jolt reports contacts per sub shape pair and merges coplanar
// manifolds, so instead of counting them a pair asks Jolt (WereBodiesInContact) whether the
// bodies still touch whenever one of its contacts is removed.
struct ContactPair
{
    JPH::BodyID body1, body2;
    entt::entity owner1 = entt::null, owner2 = entt::null;
    glm::vec3 point{0.0f}, normal{0.0f}, velocity1{0.0f}, velocity2{0.0f};
    bool touching = true;
    bool removed = false;   // a contact went away this step: check touching
    bool entered = false;   // new this step
    bool sleeping = false;  // contacts dropped because the bodies went to sleep; no Exit for that
};

enum class SyncMode
{
    Step,   // fixed step: everything follows the scene; kinematics are moved, not teleported
    Frame,  // between steps while playing: Rigidbody poses belong to the simulation
    Edit,   // Edit / Paused: everything is teleported to the scene
};

enum class CommandType
{
    SetVelocity,
    SetAngularVelocity,
    Force,
    ForceAtPosition,
    Torque,
};

// A Rigidbody call made before its body existed
struct Command
{
    entt::entity entity = entt::null;
    CommandType type = CommandType::Force;
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
    physics::ForceMode mode = physics::ForceMode::Force;
};

// A CharacterController's CharacterVirtual. The values it was built from are compared
// between syncs like a body's Signature; position is where it was last put.
struct CharacterRecord
{
    JPH::Ref<JPH::CharacterVirtual> character;
    Signature signature;
    glm::vec3 pos{0.0f};
    float bottomY = 0.0f;  // centres of the capsule's caps, relative to pos
    float topY = 0.0f;
    float stepOffset = 0.0f;
    int layer = 0;
    bool seen = false;
};

// The character's own object and its descendants: their colliders are part of it
class IgnoreOwnBodies final : public JPH::BodyFilter
{
public:
    const entt::registry* registry = nullptr;
    entt::entity self = entt::null;

    bool ShouldCollideLocked(const JPH::Body& body) const override
    {
        entt::entity e = entityFrom(body.GetUserData());
        for (int depth = 0; depth < 256 && e != entt::null && registry->valid(e); ++depth) {
            if (e == self)
                return false;
            const Relationship* rel = registry->try_get<Relationship>(e);
            e = rel ? rel->parent : entt::null;
        }
        return true;
    }
};

struct Hit
{
    entt::entity entity = entt::null;
    JPH::BodyID body;
    float fraction = 0.0f;
    glm::vec3 normal{0.0f};
};
}  // namespace

struct PhysicsWorld::Impl
{
    std::unique_ptr<JPH::PhysicsSystem> system;
    BroadPhaseLayers broadPhaseLayers;
    ObjectVsBroadPhase objectVsBroadPhase;
    LayerPairs layerPairs;
    ContactRecorder contactRecorder;
    std::array<std::uint32_t, 32> layerMatrix{};

    std::unordered_map<std::uint64_t, BodyRecord> records;  // by bodyKey
    std::unordered_map<std::uint32_t, std::uint64_t> byBody;  // BodyID -> bodyKey

    std::vector<std::pair<entt::entity, entt::entity>> overlaps;  // sorted, first < second
    std::vector<TriggerEvent> triggerEvents;
    std::unordered_map<std::uint64_t, ContactPair> pairs;  // by pairKey
    std::vector<CollisionEvent> collisionEvents;
    std::vector<CollisionEvent> pendingExits;  // bodies removed between steps
    std::vector<Command> commands;
    std::unordered_map<entt::entity, CharacterRecord> characters;

    // Scratch, kept between syncs so they don't reallocate
    std::unordered_map<std::uint64_t, Bucket> buckets;
    std::unordered_map<entt::entity, entt::entity> rigidOwners;
    Signature signature;
    std::vector<std::uint64_t> stale;

    float stepMs = 0.0f;
    bool warnedFull = false;
    bool warnedUpdate = false;

    Impl()
    {
        acquireRuntime();
        layerMatrix.fill(0xffffffffu);
        layerPairs.matrix = &layerMatrix;
        system = std::make_unique<JPH::PhysicsSystem>();
        system->Init(MaxBodies, 0, MaxBodyPairs, MaxContactConstraints, broadPhaseLayers, objectVsBroadPhase,
                     layerPairs);
        system->SetContactListener(&contactRecorder);
        system->SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));
    }

    ~Impl()
    {
        JPH::BodyInterface& bodies = system->GetBodyInterface();
        for (auto& [key, record] : records) {
            bodies.RemoveBody(record.id);
            bodies.DestroyBody(record.id);
        }
        characters.clear();  // removes their inner bodies
        system.reset();
        releaseRuntime();
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    JPH::BodyInterface& bodies() { return system->GetBodyInterface(); }
    const JPH::BodyInterface& bodies() const { return system->GetBodyInterface(); }

    const BodyRecord* recordOf(const JPH::BodyID& id) const
    {
        const auto it = byBody.find(id.GetIndexAndSequenceNumber());
        if (it == byBody.end())
            return nullptr;
        const auto record = records.find(it->second);
        return record == records.end() ? nullptr : &record->second;
    }

    // The Rigidbody record of e, if its body is dynamic or kinematic
    BodyRecord* rigidRecord(entt::entity e)
    {
        const auto it = records.find(bodyKey(e, false));
        if (it == records.end() || (it->second.kind != Kind::Dynamic && it->second.kind != Kind::Kinematic))
            return nullptr;
        return &it->second;
    }
    const BodyRecord* rigidRecord(entt::entity e) const { return const_cast<Impl*>(this)->rigidRecord(e); }

    // --- Building ---

    entt::entity rigidOwnerOf(const entt::registry& registry, entt::entity e)
    {
        if (const auto it = rigidOwners.find(e); it != rigidOwners.end())
            return it->second;
        entt::entity owner = entt::null;
        if (registry.all_of<Rigidbody>(e)) {
            owner = e;
        } else if (const Relationship* rel = registry.try_get<Relationship>(e); rel && rel->parent != entt::null) {
            owner = rigidOwnerOf(registry, rel->parent);
        }
        rigidOwners.emplace(e, owner);
        return owner;
    }

    void addPart(const entt::registry& registry, const Part& part, bool isTrigger)
    {
        const entt::entity rigid = rigidOwnerOf(registry, part.entity);
        if (isTrigger) {
            Bucket& bucket = buckets[bodyKey(part.entity, true)];
            bucket.owner = part.entity;
            bucket.rigidbody = rigid != entt::null && !registry.all_of<Disabled>(rigid) ? rigid : entt::null;
            bucket.kind = Kind::Trigger;
            bucket.parts.push_back(part);
            return;
        }
        if (rigid != entt::null) {
            if (registry.all_of<Disabled>(rigid))
                return;
            const Rigidbody& rb = registry.get<Rigidbody>(rigid);
            const bool frozen = rb.freezePositionX && rb.freezePositionY && rb.freezePositionZ &&
                                rb.freezeRotationX && rb.freezeRotationY && rb.freezeRotationZ;
            Bucket& bucket = buckets[bodyKey(rigid, false)];
            bucket.owner = rigid;
            bucket.rigidbody = rigid;
            bucket.kind = rb.isKinematic || frozen ? Kind::Kinematic : Kind::Dynamic;
            bucket.parts.push_back(part);
            return;
        }
        Bucket& bucket = buckets[bodyKey(part.entity, false)];
        bucket.owner = part.entity;
        bucket.kind = Kind::Static;
        bucket.parts.push_back(part);
    }

    void gather(const entt::registry& registry)
    {
        for (auto& [key, bucket] : buckets)
            bucket.parts.clear();
        rigidOwners.clear();
        for (auto [e, c] : registry.view<BoxCollider>(entt::exclude<Disabled>).each()) {
            Part part{e, ColliderType::Box, c.center};
            part.size = c.size;
            addPart(registry, part, c.isTrigger);
        }
        for (auto [e, c] : registry.view<SphereCollider>(entt::exclude<Disabled>).each()) {
            Part part{e, ColliderType::Sphere, c.center};
            part.radius = c.radius;
            addPart(registry, part, c.isTrigger);
        }
        for (auto [e, c] : registry.view<CapsuleCollider>(entt::exclude<Disabled>).each()) {
            Part part{e, ColliderType::Capsule, c.center};
            part.radius = c.radius;
            part.height = c.height;
            addPart(registry, part, c.isTrigger);
        }
        // Keys of objects that lost their colliders (or were destroyed) go; the rest keep
        // their part vectors' capacity
        std::erase_if(buckets, [](const auto& entry) { return entry.second.parts.empty(); });
        for (auto& [key, bucket] : buckets) {
            std::sort(bucket.parts.begin(), bucket.parts.end(), [](const Part& a, const Part& b) {
                return a.entity != b.entity ? a.entity < b.entity : a.type < b.type;
            });
        }
    }

    // The leaf shape of a part, in the body's frame: relative = inverse(owner pose) * world
    JPH::RefConst<JPH::Shape> leafShape(const Part& part, const glm::mat4& relative, glm::vec3& offset,
                                        glm::quat& rotation) const
    {
        const glm::vec3 scale(glm::length(glm::vec3(relative[0])), glm::length(glm::vec3(relative[1])),
                              glm::length(glm::vec3(relative[2])));
        offset = glm::vec3(relative * glm::vec4(part.center, 1.0f));
        rotation = rotationOf(relative);
        JPH::Ref<JPH::Shape> shape;
        switch (part.type) {
        case ColliderType::Box: {
            const glm::vec3 half = glm::max(glm::abs(part.size) * 0.5f * scale, glm::vec3(MinHalfExtent));
            const float rounding = std::min(JPH::cDefaultConvexRadius, 0.5f * std::min({half.x, half.y, half.z}));
            shape = new JPH::BoxShape(toJolt(half), rounding);
            break;
        }
        case ColliderType::Sphere: {
            const float r = std::max(std::abs(part.radius) * std::max({scale.x, scale.y, scale.z}), MinRadius);
            shape = new JPH::SphereShape(r);
            break;
        }
        case ColliderType::Capsule: {
            const float r = std::max(std::abs(part.radius) * std::max(scale.x, scale.z), MinRadius);
            const float halfHeight = std::abs(part.height) * 0.5f * scale.y - r;
            if (halfHeight > MinCapsuleHalfHeight)
                shape = new JPH::CapsuleShape(halfHeight, r);
            else
                shape = new JPH::SphereShape(r);
            break;
        }
        }
        shape->SetUserData(entityData(part.entity));
        return shape;
    }

    // Owner-relative matrices of a bucket's parts
    void relativeMatrices(const entt::registry& registry, const Bucket& bucket, const glm::vec3& pos,
                          const glm::quat& rot, std::vector<glm::mat4>& out) const
    {
        const glm::mat4 toBody = inverseRigid(pos, rot);
        out.clear();
        for (const Part& part : bucket.parts) {
            const WorldTransform* world = registry.try_get<WorldTransform>(part.entity);
            out.push_back(toBody * (world ? world->matrix : glm::mat4(1.0f)));
        }
    }

    void buildSignature(const entt::registry& registry, const Bucket& bucket, const std::vector<glm::mat4>& relative,
                        Signature& sig) const
    {
        sig.clear();
        sig.ids.push_back(static_cast<std::uint32_t>(bucket.kind));
        sig.ids.push_back(static_cast<std::uint32_t>(layerOf(registry, bucket.owner)));
        for (std::size_t i = 0; i < bucket.parts.size(); ++i) {
            const Part& part = bucket.parts[i];
            sig.ids.push_back(entt::to_integral(part.entity));
            sig.ids.push_back(static_cast<std::uint32_t>(part.type));
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 3; ++r)
                    sig.values.push_back(relative[i][c][r]);
            sig.values.insert(sig.values.end(), {part.center.x, part.center.y, part.center.z, part.size.x, part.size.y,
                                                 part.size.z, part.radius, part.height});
        }
        if (const PhysicsMaterial* material = registry.try_get<PhysicsMaterial>(bucket.owner)) {
            sig.ids.push_back(1);
            sig.values.insert(sig.values.end(), {material->friction, material->bounciness});
        }
        if (bucket.kind == Kind::Dynamic || bucket.kind == Kind::Kinematic) {
            const Rigidbody& rb = registry.get<Rigidbody>(bucket.owner);
            sig.ids.push_back(static_cast<std::uint32_t>(rb.useGravity) | static_cast<std::uint32_t>(rb.freezePositionX) << 1 |
                              static_cast<std::uint32_t>(rb.freezePositionY) << 2 |
                              static_cast<std::uint32_t>(rb.freezePositionZ) << 3 |
                              static_cast<std::uint32_t>(rb.freezeRotationX) << 4 |
                              static_cast<std::uint32_t>(rb.freezeRotationY) << 5 |
                              static_cast<std::uint32_t>(rb.freezeRotationZ) << 6 |
                              static_cast<std::uint32_t>(rb.collisionDetection) << 7);
            sig.values.insert(sig.values.end(), {rb.mass, rb.linearDamping, rb.angularDamping});
        }
    }

    JPH::RefConst<JPH::Shape> buildShape(const Bucket& bucket, const std::vector<glm::mat4>& relative) const
    {
        glm::vec3 offset;
        glm::quat rotation;
        if (bucket.parts.size() == 1) {
            JPH::RefConst<JPH::Shape> leaf = leafShape(bucket.parts[0], relative[0], offset, rotation);
            const bool identity = glm::dot(offset, offset) < 1e-12f && std::abs(std::abs(rotation.w) - 1.0f) < 1e-7f;
            if (identity)
                return leaf;
            return new JPH::RotatedTranslatedShape(toJolt(offset), toJolt(rotation), leaf);
        }
        JPH::StaticCompoundShapeSettings compound;
        for (std::size_t i = 0; i < bucket.parts.size(); ++i) {
            JPH::RefConst<JPH::Shape> leaf = leafShape(bucket.parts[i], relative[i], offset, rotation);
            compound.AddShape(toJolt(offset), toJolt(rotation), leaf);
        }
        const JPH::ShapeSettings::ShapeResult result = compound.Create(*runtime().temp);
        if (result.HasError()) {
            std::fprintf(stderr, "[Physics] compound shape failed: %s\n", result.GetError().c_str());
            return nullptr;
        }
        return result.Get();
    }

    void createBody(const entt::registry& registry, std::uint64_t key, const Bucket& bucket,
                    const std::vector<glm::mat4>& relative, const glm::vec3& pos, const glm::quat& rot,
                    const glm::vec3& linear, const glm::vec3& angular)
    {
        JPH::RefConst<JPH::Shape> shape = buildShape(bucket, relative);
        if (!shape)
            return;
        const int layer = layerOf(registry, bucket.owner);
        Group group = Group::Static;
        JPH::EMotionType motion = JPH::EMotionType::Static;
        if (bucket.kind == Kind::Dynamic) {
            group = Group::Moving;
            motion = JPH::EMotionType::Dynamic;
        } else if (bucket.kind == Kind::Kinematic) {
            group = Group::Moving;
            motion = JPH::EMotionType::Kinematic;
        } else if (bucket.kind == Kind::Trigger) {
            group = Group::Sensor;
        }
        JPH::BodyCreationSettings settings(shape, toJolt(pos), toJolt(rot), motion, objectLayer(group, layer));
        settings.mUserData = entityData(bucket.owner);
        settings.mIsSensor = bucket.kind == Kind::Trigger;
        if (const PhysicsMaterial* material = registry.try_get<PhysicsMaterial>(bucket.owner)) {
            settings.mFriction = std::max(material->friction, 0.0f);
            settings.mRestitution = std::clamp(material->bounciness, 0.0f, 1.0f);
        } else {
            settings.mFriction = 0.6f;
        }
        float mass = 1.0f;
        if (bucket.kind == Kind::Dynamic || bucket.kind == Kind::Kinematic) {
            const Rigidbody& rb = registry.get<Rigidbody>(bucket.owner);
            mass = std::max(rb.mass, 0.001f);
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = mass;
            settings.mLinearDamping = std::max(rb.linearDamping, 0.0f);
            settings.mAngularDamping = std::max(rb.angularDamping, 0.0f);
            settings.mGravityFactor = rb.useGravity ? 1.0f : 0.0f;
            settings.mMotionQuality = rb.collisionDetection == CollisionDetection::Continuous
                                          ? JPH::EMotionQuality::LinearCast
                                          : JPH::EMotionQuality::Discrete;
            if (bucket.kind == Kind::Dynamic) {
                std::uint8_t dofs = 0;
                dofs |= rb.freezePositionX ? 0 : static_cast<std::uint8_t>(JPH::EAllowedDOFs::TranslationX);
                dofs |= rb.freezePositionY ? 0 : static_cast<std::uint8_t>(JPH::EAllowedDOFs::TranslationY);
                dofs |= rb.freezePositionZ ? 0 : static_cast<std::uint8_t>(JPH::EAllowedDOFs::TranslationZ);
                dofs |= rb.freezeRotationX ? 0 : static_cast<std::uint8_t>(JPH::EAllowedDOFs::RotationX);
                dofs |= rb.freezeRotationY ? 0 : static_cast<std::uint8_t>(JPH::EAllowedDOFs::RotationY);
                dofs |= rb.freezeRotationZ ? 0 : static_cast<std::uint8_t>(JPH::EAllowedDOFs::RotationZ);
                settings.mAllowedDOFs = static_cast<JPH::EAllowedDOFs>(dofs);
                settings.mLinearVelocity = toJolt(linear);
                settings.mAngularVelocity = toJolt(angular);
            }
        }

        JPH::Body* body = bodies().CreateBody(settings);
        if (!body) {
            if (!warnedFull)
                std::fprintf(stderr, "[Physics] body limit (%u) reached; further colliders are ignored\n", MaxBodies);
            warnedFull = true;
            return;
        }
        const JPH::BodyID id = body->GetID();
        bodies().AddBody(id, bucket.kind == Kind::Dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        wakeAround(id);

        BodyRecord& record = records[key];
        record.id = id;
        record.owner = bucket.owner;
        record.rigidbody = bucket.rigidbody;
        record.kind = bucket.kind;
        record.signature = signature;
        record.mass = mass;
        const Rigidbody* rb = registry.try_get<Rigidbody>(bucket.owner);
        record.interpolate = bucket.kind == Kind::Dynamic && rb && rb->interpolate;
        record.pos = record.prevPos = pos;
        record.rot = record.prevRot = rot;
        if (const Transform* t = registry.try_get<Transform>(bucket.owner)) {
            record.writtenPos = t->getPos();
            record.writtenRot = t->getRot();
        }
        byBody[id.GetIndexAndSequenceNumber()] = key;
    }

    // Sleeping bodies next to a static body that moved or went away would float otherwise
    void wakeAround(const JPH::BodyID& id)
    {
        const JPH::AABox box = bodies().GetTransformedShape(id).GetWorldSpaceBounds();
        bodies().ActivateBodiesInAABox(box, {}, {});
    }

    void removeBody(std::uint64_t key)
    {
        const auto it = records.find(key);
        if (it == records.end())
            return;
        const JPH::BodyID id = it->second.id;
        // Contacts of a removed body end now; Jolt's own OnContactRemoved for them comes
        // in the next update and finds no pair
        for (auto pair = pairs.begin(); pair != pairs.end();) {
            ContactPair& p = pair->second;
            if (p.body1 == id || p.body2 == id) {
                pendingExits.push_back({p.owner1, p.owner2, ContactPhase::Exit});
                pendingExits.push_back({p.owner2, p.owner1, ContactPhase::Exit});
                pair = pairs.erase(pair);
            } else {
                ++pair;
            }
        }
        const JPH::AABox box = bodies().GetTransformedShape(id).GetWorldSpaceBounds();
        bodies().RemoveBody(id);
        bodies().DestroyBody(id);
        bodies().ActivateBodiesInAABox(box, {}, {});
        byBody.erase(id.GetIndexAndSequenceNumber());
        records.erase(it);
    }

    void sync(Scene& scene, SyncMode mode, float dt)
    {
        entt::registry& registry = scene.registry();
        gather(registry);

        for (auto& [key, record] : records)
            record.seen = false;
        std::vector<glm::mat4> relative;
        std::size_t created = 0;
        for (auto& [key, bucket] : buckets) {
            const WorldTransform* world = registry.try_get<WorldTransform>(bucket.owner);
            if (!world)
                continue;
            const glm::vec3 pos(world->matrix[3]);
            const glm::quat rot = rotationOf(world->matrix);
            relativeMatrices(registry, bucket, pos, rot, relative);
            buildSignature(registry, bucket, relative, signature);

            auto it = records.find(key);
            if (it != records.end() && !it->second.signature.matches(signature)) {
                // Rebuilt: a moving body keeps its velocity
                glm::vec3 linear(0.0f), angular(0.0f);
                if (it->second.kind == Kind::Dynamic) {
                    linear = toGlm(bodies().GetLinearVelocity(it->second.id));
                    angular = toGlm(bodies().GetAngularVelocity(it->second.id));
                }
                // A dynamic body keeps its simulated pose unless gameplay moved it
                glm::vec3 p = pos;
                glm::quat q = rot;
                if (it->second.kind == Kind::Dynamic && mode != SyncMode::Edit) {
                    const Transform* t = registry.try_get<Transform>(bucket.owner);
                    if (t && t->getPos() == it->second.writtenPos && t->getRot() == it->second.writtenRot) {
                        p = it->second.pos;
                        q = it->second.rot;
                        relativeMatrices(registry, bucket, p, q, relative);
                    }
                }
                removeBody(key);
                createBody(registry, key, bucket, relative, p, q, linear, angular);
                ++created;
                it = records.find(key);
                if (it != records.end())
                    it->second.seen = true;
                continue;
            }
            if (it == records.end()) {
                createBody(registry, key, bucket, relative, pos, rot, glm::vec3(0.0f), glm::vec3(0.0f));
                ++created;
                it = records.find(key);
                if (it != records.end())
                    it->second.seen = true;
                continue;
            }
            BodyRecord& record = it->second;
            record.seen = true;
            record.rigidbody = bucket.rigidbody;
            if (const Rigidbody* rb = registry.try_get<Rigidbody>(bucket.owner))
                record.interpolate = rb->interpolate;
            followScene(registry, record, mode, pos, rot, dt);
        }

        syncCharacters(registry);

        stale.clear();
        for (const auto& [key, record] : records) {
            if (!record.seen)
                stale.push_back(key);
        }
        for (const std::uint64_t key : stale)
            removeBody(key);
        if (created > 64)
            system->OptimizeBroadPhase();
    }

    // --- Character controllers ---

    void buildCharacterSignature(const entt::registry& registry, entt::entity e, const CharacterController& cc,
                                 const physics::WorldShape& shape, const glm::vec3& pos, Signature& sig) const
    {
        sig.clear();
        sig.ids.push_back(static_cast<std::uint32_t>(layerOf(registry, e)));
        const glm::vec3 offset = shape.center - pos;
        sig.values.insert(sig.values.end(), {shape.radius, shape.halfHeight, offset.x, offset.y, offset.z,
                                             cc.slopeLimit, cc.stepOffset, cc.skinWidth, cc.pushStrength});
    }

    void createCharacter(const entt::registry& registry, entt::entity e, const CharacterController& cc,
                         const physics::WorldShape& shape, const glm::vec3& pos)
    {
        const float radius = std::max(shape.radius, MinRadius);
        JPH::Ref<JPH::Shape> leaf;
        if (shape.halfHeight > MinCapsuleHalfHeight)
            leaf = new JPH::CapsuleShape(shape.halfHeight, radius);
        else
            leaf = new JPH::SphereShape(radius);
        leaf->SetUserData(entityData(e));
        const glm::vec3 offset = shape.center - pos;
        JPH::Ref<JPH::Shape> placed = new JPH::RotatedTranslatedShape(toJolt(offset), JPH::Quat::sIdentity(), leaf);
        placed->SetUserData(entityData(e));

        const int layer = layerOf(registry, e);
        JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
        settings->mShape = placed;
        settings->mInnerBodyShape = placed;
        settings->mInnerBodyLayer = objectLayer(Group::Moving, layer);
        settings->mMaxSlopeAngle = glm::radians(std::clamp(cc.slopeLimit, 0.0f, 89.9f));
        settings->mCharacterPadding = std::max(cc.skinWidth, 0.001f);
        settings->mMaxStrength = std::max(cc.pushStrength, 0.0f);
        // Only the bottom cap stands on things
        settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -(offset.y - shape.halfHeight));

        CharacterRecord& record = characters[e];
        record.character = new JPH::CharacterVirtual(settings, toJolt(pos), JPH::Quat::sIdentity(), entityData(e),
                                                     system.get());
        record.signature = signature;
        record.pos = pos;
        record.bottomY = offset.y - shape.halfHeight;
        record.topY = offset.y + shape.halfHeight;
        record.stepOffset = std::max(cc.stepOffset, 0.0f);
        record.layer = layer;
    }

    // Makes, rebuilds or teleports e's character to world; nullptr without a controller
    CharacterRecord* syncCharacter(const entt::registry& registry, entt::entity e, const glm::mat4& world)
    {
        const CharacterController* cc = registry.try_get<CharacterController>(e);
        if (!cc)
            return nullptr;
        const glm::vec3 pos(world[3]);
        const physics::WorldShape shape = physics::worldShape(*cc, world);
        buildCharacterSignature(registry, e, *cc, shape, pos, signature);
        auto it = characters.find(e);
        if (it == characters.end() || !it->second.signature.matches(signature)) {
            if (it != characters.end())
                characters.erase(it);
            createCharacter(registry, e, *cc, shape, pos);
            it = characters.find(e);
        } else if (it->second.pos != pos) {
            it->second.character->SetPosition(toJolt(pos));  // moved by gameplay or the editor
            it->second.pos = pos;
        }
        it->second.seen = true;
        return &it->second;
    }

    void syncCharacters(const entt::registry& registry)
    {
        for (auto& [e, record] : characters)
            record.seen = false;
        for (auto [e, cc, world] : registry.view<CharacterController, WorldTransform>(entt::exclude<Disabled>).each())
            syncCharacter(registry, e, world.matrix);
        std::erase_if(characters, [](const auto& entry) { return !entry.second.seen; });
    }

    std::uint8_t moveCharacter(Scene& scene, entt::entity e, const glm::vec3& motion, float dt)
    {
        entt::registry& registry = scene.registry();
        if (!registry.valid(e) || registry.all_of<Disabled>(e))
            return CollisionFlags::None;
        CharacterController* cc = registry.try_get<CharacterController>(e);
        Transform* t = registry.try_get<Transform>(e);
        if (!cc || !t)
            return CollisionFlags::None;
        // Where the Transform has it now: a script may have moved it since the last sync
        glm::mat4 parentWorld(1.0f);
        if (const Relationship* rel = registry.try_get<Relationship>(e); rel && rel->parent != entt::null) {
            if (const WorldTransform* w = registry.try_get<WorldTransform>(rel->parent))
                parentWorld = w->matrix;
        }
        const glm::mat4 world = parentWorld * t->getMatrix();
        CharacterRecord* record = syncCharacter(registry, e, world);
        if (!record)
            return CollisionFlags::None;
        JPH::CharacterVirtual& character = *record->character;

        dt = std::max(dt, 1e-5f);
        const glm::vec3 before = record->pos;
        character.SetLinearVelocity(toJolt(motion / dt));
        JPH::CharacterVirtual::ExtendedUpdateSettings update;
        update.mWalkStairsStepUp = JPH::Vec3(0.0f, record->stepOffset, 0.0f);
        update.mStickToFloorStepDown = JPH::Vec3(0.0f, -record->stepOffset, 0.0f);
        const JPH::ObjectLayer layer = objectLayer(Group::Moving, record->layer);
        IgnoreOwnBodies own;
        own.registry = &registry;
        own.self = e;
        character.ExtendedUpdate(dt, system->GetGravity(), update, system->GetDefaultBroadPhaseLayerFilter(layer),
                                 system->GetDefaultLayerFilter(layer), own, {}, *runtime().temp);

        const glm::vec3 after = toGlm(character.GetPosition());
        record->pos = after;
        std::uint8_t flags = CollisionFlags::None;
        for (const JPH::CharacterContact& contact : character.GetActiveContacts()) {
            if (!contact.mHadCollision || contact.mIsSensorB || contact.mWasDiscarded)
                continue;
            const float y = static_cast<float>(contact.mPosition.GetY()) - after.y;
            if (y <= record->bottomY)
                flags |= CollisionFlags::Below;
            else if (y >= record->topY)
                flags |= CollisionFlags::Above;
            else
                flags |= CollisionFlags::Sides;
        }
        cc->collisionFlags = flags;
        cc->isGrounded = character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
        cc->groundNormal = cc->isGrounded ? toGlm(character.GetGroundNormal()) : glm::vec3(0.0f, 1.0f, 0.0f);
        cc->velocity = (after - before) / dt;

        if (after != before) {
            t->setPos(glm::vec3(glm::inverse(parentWorld) * glm::vec4(after, 1.0f)));
            if (WorldTransform* w = registry.try_get<WorldTransform>(e))
                w->matrix[3] = glm::vec4(after, 1.0f);  // its children catch up at the next update
        }
        return flags;
    }

    // Moves a body the scene drives to where the scene has it
    void followScene(const entt::registry& registry, BodyRecord& record, SyncMode mode, const glm::vec3& pos,
                     const glm::quat& rot, float dt)
    {
        const auto teleport = [&](JPH::EActivation activation) {
            const bool isStatic = record.kind == Kind::Static || record.kind == Kind::Trigger;
            if (isStatic)
                wakeAround(record.id);
            bodies().SetPositionAndRotation(record.id, toJolt(pos), toJolt(rot), activation);
            if (isStatic)
                wakeAround(record.id);
            record.pos = record.prevPos = pos;
            record.rot = record.prevRot = rot;
        };
        switch (record.kind) {
        case Kind::Static:
        case Kind::Trigger:
            if (pos != record.pos || rot != record.rot)
                teleport(JPH::EActivation::DontActivate);
            break;
        case Kind::Kinematic:
            if (mode == SyncMode::Step) {
                bodies().MoveKinematic(record.id, toJolt(pos), toJolt(rot), dt);
                record.prevPos = record.pos;
                record.prevRot = record.rot;
                record.pos = pos;
                record.rot = rot;
            } else if (mode == SyncMode::Edit && (pos != record.pos || rot != record.rot)) {
                teleport(JPH::EActivation::DontActivate);
            }
            break;
        case Kind::Dynamic: {
            const Transform* t = registry.try_get<Transform>(record.owner);
            if (!t)
                break;
            const bool moved = t->getPos() != record.writtenPos || t->getRot() != record.writtenRot;
            if (mode == SyncMode::Edit ? (pos != record.pos || rot != record.rot) : moved) {
                teleport(mode == SyncMode::Edit ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
                record.writtenPos = t->getPos();
                record.writtenRot = t->getRot();
            }
            break;
        }
        }
    }

    // After an update: dynamic poses into Transforms, in the parent's space
    bool writeBack(entt::registry& registry)
    {
        bool any = false;
        for (auto& [key, record] : records) {
            if (record.kind != Kind::Dynamic)
                continue;
            JPH::RVec3 p;
            JPH::Quat q;
            bodies().GetPositionAndRotation(record.id, p, q);
            const glm::vec3 pos = toGlm(p);
            const glm::quat rot = glm::normalize(toGlm(q));
            if (pos == record.pos && rot == record.rot)
                continue;
            record.pos = pos;
            record.rot = rot;
            Transform* t = registry.try_get<Transform>(record.owner);
            if (!t)
                continue;
            glm::mat4 parentWorld(1.0f);
            if (const Relationship* rel = registry.try_get<Relationship>(record.owner); rel && rel->parent != entt::null) {
                if (const WorldTransform* w = registry.try_get<WorldTransform>(rel->parent))
                    parentWorld = w->matrix;
            }
            t->setPos(glm::vec3(glm::inverse(parentWorld) * glm::vec4(pos, 1.0f)));
            t->setRot(glm::conjugate(rotationOf(parentWorld)) * rot);
            record.writtenPos = t->getPos();
            record.writtenRot = t->getRot();
            any = true;
        }
        return any;
    }

    // Sensors on objects that just moved with their Rigidbody
    void followTriggers(const entt::registry& registry)
    {
        for (auto& [key, record] : records) {
            if (record.kind != Kind::Trigger || record.rigidbody == entt::null)
                continue;
            if (const WorldTransform* world = registry.try_get<WorldTransform>(record.owner))
                followScene(registry, record, SyncMode::Step, glm::vec3(world->matrix[3]), rotationOf(world->matrix), 0.0f);
        }
    }

    // --- Events ---

    void collectContacts()
    {
        std::vector<ContactReport> reports;
        std::vector<RemovedReport> removed;
        {
            const std::lock_guard lock(contactRecorder.mutex);
            reports.swap(contactRecorder.contacts);
            removed.swap(contactRecorder.removed);
        }
        for (const ContactReport& r : reports) {
            const BodyRecord* a = recordOf(r.body1);
            const BodyRecord* b = recordOf(r.body2);
            if (!a || !b)
                continue;
            auto [it, inserted] = pairs.try_emplace(pairKey(r.body1, r.body2));
            ContactPair& pair = it->second;
            if (inserted) {
                pair.body1 = r.body1;
                pair.body2 = r.body2;
                pair.owner1 = a->owner;
                pair.owner2 = b->owner;
                pair.entered = true;
            }
            pair.touching = true;
            pair.point = r.point;
            pair.normal = r.normal;
            pair.velocity1 = r.velocity1;
            pair.velocity2 = r.velocity2;
        }
        for (const RemovedReport& r : removed) {
            const auto it = pairs.find(pairKey(r.body1, r.body2));
            if (it != pairs.end())
                it->second.removed = true;
        }

        const auto emit = [&](const ContactPair& p, ContactPhase phase) {
            CollisionEvent e1{p.owner1, p.owner2, phase};
            CollisionEvent e2{p.owner2, p.owner1, phase};
            if (phase != ContactPhase::Exit) {
                e1.point = e2.point = p.point;
                e1.normal = -p.normal;  // Jolt's normal pushes body 2 away from body 1
                e2.normal = p.normal;
                e1.relativeVelocity = p.velocity1 - p.velocity2;
                e2.relativeVelocity = p.velocity2 - p.velocity1;
            }
            collisionEvents.push_back(e1);
            collisionEvents.push_back(e2);
        };
        for (auto it = pairs.begin(); it != pairs.end();) {
            ContactPair& p = it->second;
            if (p.removed) {
                p.touching = system->WereBodiesInContact(p.body1, p.body2);
                p.removed = false;
            }
            const bool touching = p.touching;
            if (p.entered)
                emit(p, ContactPhase::Enter);
            if (touching) {
                if (!p.entered)
                    emit(p, ContactPhase::Stay);
                p.sleeping = false;
            } else {
                // Jolt drops the contacts of bodies that fall asleep; they still touch
                const bool asleep = recordOf(p.body1) && recordOf(p.body2) && !bodies().IsActive(p.body1) &&
                                    !bodies().IsActive(p.body2);
                if (asleep && !p.entered) {
                    p.sleeping = true;
                } else {
                    emit(p, ContactPhase::Exit);
                    it = pairs.erase(it);
                    continue;
                }
            }
            p.entered = false;
            ++it;
        }
    }

    // Overlap test of every sensor; Enter / Stay / Exit from the difference with last step
    void collectTriggers(const entt::registry& registry)
    {
        class OverlapCollector final : public JPH::CollideShapeCollector
        {
        public:
            std::vector<entt::entity>* out = nullptr;
            void AddHit(const JPH::CollideShapeResult& result) override
            {
                if (const JPH::TransformedShape* shape = GetContext())
                    out->push_back(entityFrom(shape->GetSubShapeUserData(result.mSubShapeID2)));
            }
        };

        using Pair = std::pair<entt::entity, entt::entity>;
        std::vector<Pair> current;
        std::vector<entt::entity> hits;
        const JPH::NarrowPhaseQuery& query = system->GetNarrowPhaseQuery();
        for (const auto& [key, record] : records) {
            if (record.kind != Kind::Trigger)
                continue;
            hits.clear();
            OverlapCollector collector;
            collector.out = &hits;
            const JPH::TransformedShape shape = bodies().GetTransformedShape(record.id);
            const JPH::IgnoreSingleBodyFilter self(record.id);
            query.CollideShape(shape.mShape, shape.GetShapeScale(), shape.GetCenterOfMassTransform(),
                               JPH::CollideShapeSettings(), shape.mShapePositionCOM, collector, {}, {}, self);
            const int layer = layerOf(registry, record.owner);
            for (const entt::entity other : hits) {
                if (other == record.owner || !registry.valid(other) || registry.all_of<Disabled>(other) ||
                    !layersCollide(layer, layerOf(registry, other)))
                    continue;
                current.push_back(std::minmax(record.owner, other));
            }
        }
        std::sort(current.begin(), current.end());
        current.erase(std::unique(current.begin(), current.end()), current.end());

        triggerEvents.clear();
        const auto emit = [&](const Pair& pair, ContactPhase phase) {
            if (registry.valid(pair.first))
                triggerEvents.push_back({pair.first, pair.second, phase});
            if (registry.valid(pair.second))
                triggerEvents.push_back({pair.second, pair.first, phase});
        };
        auto now = current.begin();
        auto before = overlaps.begin();
        while (now != current.end() || before != overlaps.end()) {
            if (before == overlaps.end() || (now != current.end() && *now < *before)) {
                emit(*now++, ContactPhase::Enter);
            } else if (now == current.end() || *before < *now) {
                emit(*before++, ContactPhase::Exit);
            } else {
                emit(*now++, ContactPhase::Stay);
                ++before;
            }
        }
        overlaps = std::move(current);
    }

    bool layersCollide(int a, int b) const { return (layerMatrix[a & 31] >> (b & 31) & 1u) != 0; }

    // --- Rigidbody calls ---

    bool apply(const Command& c)
    {
        BodyRecord* record = rigidRecord(c.entity);
        if (!record)
            return false;
        JPH::BodyInterface& bi = bodies();
        const JPH::BodyID id = record->id;
        if (c.type == CommandType::SetVelocity || c.type == CommandType::SetAngularVelocity) {
            if (c.type == CommandType::SetVelocity)
                bi.SetLinearVelocity(id, toJolt(c.a));
            else
                bi.SetAngularVelocity(id, toJolt(c.a));
            return true;
        }
        if (record->kind != Kind::Dynamic)
            return true;  // forces don't move kinematic bodies
        const float mass = record->mass;
        switch (c.type) {
        case CommandType::Force:
            switch (c.mode) {
            case physics::ForceMode::Force: bi.AddForce(id, toJolt(c.a)); break;
            case physics::ForceMode::Acceleration: bi.AddForce(id, toJolt(c.a * mass)); break;
            case physics::ForceMode::Impulse: bi.AddImpulse(id, toJolt(c.a)); break;
            case physics::ForceMode::VelocityChange: bi.AddLinearVelocity(id, toJolt(c.a)); break;
            }
            break;
        case CommandType::ForceAtPosition:
            switch (c.mode) {
            case physics::ForceMode::Force: bi.AddForce(id, toJolt(c.a), toJolt(c.b)); break;
            case physics::ForceMode::Acceleration: bi.AddForce(id, toJolt(c.a * mass), toJolt(c.b)); break;
            case physics::ForceMode::Impulse: bi.AddImpulse(id, toJolt(c.a), toJolt(c.b)); break;
            case physics::ForceMode::VelocityChange: bi.AddImpulse(id, toJolt(c.a * mass), toJolt(c.b)); break;
            }
            break;
        case CommandType::Torque:
            switch (c.mode) {
            case physics::ForceMode::Force: bi.AddTorque(id, toJolt(c.a)); break;
            case physics::ForceMode::Impulse: bi.AddAngularImpulse(id, toJolt(c.a)); break;
            case physics::ForceMode::VelocityChange:
                bi.SetAngularVelocity(id, bi.GetAngularVelocity(id) + toJolt(c.a));
                break;
            case physics::ForceMode::Acceleration: {
                // Torque = inertia * angular acceleration; no inertia on frozen axes
                JPH::Vec3 torque = JPH::Vec3::sZero();
                {
                    const JPH::BodyLockRead lock(system->GetBodyLockInterface(), id);
                    if (!lock.Succeeded())
                        break;
                    JPH::Mat44 inertia;
                    if (!inertia.SetInversed3x3(lock.GetBody().GetInverseInertia()))
                        break;
                    torque = inertia.Multiply3x3(toJolt(c.a));
                }
                bi.AddTorque(id, torque);
                break;
            }
            }
            break;
        case CommandType::SetVelocity:
        case CommandType::SetAngularVelocity:
            break;
        }
        return true;
    }

    void command(const Command& c)
    {
        if (!apply(c))
            commands.push_back(c);
    }

    // --- Queries ---

    bool accepts(const entt::registry& registry, entt::entity e, std::uint32_t layerMask) const
    {
        return registry.valid(e) && !registry.all_of<Disabled>(e) &&
               (layerMask == physics::AllLayers || (layerMask & physics::layerBit(layerOf(registry, e))) != 0);
    }

    void castRay(const entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction,
                 float maxDistance, std::uint32_t layerMask, physics::Triggers triggers, bool all,
                 std::vector<RaycastHit>& out) const
    {
        const float len2 = glm::dot(direction, direction);
        if (len2 < 1e-12f || !(maxDistance >= 0.0f))
            return;
        const glm::vec3 dir = direction / std::sqrt(len2);
        const float length = std::min(maxDistance, physics::MaxRayDistance);
        const JPH::RRayCast ray(toJolt(origin), toJolt(dir * length));

        class RayCollector final : public JPH::CastRayCollector
        {
        public:
            const Impl* impl;
            const entt::registry* registry;
            const JPH::RRayCast* ray;
            std::uint32_t mask;
            bool all;
            std::vector<Hit> hits;

            void AddHit(const JPH::RayCastResult& result) override
            {
                const JPH::TransformedShape* shape = GetContext();
                if (!shape)
                    return;
                const entt::entity e = entityFrom(shape->GetSubShapeUserData(result.mSubShapeID2));
                if (!impl->accepts(*registry, e, mask))
                    return;
                const JPH::Vec3 normal =
                    shape->GetWorldSpaceSurfaceNormal(result.mSubShapeID2, ray->GetPointOnRay(result.mFraction));
                if (all) {
                    hits.push_back({e, result.mBodyID, result.mFraction, toGlm(normal)});
                } else if (hits.empty() || result.mFraction < hits[0].fraction) {
                    hits.assign(1, {e, result.mBodyID, result.mFraction, toGlm(normal)});
                    UpdateEarlyOutFraction(result.mFraction);
                }
            }
        };
        RayCollector collector;
        collector.impl = this;
        collector.registry = &registry;
        collector.ray = &ray;
        collector.mask = layerMask;
        collector.all = all;

        // Not solid, back faces ignored: a ray starting inside a collider passes out of it
        JPH::RayCastSettings settings;
        settings.mTreatConvexAsSolid = false;
        settings.SetBackFaceMode(JPH::EBackFaceMode::IgnoreBackFaces);
        system->GetNarrowPhaseQuery().CastRay(ray, settings, collector,
                                              QueryBroadPhaseFilter(triggers == physics::Triggers::Hit));

        std::sort(collector.hits.begin(), collector.hits.end(),
                  [](const Hit& a, const Hit& b) { return a.fraction < b.fraction; });
        for (const Hit& h : collector.hits) {
            RaycastHit hit;
            hit.entity = h.entity;
            if (const BodyRecord* record = recordOf(h.body))
                hit.rigidbody = record->kind == Kind::Static ? entt::null : record->rigidbody;
            hit.distance = h.fraction * length;
            hit.point = origin + dir * hit.distance;
            hit.normal = h.normal;
            out.push_back(hit);
        }
    }
};

PhysicsWorld::PhysicsWorld() : m_impl(std::make_unique<Impl>()) {}
PhysicsWorld::~PhysicsWorld() = default;
PhysicsWorld::PhysicsWorld(PhysicsWorld&&) noexcept = default;
PhysicsWorld& PhysicsWorld::operator=(PhysicsWorld&&) noexcept = default;

void PhysicsWorld::step(Scene& scene, float dt)
{
    const auto start = std::chrono::steady_clock::now();
    Impl& w = *m_impl;
    entt::registry& registry = scene.registry();
    w.collisionEvents.clear();
    w.sync(scene, SyncMode::Step, dt);
    // Exits of bodies removed since the last step, this sync's included
    w.collisionEvents.swap(w.pendingExits);
    std::vector<Command> queued;
    queued.swap(w.commands);
    for (const Command& c : queued)
        w.apply(c);  // a body still missing after the sync never comes: dropped

    for (auto& [key, record] : w.records) {
        if (record.kind == Kind::Dynamic) {
            record.prevPos = record.pos;
            record.prevRot = record.rot;
        }
    }
    const int collisionSteps = std::max(1, static_cast<int>(std::ceil(dt / CollisionStepLength - 1e-3f)));
    const JPH::EPhysicsUpdateError error =
        w.system->Update(dt, collisionSteps, runtime().temp.get(), runtime().jobs.get());
    if (error != JPH::EPhysicsUpdateError::None && !w.warnedUpdate) {
        std::fprintf(stderr, "[Physics] update ran out of space (error %u); raise the limits in PhysicsWorld.cpp\n",
                     static_cast<unsigned>(error));
        w.warnedUpdate = true;
    }

    if (w.writeBack(registry)) {
        scene.updateWorldTransforms();
        w.followTriggers(registry);
    }
    w.collectContacts();
    w.collectTriggers(registry);
    w.stepMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
}

const std::vector<TriggerEvent>& PhysicsWorld::triggerEvents() const { return m_impl->triggerEvents; }
const std::vector<CollisionEvent>& PhysicsWorld::collisionEvents() const { return m_impl->collisionEvents; }

void PhysicsWorld::syncFrame(Scene& scene, bool simulating)
{
    m_impl->sync(scene, simulating ? SyncMode::Frame : SyncMode::Edit, 0.0f);
}

void PhysicsWorld::interpolate(Scene& scene, float alpha)
{
    entt::registry& registry = scene.registry();
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    const auto apply = [&](auto&& self, entt::entity e, const glm::mat4& delta) -> void {
        if (WorldTransform* world = registry.try_get<WorldTransform>(e))
            world->matrix = delta * world->matrix;
        scene.forEachChild(e, [&](entt::entity child) { self(self, child, delta); });
    };
    for (const auto& [key, record] : m_impl->records) {
        if (record.kind != Kind::Dynamic || !record.interpolate ||
            (record.prevPos == record.pos && record.prevRot == record.rot))
            continue;
        const Transform* t = registry.try_get<Transform>(record.owner);
        if (!t || t->getPos() != record.writtenPos || t->getRot() != record.writtenRot)
            continue;  // moved by gameplay since the step: it's where the scene says
        const glm::vec3 pos = glm::mix(record.prevPos, record.pos, alpha);
        const glm::quat rot = glm::slerp(record.prevRot, record.rot, alpha);
        apply(apply, record.owner, rigidMatrix(pos, rot) * inverseRigid(record.pos, record.rot));
    }
}

void PhysicsWorld::reset()
{
    Impl& w = *m_impl;
    w.overlaps.clear();
    w.triggerEvents.clear();
    w.pairs.clear();
    w.collisionEvents.clear();
    w.pendingExits.clear();
    w.commands.clear();
    {
        const std::lock_guard lock(w.contactRecorder.mutex);
        w.contactRecorder.contacts.clear();
        w.contactRecorder.removed.clear();
    }
    for (auto& [key, record] : w.records) {
        if (record.kind == Kind::Dynamic || record.kind == Kind::Kinematic)
            w.bodies().SetLinearAndAngularVelocity(record.id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        if (record.kind == Kind::Dynamic)
            w.bodies().ActivateBody(record.id);
        record.prevPos = record.pos;
        record.prevRot = record.rot;
    }
}

void PhysicsWorld::setGravity(const glm::vec3& gravity)
{
    m_impl->system->SetGravity(toJolt(gravity));
}

glm::vec3 PhysicsWorld::gravity() const
{
    return toGlm(m_impl->system->GetGravity());
}

void PhysicsWorld::setLayerCollision(int a, int b, bool collide)
{
    a &= 31;
    b &= 31;
    std::array<std::uint32_t, 32>& m = m_impl->layerMatrix;
    if (collide) {
        m[a] |= 1u << b;
        m[b] |= 1u << a;
    } else {
        m[a] &= ~(1u << b);
        m[b] &= ~(1u << a);
    }
}

bool PhysicsWorld::layersCollide(int a, int b) const
{
    return m_impl->layersCollide(a, b);
}

glm::vec3 PhysicsWorld::velocity(entt::entity e) const
{
    const BodyRecord* record = m_impl->rigidRecord(e);
    return record ? toGlm(m_impl->bodies().GetLinearVelocity(record->id)) : glm::vec3(0.0f);
}

void PhysicsWorld::setVelocity(entt::entity e, const glm::vec3& velocity)
{
    m_impl->command({e, CommandType::SetVelocity, velocity});
}

glm::vec3 PhysicsWorld::angularVelocity(entt::entity e) const
{
    const BodyRecord* record = m_impl->rigidRecord(e);
    return record ? toGlm(m_impl->bodies().GetAngularVelocity(record->id)) : glm::vec3(0.0f);
}

void PhysicsWorld::setAngularVelocity(entt::entity e, const glm::vec3& velocity)
{
    m_impl->command({e, CommandType::SetAngularVelocity, velocity});
}

void PhysicsWorld::addForce(entt::entity e, const glm::vec3& force, physics::ForceMode mode)
{
    m_impl->command({e, CommandType::Force, force, glm::vec3(0.0f), mode});
}

void PhysicsWorld::addForceAtPosition(entt::entity e, const glm::vec3& force, const glm::vec3& point,
                                      physics::ForceMode mode)
{
    m_impl->command({e, CommandType::ForceAtPosition, force, point, mode});
}

void PhysicsWorld::addTorque(entt::entity e, const glm::vec3& torque, physics::ForceMode mode)
{
    m_impl->command({e, CommandType::Torque, torque, glm::vec3(0.0f), mode});
}

bool PhysicsWorld::isSleeping(entt::entity e) const
{
    const BodyRecord* record = m_impl->rigidRecord(e);
    return record && !m_impl->bodies().IsActive(record->id);
}

void PhysicsWorld::wakeUp(entt::entity e)
{
    if (const BodyRecord* record = m_impl->rigidRecord(e))
        m_impl->bodies().ActivateBody(record->id);
}

std::uint8_t PhysicsWorld::moveCharacter(Scene& scene, entt::entity e, const glm::vec3& motion, float dt)
{
    return m_impl->moveCharacter(scene, e, motion, dt);
}

bool PhysicsWorld::simpleMoveCharacter(Scene& scene, entt::entity e, const glm::vec3& speed, float dt)
{
    CharacterController* cc = scene.registry().try_get<CharacterController>(e);
    if (!cc)
        return false;
    dt = std::max(dt, 1e-5f);
    // Like Unity: falls from rest when it leaves the ground, and keeps pressing down a
    // little while grounded so it stays grounded on slopes and step downs
    if (cc->isGrounded)
        cc->fallSpeed = 0.0f;
    cc->fallSpeed += m_impl->system->GetGravity().GetY() * dt;
    m_impl->moveCharacter(scene, e, glm::vec3(speed.x, cc->fallSpeed, speed.z) * dt, dt);
    if (cc->isGrounded || ((cc->collisionFlags & CollisionFlags::Above) != 0 && cc->fallSpeed > 0.0f))
        cc->fallSpeed = 0.0f;
    return cc->isGrounded;
}

bool PhysicsWorld::raycast(const entt::registry& registry, const glm::vec3& origin, const glm::vec3& direction,
                           RaycastHit& hit, float maxDistance, std::uint32_t layerMask,
                           physics::Triggers triggers) const
{
    std::vector<RaycastHit> hits;
    m_impl->castRay(registry, origin, direction, maxDistance, layerMask, triggers, false, hits);
    if (hits.empty())
        return false;
    hit = hits.front();
    return true;
}

std::vector<RaycastHit> PhysicsWorld::raycastAll(const entt::registry& registry, const glm::vec3& origin,
                                                 const glm::vec3& direction, float maxDistance,
                                                 std::uint32_t layerMask, physics::Triggers triggers) const
{
    std::vector<RaycastHit> hits;
    m_impl->castRay(registry, origin, direction, maxDistance, layerMask, triggers, true, hits);
    return hits;
}

std::vector<entt::entity> PhysicsWorld::overlapSphere(const entt::registry& registry, const glm::vec3& center,
                                                      float radius, std::uint32_t layerMask,
                                                      physics::Triggers triggers) const
{
    class Collector final : public JPH::CollideShapeCollector
    {
    public:
        std::vector<entt::entity> found;
        void AddHit(const JPH::CollideShapeResult& result) override
        {
            if (const JPH::TransformedShape* shape = GetContext())
                found.push_back(entityFrom(shape->GetSubShapeUserData(result.mSubShapeID2)));
        }
    };
    JPH::SphereShape probe(std::max(std::abs(radius), MinRadius));
    probe.SetEmbedded();
    Collector collector;
    m_impl->system->GetNarrowPhaseQuery().CollideShape(&probe, JPH::Vec3::sOne(),
                                                       JPH::RMat44::sTranslation(toJolt(center)),
                                                       JPH::CollideShapeSettings(), toJolt(center), collector,
                                                       QueryBroadPhaseFilter(triggers == physics::Triggers::Hit));
    std::vector<entt::entity> out;
    for (const entt::entity e : collector.found) {
        if (m_impl->accepts(registry, e, layerMask))
            out.push_back(e);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

bool PhysicsWorld::debugDrawAvailable()
{
#ifdef JPH_DEBUG_RENDERER
    return true;
#else
    return false;
#endif
}

void PhysicsWorld::debugDraw(const PhysicsDebugSettings& settings, const glm::vec3& cameraPosition,
                             std::vector<PhysicsDebugLine>& lines)
{
#ifdef JPH_DEBUG_RENDERER
    Runtime& r = runtime();
    if (!r.lines)
        r.lines = std::make_unique<LineRenderer>();
    r.lines->out = &lines;
    r.lines->SetCameraPos(toJolt(cameraPosition));

    class SensorFilter final : public JPH::BodyDrawFilter
    {
    public:
        bool sensors = true;
        bool ShouldDraw(const JPH::Body& body) const override { return sensors || !body.IsSensor(); }
    };
    SensorFilter filter;
    filter.sensors = settings.triggers;

    JPH::BodyManager::DrawSettings draw;
    draw.mDrawShape = settings.shapes;
    draw.mDrawShapeWireframe = true;
    draw.mDrawShapeColor = settings.sleepColors ? JPH::BodyManager::EShapeColor::SleepColor
                                                : JPH::BodyManager::EShapeColor::MotionTypeColor;
    draw.mDrawBoundingBox = settings.boundingBoxes;
    draw.mDrawCenterOfMassTransform = settings.centerOfMass;
    draw.mDrawVelocity = settings.velocities;
    m_impl->system->DrawBodies(draw, r.lines.get(), &filter);

    if (settings.contacts) {
        constexpr std::uint32_t PointColor = 0xff00ffffu;   // yellow
        constexpr std::uint32_t NormalColor = 0xff0080ffu;  // orange
        constexpr float Cross = 0.05f, Normal = 0.3f;
        for (const auto& [key, pair] : m_impl->pairs) {
            if (!pair.touching)
                continue;
            const glm::vec3& p = pair.point;
            for (int axis = 0; axis < 3; ++axis) {
                glm::vec3 d(0.0f);
                d[axis] = Cross;
                lines.push_back({p - d, p + d, PointColor});
            }
            lines.push_back({p, p + pair.normal * Normal, NormalColor});
        }
    }
    r.lines->out = nullptr;
#else
    (void)settings;
    (void)cameraPosition;
    (void)lines;
#endif
}

PhysicsStats PhysicsWorld::stats() const
{
    PhysicsStats s;
    s.bodies = m_impl->system->GetNumBodies();
    s.activeBodies = m_impl->system->GetNumActiveBodies(JPH::EBodyType::RigidBody);
    s.contactPairs = m_impl->pairs.size();
    s.stepMs = m_impl->stepMs;
    return s;
}
