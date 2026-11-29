#include "Physics.h"

#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"

#include <algorithm>
#include <cmath>

namespace physics
{
namespace
{
constexpr float Epsilon = 1e-12f;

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

glm::vec3 safeNormalize(const glm::vec3& v)
{
    const float len2 = glm::dot(v, v);
    return len2 > Epsilon ? v / std::sqrt(len2) : glm::vec3(1.0f, 0.0f, 0.0f);
}

glm::vec3 support(const WorldShape& s, const glm::vec3& d)
{
    switch (s.kind) {
    case ShapeKind::Sphere:
        return s.center + safeNormalize(d) * s.radius;
    case ShapeKind::Capsule:
        return s.center + s.axes[1] * (glm::dot(d, s.axes[1]) >= 0.0f ? s.halfHeight : -s.halfHeight) +
               safeNormalize(d) * s.radius;
    case ShapeKind::Box:
        break;
    }
    glm::vec3 p = s.center;
    for (int i = 0; i < 3; ++i)
        p += s.axes[i] * (glm::dot(d, s.axes[i]) >= 0.0f ? s.halfExtents[i] : -s.halfExtents[i]);
    return p;
}

glm::vec3 halfBounds(const WorldShape& s)
{
    switch (s.kind) {
    case ShapeKind::Sphere:
        return glm::vec3(s.radius);
    case ShapeKind::Capsule:
        return glm::abs(s.axes[1]) * s.halfHeight + glm::vec3(s.radius);
    case ShapeKind::Box:
        break;
    }
    return glm::abs(s.axes[0]) * s.halfExtents.x + glm::abs(s.axes[1]) * s.halfExtents.y +
           glm::abs(s.axes[2]) * s.halfExtents.z;
}

bool boundsOverlap(const WorldShape& a, const WorldShape& b)
{
    const glm::vec3 reach = halfBounds(a) + halfBounds(b);
    const glm::vec3 d = glm::abs(a.center - b.center);
    return d.x <= reach.x && d.y <= reach.y && d.z <= reach.z;
}

// --- GJK, boolean: does the Minkowski difference contain the origin ---

struct Simplex
{
    glm::vec3 p[4];
    int n = 0;
};

bool line(Simplex& s, glm::vec3& d)
{
    const glm::vec3 a = s.p[0], b = s.p[1];
    const glm::vec3 ab = b - a, ao = -a;
    if (glm::dot(ab, ao) > 0.0f) {
        d = glm::cross(glm::cross(ab, ao), ab);
    } else {
        s.n = 1;
        d = ao;
    }
    return false;
}

bool triangle(Simplex& s, glm::vec3& d)
{
    const glm::vec3 a = s.p[0], b = s.p[1], c = s.p[2];
    const glm::vec3 ab = b - a, ac = c - a, ao = -a;
    const glm::vec3 abc = glm::cross(ab, ac);
    if (glm::dot(glm::cross(abc, ac), ao) > 0.0f) {
        if (glm::dot(ac, ao) > 0.0f) {
            s.p[1] = c;
            s.n = 2;
            d = glm::cross(glm::cross(ac, ao), ac);
            return false;
        }
        s.n = 2;
        return line(s, d);
    }
    if (glm::dot(glm::cross(ab, abc), ao) > 0.0f) {
        s.n = 2;
        return line(s, d);
    }
    if (glm::dot(abc, ao) > 0.0f) {
        d = abc;
    } else {
        s.p[1] = c;
        s.p[2] = b;
        d = -abc;
    }
    return false;
}

bool tetrahedron(Simplex& s, glm::vec3& d)
{
    const glm::vec3 a = s.p[0], b = s.p[1], c = s.p[2], e = s.p[3];
    const glm::vec3 ab = b - a, ac = c - a, ae = e - a, ao = -a;
    if (glm::dot(glm::cross(ab, ac), ao) > 0.0f) {
        s.n = 3;
        return triangle(s, d);
    }
    if (glm::dot(glm::cross(ac, ae), ao) > 0.0f) {
        s.p[1] = c;
        s.p[2] = e;
        s.n = 3;
        return triangle(s, d);
    }
    if (glm::dot(glm::cross(ae, ab), ao) > 0.0f) {
        s.p[1] = e;
        s.p[2] = b;
        s.n = 3;
        return triangle(s, d);
    }
    return true;
}

bool nextSimplex(Simplex& s, glm::vec3& d)
{
    switch (s.n) {
    case 2:
        return line(s, d);
    case 3:
        return triangle(s, d);
    default:
        return tetrahedron(s, d);
    }
}

float raySphere(const glm::vec3& center, float radius, const glm::vec3& origin, const glm::vec3& direction)
{
    const glm::vec3 oc = origin - center;
    const float c = glm::dot(oc, oc) - radius * radius;
    if (c <= 0.0f)
        return -1.0f;
    const float b = glm::dot(oc, direction);
    const float h = b * b - c;
    if (h < 0.0f)
        return -1.0f;
    return -b - std::sqrt(h);
}

glm::vec3 closestOnSegment(const glm::vec3& a, const glm::vec3& b, const glm::vec3& p)
{
    const glm::vec3 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    const float t = len2 > Epsilon ? std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return a + ab * t;
}

float rayBox(const WorldShape& s, const glm::vec3& origin, const glm::vec3& direction, glm::vec3* normal)
{
    const glm::mat3 toLocal = glm::transpose(s.axes);
    const glm::vec3 o = toLocal * (origin - s.center);
    const glm::vec3 d = toLocal * direction;
    const glm::vec3& h = s.halfExtents;
    if (std::abs(o.x) <= h.x && std::abs(o.y) <= h.y && std::abs(o.z) <= h.z)
        return -1.0f;

    float tNear = -Infinity, tFar = Infinity;
    int axis = 0;
    float sign = 1.0f;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(d[i]) < 1e-9f) {
            if (std::abs(o[i]) > h[i])
                return -1.0f;
            continue;
        }
        float t1 = (-h[i] - o[i]) / d[i];
        float t2 = (h[i] - o[i]) / d[i];
        if (t1 > t2)
            std::swap(t1, t2);
        if (t1 > tNear) {
            tNear = t1;
            axis = i;
            sign = d[i] > 0.0f ? -1.0f : 1.0f;
        }
        tFar = std::min(tFar, t2);
        if (tNear > tFar)
            return -1.0f;
    }
    if (tNear < 0.0f)
        return -1.0f;
    if (normal)
        *normal = s.axes[axis] * sign;
    return tNear;
}

float rayCapsule(const WorldShape& s, const glm::vec3& origin, const glm::vec3& direction, glm::vec3* normal)
{
    const glm::vec3 pa = s.center - s.axes[1] * s.halfHeight;
    const glm::vec3 pb = s.center + s.axes[1] * s.halfHeight;
    const float r = s.radius;
    const glm::vec3 inside = origin - closestOnSegment(pa, pb, origin);
    if (glm::dot(inside, inside) <= r * r)
        return -1.0f;

    float best = Infinity;
    for (const glm::vec3& cap : {pa, pb}) {
        if (const float t = raySphere(cap, r, origin, direction); t >= 0.0f)
            best = std::min(best, t);
    }
    const glm::vec3 ba = pb - pa, oa = origin - pa;
    const float baba = glm::dot(ba, ba);
    const float bard = glm::dot(ba, direction);
    const float a = baba - bard * bard;
    if (baba > Epsilon && a > 1e-9f) {
        const float baoa = glm::dot(ba, oa);
        const float b = baba * glm::dot(direction, oa) - baoa * bard;
        const float c = baba * glm::dot(oa, oa) - baoa * baoa - r * r * baba;
        const float h = b * b - a * c;
        if (h >= 0.0f) {
            const float t = (-b - std::sqrt(h)) / a;
            const float y = baoa + t * bard;
            if (t >= 0.0f && y > 0.0f && y < baba)
                best = std::min(best, t);
        }
    }
    if (best == Infinity)
        return -1.0f;
    if (normal) {
        const glm::vec3 p = origin + direction * best;
        *normal = safeNormalize(p - closestOnSegment(pa, pb, p));
    }
    return best;
}

int layerOf(const entt::registry& registry, entt::entity e)
{
    const Layer* layer = registry.try_get<Layer>(e);
    return layer ? layer->index : 0;
}

// fn(entity, shape, isTrigger) for every collider of every object not tagged Disabled
template<typename Fn>
void forEachShape(const entt::registry& registry, Fn&& fn)
{
    for (auto [e, world, c] : registry.view<WorldTransform, BoxCollider>(entt::exclude<Disabled>).each())
        fn(e, worldShape(c, world.matrix), c.isTrigger);
    for (auto [e, world, c] : registry.view<WorldTransform, SphereCollider>(entt::exclude<Disabled>).each())
        fn(e, worldShape(c, world.matrix), c.isTrigger);
    for (auto [e, world, c] : registry.view<WorldTransform, CapsuleCollider>(entt::exclude<Disabled>).each())
        fn(e, worldShape(c, world.matrix), c.isTrigger);
}

bool accepts(const entt::registry& registry, entt::entity e, bool isTrigger, std::uint32_t layerMask,
             Triggers triggers)
{
    if (isTrigger && triggers == Triggers::Ignore)
        return false;
    return layerMask == AllLayers || (layerMask & layerBit(layerOf(registry, e))) != 0;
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

bool overlaps(const WorldShape& a, const WorldShape& b)
{
    if (!boundsOverlap(a, b))
        return false;
    if (a.kind == ShapeKind::Sphere && b.kind == ShapeKind::Sphere) {
        const glm::vec3 d = a.center - b.center;
        const float r = a.radius + b.radius;
        return glm::dot(d, d) <= r * r;
    }

    const auto minkowski = [&](const glm::vec3& d) { return support(a, d) - support(b, -d); };
    glm::vec3 d = b.center - a.center;
    if (glm::dot(d, d) < Epsilon)
        return true;  // every shape contains its center
    Simplex s;
    s.p[0] = minkowski(d);
    s.n = 1;
    d = -s.p[0];
    for (int i = 0; i < 32; ++i) {
        if (glm::dot(d, d) < Epsilon)
            return true;  // the origin is on the simplex: touching
        const glm::vec3 p = minkowski(d);
        if (glm::dot(p, d) < 0.0f)
            return false;
        s.p[3] = s.p[2];
        s.p[2] = s.p[1];
        s.p[1] = s.p[0];
        s.p[0] = p;
        ++s.n;
        if (nextSimplex(s, d))
            return true;
    }
    return true;  // only degenerate, touching cases get here
}

float raycast(const WorldShape& shape, const glm::vec3& origin, const glm::vec3& direction, glm::vec3* normal)
{
    switch (shape.kind) {
    case ShapeKind::Sphere: {
        const float t = raySphere(shape.center, shape.radius, origin, direction);
        if (t >= 0.0f && normal)
            *normal = safeNormalize(origin + direction * t - shape.center);
        return t;
    }
    case ShapeKind::Capsule:
        return rayCapsule(shape, origin, direction, normal);
    case ShapeKind::Box:
        break;
    }
    return rayBox(shape, origin, direction, normal);
}

std::vector<RaycastHit> raycastAll(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction,
                                   float maxDistance, std::uint32_t layerMask, Triggers triggers)
{
    std::vector<RaycastHit> hits;
    const float len2 = glm::dot(direction, direction);
    if (len2 < Epsilon || !(maxDistance >= 0.0f))
        return hits;
    const glm::vec3 dir = direction / std::sqrt(len2);
    const entt::registry& registry = scene.registry();
    forEachShape(registry, [&](entt::entity e, const WorldShape& shape, bool isTrigger) {
        if (!accepts(registry, e, isTrigger, layerMask, triggers))
            return;
        glm::vec3 normal;
        const float t = raycast(shape, origin, dir, &normal);
        if (t >= 0.0f && t <= maxDistance)
            hits.push_back({e, origin + dir * t, normal, t});
    });
    std::sort(hits.begin(), hits.end(), [](const RaycastHit& a, const RaycastHit& b) { return a.distance < b.distance; });
    return hits;
}

bool raycast(const Scene& scene, const glm::vec3& origin, const glm::vec3& direction, RaycastHit& hit,
             float maxDistance, std::uint32_t layerMask, Triggers triggers)
{
    const float len2 = glm::dot(direction, direction);
    if (len2 < Epsilon || !(maxDistance >= 0.0f))
        return false;
    const glm::vec3 dir = direction / std::sqrt(len2);
    const entt::registry& registry = scene.registry();
    bool found = false;
    forEachShape(registry, [&](entt::entity e, const WorldShape& shape, bool isTrigger) {
        if (!accepts(registry, e, isTrigger, layerMask, triggers))
            return;
        glm::vec3 normal;
        const float t = raycast(shape, origin, dir, &normal);
        if (t >= 0.0f && t <= maxDistance && (!found || t < hit.distance)) {
            hit = {e, origin + dir * t, normal, t};
            found = true;
        }
    });
    return found;
}

std::vector<entt::entity> overlapSphere(const Scene& scene, const glm::vec3& center, float radius,
                                        std::uint32_t layerMask, Triggers triggers)
{
    WorldShape probe;
    probe.kind = ShapeKind::Sphere;
    probe.center = center;
    probe.radius = std::abs(radius);
    std::vector<entt::entity> found;
    const entt::registry& registry = scene.registry();
    forEachShape(registry, [&](entt::entity e, const WorldShape& shape, bool isTrigger) {
        if (accepts(registry, e, isTrigger, layerMask, triggers) && overlaps(probe, shape))
            found.push_back(e);
    });
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return found;
}
}  // namespace physics

const std::vector<TriggerEvent>& PhysicsWorld::step(const Scene& scene)
{
    struct Body
    {
        entt::entity entity;
        physics::WorldShape shape;
        bool isTrigger;
    };
    std::vector<Body> bodies;
    const entt::registry& registry = scene.registry();
    physics::forEachShape(registry, [&](entt::entity e, const physics::WorldShape& shape, bool isTrigger) {
        bodies.push_back({e, shape, isTrigger});
    });

    using Pair = std::pair<entt::entity, entt::entity>;
    std::vector<Pair> current;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        if (!bodies[i].isTrigger)
            continue;
        for (std::size_t j = 0; j < bodies.size(); ++j) {
            if (bodies[j].entity == bodies[i].entity || (bodies[j].isTrigger && j < i))
                continue;
            if (physics::overlaps(bodies[i].shape, bodies[j].shape))
                current.push_back(std::minmax(bodies[i].entity, bodies[j].entity));
        }
    }
    std::sort(current.begin(), current.end());
    current.erase(std::unique(current.begin(), current.end()), current.end());

    m_events.clear();
    const auto emit = [&](const Pair& pair, TriggerPhase phase) {
        if (registry.valid(pair.first))
            m_events.push_back({pair.first, pair.second, phase});
        if (registry.valid(pair.second))
            m_events.push_back({pair.second, pair.first, phase});
    };
    auto now = current.begin();
    auto before = m_overlaps.begin();
    while (now != current.end() || before != m_overlaps.end()) {
        if (before == m_overlaps.end() || (now != current.end() && *now < *before)) {
            emit(*now++, TriggerPhase::Enter);
        } else if (now == current.end() || *before < *now) {
            emit(*before++, TriggerPhase::Exit);
        } else {
            emit(*now++, TriggerPhase::Stay);
            ++before;
        }
    }
    m_overlaps = std::move(current);
    return m_events;
}

void PhysicsWorld::reset()
{
    m_overlaps.clear();
    m_events.clear();
}
