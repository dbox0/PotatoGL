// Headless checks of PhysicsWorld against a Scene, driven the way App drives it: world
// transforms, then PhysicsWorld::step per fixed step, then syncFrame per frame.
// Build with -DPOTATO_BUILD_TESTS=ON, run with ctest (or the PhysicsTests executable).
#include "engine/physics/Physics.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"

#include <cmath>
#include <cstdio>
#include <string>

static int failures = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            ++failures;                                                    \
            std::printf("FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);   \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
        }                                                                  \
    } while (0)

constexpr float Dt = 1.0f / 60.0f;

struct World
{
    Scene scene;
    PhysicsWorld* physics;
    std::vector<CollisionEvent> collisions;
    std::vector<TriggerEvent> triggers;
    World() { physics = &scene.registry().ctx().emplace<PhysicsWorld>(); }
    entt::registry& r() { return scene.registry(); }
    entt::entity object(const char* name, glm::vec3 pos, entt::entity parent = entt::null)
    {
        entt::entity e = scene.createGameObject(name, parent);
        r().get<Transform>(e).setPos(pos);
        return e;
    }
    void frame(bool playing = false)
    {
        scene.updateWorldTransforms();
        physics->syncFrame(scene, playing);
    }
    void step(int n = 1)
    {
        for (int i = 0; i < n; ++i) {
            scene.updateWorldTransforms();
            physics->step(scene, Dt);
            collisions.insert(collisions.end(), physics->collisionEvents().begin(), physics->collisionEvents().end());
            triggers.insert(triggers.end(), physics->triggerEvents().begin(), physics->triggerEvents().end());
            scene.destroyDead();
        }
        frame(true);
    }
    int count(const std::vector<CollisionEvent>& ev, entt::entity self, ContactPhase phase)
    {
        int n = 0;
        for (auto& e : ev) n += e.self == self && e.phase == phase;
        return n;
    }
    int countT(entt::entity self, ContactPhase phase)
    {
        int n = 0;
        for (auto& e : triggers) n += e.self == self && e.phase == phase;
        return n;
    }
    glm::vec3 pos(entt::entity e) { return r().get<Transform>(e).getPos(); }
};

static entt::entity floorBox(World& w)
{
    entt::entity f = w.object("Floor", {0, -0.5f, 0});
    w.r().emplace<BoxCollider>(f).size = {20, 1, 20};
    return f;
}

static void queries()
{
    World w;
    entt::entity box = w.object("Box", {0, 0, -5});
    w.r().emplace<BoxCollider>(box);
    entt::entity trig = w.object("Trig", {0, 0, -3});
    w.r().emplace<SphereCollider>(trig).isTrigger = true;
    entt::entity far = w.object("Far", {0, 0, -10});
    w.r().emplace<CapsuleCollider>(far);
    w.r().get<Layer>(far).index = 3;
    w.frame();

    RaycastHit hit;
    CHECK(physics::raycast(w.scene, {0, 0, 0}, {0, 0, -2}, hit), "ray should hit");
    CHECK(hit.entity == box, "nearest solid is box, got %u", (unsigned)entt::to_integral(hit.entity));
    CHECK(std::abs(hit.distance - 4.5f) < 1e-3f, "distance %f", hit.distance);
    CHECK(glm::length(hit.normal - glm::vec3(0, 0, 1)) < 1e-3f, "normal %f %f %f", hit.normal.x, hit.normal.y, hit.normal.z);
    CHECK(hit.rigidbody == entt::null, "static has no rigidbody");
    CHECK(physics::raycast(w.scene, {0, 0, 0}, {0, 0, -1}, hit, physics::Infinity, physics::AllLayers, physics::Triggers::Hit) && hit.entity == trig,
          "trigger hit when asked");
    CHECK(std::abs(hit.distance - 2.5f) < 1e-3f, "trigger distance %f", hit.distance);
    CHECK(!physics::raycast(w.scene, {0, 0, 0}, {0, 0, -1}, hit, 4.0f), "max distance");
    // Start inside the box: passes through it, hits the capsule
    CHECK(physics::raycast(w.scene, {0, 0, -5}, {0, 0, -1}, hit) && hit.entity == far, "inside start skips own box");
    auto all = physics::raycastAll(w.scene, {0, 0, 0}, {0, 0, -1}, physics::Infinity, physics::AllLayers, physics::Triggers::Hit);
    CHECK(all.size() == 3 && all[0].entity == trig && all[1].entity == box && all[2].entity == far, "raycastAll order, n=%zu", all.size());
    CHECK(!physics::raycast(w.scene, {0, 0, -7}, {0, 0, -1}, hit, physics::Infinity, physics::layerBit(0)), "layer mask excludes layer 3");
    CHECK(physics::raycast(w.scene, {0, 0, -7}, {0, 0, -1}, hit, physics::Infinity, physics::layerBit(3)) && hit.entity == far, "layer 3");
    auto near = physics::overlapSphere(w.scene, {0, 0, -4}, 1.2f);
    CHECK(near.size() == 1 && near[0] == box, "overlap sphere ignores trigger, n=%zu", near.size());
    near = physics::overlapSphere(w.scene, {0, 0, -4}, 1.2f, physics::AllLayers, physics::Triggers::Hit);
    CHECK(near.size() == 2, "overlap sphere with triggers, n=%zu", near.size());

    // Moving a static collider between steps: frame sync follows it
    w.r().get<Transform>(box).setPos({0, 0, -2});
    w.frame();
    CHECK(physics::raycast(w.scene, {0, 0, 0}, {0, 0, -1}, hit) && std::abs(hit.distance - 1.5f) < 1e-3f, "moved box, d=%f", hit.distance);
    // Disabled removes it
    w.r().emplace<Disabled>(box);
    CHECK(!physics::raycast(w.scene, {0, 0, 0}, {0, 0, -1}, hit, 5.0f), "disabled is skipped before sync");
    w.frame();
    CHECK(w.physics->stats().bodies == 2, "disabled body removed, bodies=%zu", w.physics->stats().bodies);
    // Scaled sphere: radius by largest axis
    w.r().remove<Disabled>(box);
    w.r().get<Transform>(box).setScale({1, 4, 1});
    w.frame();
    CHECK(physics::raycast(w.scene, {0, 3, -2}, {0, -1, 0}, hit) && std::abs(hit.distance - 1.0f) < 1e-3f, "scaled box top, d=%f", hit.distance);
    // Destroyed entity: no hit even before the sync
    w.scene.destroyRecursive(box);
    CHECK(!physics::raycast(w.scene, {0, 0, 0}, {0, 0, -1}, hit, 5.0f), "destroyed skipped");
}

static void falling()
{
    World w;
    entt::entity f = floorBox(w);
    entt::entity ball = w.object("Ball", {0, 5, 0});
    w.r().emplace<SphereCollider>(ball);
    w.r().emplace<Rigidbody>(ball);
    w.frame();
    w.physics->reset();
    w.step(180);
    glm::vec3 p = w.pos(ball);
    CHECK(std::abs(p.y - 0.5f) < 0.05f, "ball rests on floor at %f", p.y);
    CHECK(w.count(w.collisions, ball, ContactPhase::Enter) == 1, "one enter, got %d", w.count(w.collisions, ball, ContactPhase::Enter));
    CHECK(w.count(w.collisions, f, ContactPhase::Enter) == 1, "floor enter");
    CHECK(w.count(w.collisions, ball, ContactPhase::Exit) == 0, "no exit while resting");
    bool normalUp = false;
    for (auto& e : w.collisions)
        if (e.self == ball && e.phase == ContactPhase::Enter) normalUp = e.normal.y > 0.9f && e.relativeVelocity.y < -1.0f;
    CHECK(normalUp, "enter normal points up from floor, relative velocity downward");
    // Let it fall asleep, no exit
    w.step(300);
    CHECK(w.physics->isSleeping(ball), "ball asleep");
    CHECK(w.count(w.collisions, ball, ContactPhase::Exit) == 0, "no exit when sleeping");
    // Impulse up: wakes, leaves, exit
    w.collisions.clear();
    w.physics->addForce(ball, {0, 8, 0}, physics::ForceMode::Impulse);
    w.step(20);
    CHECK(w.pos(ball).y > 1.0f, "jumped to %f", w.pos(ball).y);
    CHECK(w.count(w.collisions, ball, ContactPhase::Exit) == 1, "exit after jump, got %d", w.count(w.collisions, ball, ContactPhase::Exit));
    // Lands again, then the floor is destroyed: exit
    w.step(200);
    w.collisions.clear();
    w.scene.destroyRecursive(f);
    w.step(1);
    CHECK(w.count(w.collisions, ball, ContactPhase::Exit) == 1, "exit on destroy, got %d", w.count(w.collisions, ball, ContactPhase::Exit));
    w.step(30);
    CHECK(w.pos(ball).y < 0.0f, "falls once floor is gone (woken), y=%f", w.pos(ball).y);
}

static void teleportAndVelocity()
{
    World w;
    entt::entity ball = w.object("Ball", {0, 0, 0});
    w.r().emplace<SphereCollider>(ball);
    Rigidbody& rb = w.r().emplace<Rigidbody>(ball);
    rb.useGravity = false;
    rb.linearDamping = 0.0f;
    // Body doesn't exist yet: queued
    w.physics->setVelocity(ball, {1, 0, 0});
    w.step(60);
    CHECK(std::abs(w.pos(ball).x - 1.0f) < 0.05f, "queued velocity moved it to %f", w.pos(ball).x);
    // Teleport keeps velocity
    w.r().get<Transform>(ball).setPos({10, 0, 0});
    w.step(60);
    CHECK(std::abs(w.pos(ball).x - 11.0f) < 0.05f, "teleport + velocity: %f", w.pos(ball).x);
    // Collider edit rebuilds the body; velocity carries over
    w.r().get<SphereCollider>(ball).radius = 1.0f;
    w.step(60);
    CHECK(std::abs(w.pos(ball).x - 12.0f) < 0.05f, "rebuild keeps velocity: %f", w.pos(ball).x);
    CHECK(glm::length(w.physics->velocity(ball) - glm::vec3(1, 0, 0)) < 0.05f, "velocity read back");
    // Interpolation: halfway between steps
    w.r().get<Rigidbody>(ball).interpolate = true;
    w.step(1);
    w.scene.updateWorldTransforms();
    const float before = w.r().get<WorldTransform>(ball).matrix[3].x;
    w.physics->interpolate(w.scene, 0.5f);
    const float mid = w.r().get<WorldTransform>(ball).matrix[3].x;
    CHECK(std::abs((before - mid) - 0.5f / 60.0f) < 1e-4f, "interpolated half a step back: %f -> %f", before, mid);
}

static void childrenAndKinematic()
{
    World w;
    floorBox(w);
    entt::entity body = w.object("Body", {0, 3, 0});
    w.r().emplace<Rigidbody>(body).mass = 2.0f;
    entt::entity left = w.object("Left", {-1, 0, 0}, body);
    w.r().emplace<BoxCollider>(left);
    entt::entity right = w.object("Right", {1, 0, 0}, body);
    w.r().emplace<BoxCollider>(right);
    w.frame();
    RaycastHit hit;
    CHECK(physics::raycast(w.scene, {1, 10, 0}, {0, -1, 0}, hit) && hit.entity == right && hit.rigidbody == body,
          "compound child hit: entity=%u rb=%u", (unsigned)entt::to_integral(hit.entity), (unsigned)entt::to_integral(hit.rigidbody));
    CHECK(w.physics->stats().bodies == 2, "one compound + floor, bodies=%zu", w.physics->stats().bodies);
    w.physics->reset();
    w.step(180);
    CHECK(std::abs(w.pos(body).y - 0.5f) < 0.05f, "compound rests at %f", w.pos(body).y);
    w.scene.updateWorldTransforms();
    CHECK(std::abs(w.r().get<WorldTransform>(right).matrix[3].x - 1.0f) < 0.05f, "child follows");

    // Kinematic pusher sweeps the compound
    entt::entity pusher = w.object("Pusher", {-4, 0.5f, 0});
    w.r().emplace<BoxCollider>(pusher);
    w.r().emplace<Rigidbody>(pusher).isKinematic = true;
    for (int i = 0; i < 120; ++i) {
        w.r().get<Transform>(pusher).translate({2.0f * Dt, 0, 0});
        w.step(1);
    }
    CHECK(w.pos(body).x > 1.0f, "kinematic pushed the body to x=%f", w.pos(body).x);
    CHECK(std::abs(w.pos(pusher).x - 0.0f) < 1e-3f, "kinematic follows its transform: %f", w.pos(pusher).x);
}

static void triggersAndLayers()
{
    World w;
    entt::entity zone = w.object("Zone", {0, 2, 0});
    w.r().emplace<BoxCollider>(zone, BoxCollider{glm::vec3(0), glm::vec3(4, 1, 4), true});
    entt::entity wall = w.object("Wall", {1.5f, 2, 0});  // static, overlapping the static trigger
    w.r().emplace<BoxCollider>(wall);
    entt::entity ball = w.object("Ball", {0, 5, 0});
    w.r().emplace<SphereCollider>(ball);
    w.r().emplace<Rigidbody>(ball);
    w.frame();
    w.physics->reset();
    w.step(1);
    CHECK(w.countT(zone, ContactPhase::Enter) == 1 && w.countT(wall, ContactPhase::Enter) == 1, "static trigger meets static wall");
    w.step(90);
    CHECK(w.countT(ball, ContactPhase::Enter) == 1, "ball entered zone");
    CHECK(w.countT(ball, ContactPhase::Exit) == 1, "ball left zone (no floor), exits=%d", w.countT(ball, ContactPhase::Exit));

    // Layer matrix: ball on layer 1 ignores floor on layer 2
    World v;
    entt::entity f = floorBox(v);
    v.r().get<Layer>(f).index = 2;
    entt::entity b = v.object("Ball", {0, 2, 0});
    v.r().emplace<SphereCollider>(b);
    v.r().emplace<Rigidbody>(b);
    v.r().get<Layer>(b).index = 1;
    v.physics->setLayerCollision(1, 2, false);
    CHECK(!v.physics->layersCollide(2, 1), "symmetric");
    v.frame();
    v.step(120);
    CHECK(v.pos(b).y < -2.0f, "fell through ignored layer, y=%f", v.pos(b).y);
}

static void debugDraw()
{
    World w;
    floorBox(w);
    entt::entity ball = w.object("Ball", {0, 0.5f, 0});
    w.r().emplace<SphereCollider>(ball);
    w.r().emplace<Rigidbody>(ball);
    w.frame();
    w.step(5);
    std::vector<PhysicsDebugLine> lines;
    PhysicsDebugSettings s;
    s.contacts = true;
    s.boundingBoxes = true;
    w.physics->debugDraw(s, {0, 5, 10}, lines);
    CHECK(PhysicsWorld::debugDrawAvailable(), "debug renderer compiled in");
    CHECK(lines.size() > 50, "lines=%zu", lines.size());
}

static void editMode()
{
    World w;
    entt::entity ball = w.object("Ball", {0, 5, 0});
    w.r().emplace<SphereCollider>(ball);
    w.r().emplace<Rigidbody>(ball);
    w.frame(false);
    w.r().get<Transform>(ball).setPos({3, 5, 0});
    w.frame(false);
    RaycastHit hit;
    CHECK(physics::raycast(w.scene, {3, 10, 0}, {0, -1, 0}, hit) && hit.entity == ball, "edit mode moves rigidbodies");
    // Parent moved in edit mode: child rigidbody follows (world compare)
    entt::entity parent = w.object("Parent", {0, 0, 0});
    w.scene.setParent(ball, parent);
    w.r().get<Transform>(parent).setPos({0, 0, 4});
    w.frame(false);
    CHECK(physics::raycast(w.scene, {3, 10, 4}, {0, -1, 0}, hit) && hit.entity == ball, "edit mode follows parent");
}

static void moreRigidbody()
{
    // Bounciness
    World w;
    entt::entity f = floorBox(w);
    w.r().emplace<PhysicsMaterial>(f, PhysicsMaterial{0.6f, 1.0f});
    entt::entity ball = w.object("Ball", {0, 3, 0});
    w.r().emplace<SphereCollider>(ball);
    w.r().emplace<Rigidbody>(ball);
    w.r().emplace<PhysicsMaterial>(ball, PhysicsMaterial{0.6f, 0.9f});
    w.frame();
    float peak = 0.0f;
    bool landed = false;
    for (int i = 0; i < 120; ++i) {
        w.step(1);
        if (w.pos(ball).y < 0.6f) landed = true;
        if (landed) peak = std::max(peak, w.pos(ball).y);
    }
    CHECK(peak > 1.5f, "bounced to %f", peak);

    // Frozen X: a sideways impulse doesn't move it
    World v;
    entt::entity b = v.object("B", {0, 0, 0});
    v.r().emplace<BoxCollider>(b);
    Rigidbody& rb = v.r().emplace<Rigidbody>(b);
    rb.useGravity = false;
    rb.freezePositionX = true;
    v.frame();
    v.physics->addForce(b, {5, 5, 0}, physics::ForceMode::VelocityChange);
    v.step(30);
    CHECK(std::abs(v.pos(b).x) < 1e-4f && v.pos(b).y > 1.0f, "frozen x: %f %f", v.pos(b).x, v.pos(b).y);

    // Trigger child of a Rigidbody follows it within the step
    entt::entity sensor = v.object("Sensor", {0, 0, 0}, b);
    v.r().emplace<SphereCollider>(sensor).isTrigger = true;
    entt::entity marker = v.object("Marker", {0, 5, 0});
    v.r().emplace<BoxCollider>(marker, BoxCollider{glm::vec3(0), glm::vec3(0.2f), false});
    v.step(1);
    v.triggers.clear();
    for (int i = 0; i < 200 && v.countT(sensor, ContactPhase::Enter) == 0; ++i) {
        v.physics->setVelocity(b, {0, 1, 0});
        v.step(1);
    }
    CHECK(v.countT(sensor, ContactPhase::Enter) == 1, "sensor on moving body met the marker");

    // Removing the Rigidbody leaves a static body in place
    v.r().remove<Rigidbody>(b);
    v.frame();
    const glm::vec3 at = v.pos(b);
    v.step(30);
    CHECK(glm::length(v.pos(b) - at) < 1e-5f, "static after removal");
    CHECK(!v.physics->isSleeping(b) && v.physics->velocity(b) == glm::vec3(0.0f), "no rigidbody api on static");
}

static void characterController()
{
    World w;
    floorBox(w);
    entt::entity wall = w.object("Wall", {3, 1, 0});
    w.r().emplace<BoxCollider>(wall).size = {1, 2, 10};  // x 2.5..3.5
    entt::entity step = w.object("Step", {0, 0.1f, 3});
    w.r().emplace<BoxCollider>(step).size = {2, 0.2f, 2};  // top at 0.2, z 2..4
    entt::entity tall = w.object("Tall", {-3, 0.5f, 0});
    w.r().emplace<BoxCollider>(tall).size = {1, 1, 10};  // x -3.5..-2.5, 1 m high
    entt::entity c = w.object("Player", {0, 2, 0});
    w.r().emplace<CharacterController>(c);  // radius 0.5, height 2, centre (0, 1, 0): feet at the pivot
    w.frame();
    const CharacterController& cc = w.r().get<CharacterController>(c);
    const auto walk = [&](glm::vec3 speed, int frames) {
        std::uint8_t flags = 0;
        for (int i = 0; i < frames; ++i) {
            w.physics->simpleMoveCharacter(w.scene, c, speed, Dt);
            flags |= cc.collisionFlags;
            w.frame(true);
        }
        return flags;
    };

    std::uint8_t flags = walk({0, 0, 0}, 90);
    CHECK(cc.isGrounded, "lands on the floor");
    CHECK((flags & CollisionFlags::Below) != 0, "Below while landing");
    CHECK(std::abs(w.pos(c).y) < 0.06f, "stands on the floor, y %f", w.pos(c).y);

    flags = walk({3, 0, 0}, 90);
    CHECK((flags & CollisionFlags::Sides) != 0, "Sides against the wall");
    CHECK(w.pos(c).x > 1.8f && w.pos(c).x < 2.05f, "stops at the wall, x %f", w.pos(c).x);
    CHECK(cc.isGrounded && std::abs(w.pos(c).y) < 0.06f, "still on the floor, y %f", w.pos(c).y);

    w.r().get<Transform>(c).setPos({0, 0, 0});  // teleport
    walk({0, 0, 2}, 90);
    CHECK(w.pos(c).z > 2.5f && w.pos(c).y > 0.15f, "climbs the 0.2 m step: y %f z %f", w.pos(c).y, w.pos(c).z);

    w.r().get<Transform>(c).setPos({0, 0, 0});
    walk({-3, 0, 0}, 90);
    CHECK(w.pos(c).x > -2.1f && w.pos(c).y < 0.1f, "doesn't climb 1 m: x %f y %f", w.pos(c).x, w.pos(c).y);

    RaycastHit hit;
    const glm::vec3 at = w.pos(c);
    CHECK(physics::raycast(w.scene, at + glm::vec3(0, 5, 0), {0, -1, 0}, hit) && hit.entity == c,
          "rays hit the character");
    CHECK(std::abs(hit.point.y - (at.y + 2.0f)) < 0.05f, "at its top, %f", hit.point.y);

    entt::entity box = w.object("Box", at + glm::vec3(0, 4, 0));
    w.r().emplace<BoxCollider>(box).size = {0.5f, 0.5f, 0.5f};
    w.r().emplace<Rigidbody>(box);
    w.step(120);
    CHECK(w.pos(box).y > at.y + 2.1f, "a dropped box rests on the character, y %f", w.pos(box).y);

    // A collider on the character's own object is part of it, not in its way
    w.r().emplace<SphereCollider>(c).isTrigger = false;
    w.r().get<Transform>(c).setPos({0, 0, -2});
    w.frame(true);
    walk({0, 0, -1}, 30);
    CHECK(w.pos(c).z < -2.3f, "own collider doesn't block, z %f", w.pos(c).z);
    w.r().remove<SphereCollider>(c);

    w.r().remove<CharacterController>(c);
    w.frame(true);
    CHECK(!physics::raycast(w.scene, w.pos(c) + glm::vec3(0, 5, 0), {0, -1, 0}, hit) || hit.entity != c,
          "removed with its controller");
    CHECK(w.physics->moveCharacter(w.scene, c, {1, 0, 0}, Dt) == CollisionFlags::None, "no controller: no move");
}

int main()
{
    characterController();
    moreRigidbody();
    queries();
    falling();
    teleportAndVelocity();
    childrenAndKinematic();
    triggersAndLayers();
    debugDraw();
    editMode();
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
