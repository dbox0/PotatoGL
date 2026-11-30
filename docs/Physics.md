 # Physics

Colliders, Rigidbodies, queries, triggers and collisions, on
[Jolt Physics](https://github.com/jrouwe/JoltPhysics) 5.7. Jolt stays behind
`engine/physics/Physics.h`: games and the editor never include it.

## Colliders

| Component | Fields | Notes |
| --- | --- | --- |
| `BoxCollider` | `center`, `size`, `isTrigger` | `size` is the full extent |
| `SphereCollider` | `center`, `radius`, `isTrigger` | Radius scales by the largest axis |
| `CapsuleCollider` | `center`, `radius`, `height`, `isTrigger` | Along local Y; `height` includes both caps |

Colliders are in the object's local space and follow its world transform, scale included.
An object can have one of each. Add them from **Add Component**; the Scene view draws the
selected object's colliders in green (triggers fainter).

Fitted colliders come for free:

- **Create** > Cube, Sphere, Capsule, Cylinder, Plane, Quad adds a collider that matches
  the mesh: a box for the cube, plane (10 x 0 x 10) and quad (1 x 1 x 0), a sphere for the
  sphere, a capsule for the capsule and cylinder.
- Adding a collider to an object with a `MeshRenderer` sizes it to the mesh's bounds.
- Scaling the object scales its collider; the fields stay in local units.

Jolt can't take zero sizes: a box is at least 1 cm thick (the Plane's collider is a 1 cm
slab centred on the plane), radii at least 1 mm, and a capsule no taller than its two caps
is a sphere.

Without a `Rigidbody` on the object or an ancestor, colliders are **static**: solid for
Rigidbodies, hit by queries, and they still follow their Transform when something moves
it. Moving a static collider every frame works, but nothing riding on it is carried along;
give it a kinematic Rigidbody for that.

Every object has a `Layer` (`index`, 0-31, default 0 "Default"), picked next to its name in
the inspector, for query masks and the layer collision matrix. Layer names are the
project's (**Edit > Tags & Layers...**); `projectTagsAndLayers().layerIndex("Enemies")`
looks one up, `GameObject::setLayer` moves an object.

## Rigidbody

| Field | Default | |
| --- | --- | --- |
| `mass` | 1 | kg |
| `linearDamping`, `angularDamping` | 0.05 | Velocity lost per second |
| `useGravity` | on | |
| `isKinematic` | off | Moved by its Transform, pushes dynamic bodies, isn't pushed |
| `interpolate` | on | Rendered between the last two steps: smooth, one step behind |
| `collisionDetection` | Discrete | Continuous sweeps between steps, for fast small objects |
| `freezePositionX/Y/Z`, `freezeRotationX/Y/Z` | off | World axes. All six frozen = kinematic |

A Rigidbody's body is made of the solid colliders on its object **and on its descendants**
that have no Rigidbody of their own, like Unity's compound colliders. A Rigidbody without
any solid collider has no body and does nothing.

- **Dynamic** bodies are simulated each fixed step and write their pose back to the
  object's Transform. They live in world space: a moving parent doesn't carry them.
- Setting the Transform of a dynamic body (from a script or the editor) teleports it; it
  keeps its velocity.
- **Kinematic** bodies follow their Transform each fixed step and push dynamic ones with
  the velocity that move implies. Move them in `onUpdate` or `onFixedUpdate`.
- Edit mode and Pause don't simulate: every body sits where its Transform puts it.

`PhysicsMaterial` (`friction` 0.6, `bounciness` 0) sets the surface of the body the object
owns: its static colliders' body, or its Rigidbody's. Two bodies use the geometric mean of
their frictions and the larger bounciness.

### From a script

```cpp
struct Rocket
{
    float thrust = 20.0f;

    void onStart(ScriptContext& ctx)
    {
        ctx.addForce({0.0f, 5.0f, 0.0f}, physics::ForceMode::Impulse);  // a kick, at once
    }
    void onFixedUpdate(ScriptContext& ctx)
    {
        ctx.addForce(ctx.transform().forward() * thrust);  // N, during this step
    }
};
```

| Call | |
| --- | --- |
| `ctx.velocity()`, `ctx.setVelocity(v)` | m/s, world space |
| `ctx.angularVelocity()`, `ctx.setAngularVelocity(v)` | rad/s, world space |
| `ctx.addForce(f, mode)` | At the center of mass |
| `ctx.addForceAtPosition(f, point, mode)` | At a world point: also spins it |
| `ctx.addTorque(t, mode)` | |
| `ctx.physics()` | The `PhysicsWorld`, for other objects: `ctx.physics().addForce(hit.rigidbody, ...)`, `isSleeping(e)`, `wakeUp(e)` |

`ForceMode` is Unity's: `Force` (N, spread over one step), `Acceleration` (m/s², ignores
mass), `Impulse` (N·s, at once), `VelocityChange` (m/s, at once, ignores mass). A `Force`
lasts one step, and a frame can run zero or several steps, so apply forces in
`onFixedUpdate`. Calls made before the body exists (the Rigidbody was added this frame)
are kept until the next fixed step. Static objects ignore them.

### Settings

Per scene, on its `PhysicsWorld` (`scene.registry().ctx().get<PhysicsWorld>()`, e.g. in
`Game::init`):

- `setGravity(v)`: (0, -9.81, 0) by default.
- `setLayerCollision(a, b, false)`: Rigidbodies on layer `a` stop colliding with colliders
  on layer `b` (and back), and triggers on one stop seeing objects on the other. All pairs
  collide by default. Queries ignore it: they take a mask.

## Character Controller

A `CharacterController` is a capsule that gameplay moves, like Unity's: it slides along
walls, climbs steps and walks slopes, but the simulation never pushes it around. It runs on
Jolt's `CharacterVirtual`. Add it from **Add Component > Physics**; the Scene view draws it
like a capsule collider.

| Field | Default | |
| --- | --- | --- |
| `center` | (0, 1, 0) | Local. The default fits a model whose pivot is at its feet |
| `radius`, `height` | 0.5, 2 | `height` includes both caps. Radius scales with the larger of X/Z, height with Y |
| `slopeLimit` | 45 | Degrees. Steeper ground can't be walked up |
| `stepOffset` | 0.3 | m. Steps up to this high are climbed; walking off a ledge this low sticks to the ground below |
| `skinWidth` | 0.02 | m kept between the capsule and what it touches |
| `pushStrength` | 100 | N it pushes dynamic Rigidbodies with; 0 doesn't push |

The capsule stays upright whatever the object's rotation, so turning the object to face
where it walks is fine.

Moving it, from a script:

```cpp
void onUpdate(ScriptContext& ctx)
{
    CharacterController& cc = ctx.get<CharacterController>();
    const glm::vec2 input = ctx.action("Move").readVector2();
    glm::vec3 move(input.x, 0.0f, -input.y);
    if (cc.isGrounded) {
        verticalSpeed = -1.0f;  // keeps it pressed onto slopes
        if (ctx.action("Jump").wasPressedThisFrame())
            verticalSpeed = 5.0f;
    }
    verticalSpeed += -9.81f * Time::deltaTime();
    ctx.move((move * speed + glm::vec3(0.0f, verticalSpeed, 0.0f)) * Time::deltaTime());
}
```

- `ctx.move(motion)`: moves by `motion` (world space, metres) **now**, applying no gravity.
  It writes the Transform at once, so the rest of the hook sees the new position. Returns
  `CollisionFlags` bits.
- `ctx.simpleMove(speed)`: walks at `speed` (m/s, `y` ignored) and falls with the scene's
  gravity while not grounded. Returns `isGrounded`. Call it once per frame.
- After a move the component holds `isGrounded` (standing on walkable ground),
  `collisionFlags` (`CollisionFlags::Sides`, `Above`, `Below`: which part of the capsule
  touched something), `velocity` (what the move really did, m/s) and `groundNormal`.
- Setting the Transform teleports it; the next move starts from there.
- Move it from `onUpdate` with `Time::deltaTime()`-scaled motion, or from `onFixedUpdate`;
  not both.
- Rigidbodies collide with it (it's a kinematic body to them), rays and `overlapSphere`
  hit it, and triggers report it to both objects' `onTriggerEnter` / `Exit`. It doesn't
  get `onCollision*` calls.
- Colliders on its own object and its children are part of it, never in its way.
- Its layer is its object's Layer: the layer collision matrix applies to what it walks
  into.

Systems and tools call `PhysicsWorld::moveCharacter(scene, entity, motion, dt)` and
`simpleMoveCharacter`.

## Queries

From a script, through `ScriptContext`:

```cpp
RaycastHit hit;
if (ctx.raycast(origin, direction, hit, 50.0f)) {
    GameObject target = ctx.gameObject(hit.entity);
    // hit.point, hit.normal, hit.distance; hit.rigidbody: the Rigidbody's object, or null
}

std::vector<RaycastHit> hits = ctx.raycastAll(origin, direction);  // nearest first
std::vector<GameObject> near = ctx.overlapSphere(center, 2.0f);   // each object once
```

Elsewhere (systems, tools), the same functions take the scene:
`physics::raycast(scene, origin, direction, hit)`.

Every query takes, after its required arguments:

- `maxDistance` (rays): default `physics::Infinity`, cut to `physics::MaxRayDistance` (100 km).
- `layerMask`: default `physics::AllLayers`. Build one with `physics::layerBit(3) | physics::layerBit(5)`.
- `triggers`: `physics::Triggers::Ignore` (default) or `physics::Triggers::Hit`.

Rules:

- `direction` needn't be unit length; `hit.distance` is in world units.
- `hit.entity` is the object whose collider was hit: a child of a Rigidbody, say.
- A ray that starts inside a collider doesn't hit it, so casting from an object's own
  center skips its own collider.
- Objects tagged `Disabled` are skipped.
- Queries see colliders where the last sync put them: at the end of the previous frame,
  or the last fixed step. An object moved earlier in the same `onUpdate` is still at its
  old place, and one created this frame isn't there yet.
- A scene without a `PhysicsWorld` (the Animation Viewer's) has no colliders.

## Triggers

A collider with `isTrigger` on reports overlaps instead of being solid. Two objects
overlap when a trigger collider of one touches any collider of the other (trigger or
not, static or not). Both objects' scripts get the hooks:

```cpp
struct Pickup
{
    int value = 10;

    void onTriggerEnter(ScriptContext& ctx, GameObject other)
    {
        if (other.name() == "Player")
            ctx.gameObject().destroy();
    }
};
```

| Hook | When |
| --- | --- |
| `onTriggerEnter(ScriptContext&, GameObject other)` | The first fixed step they overlap |
| `onTriggerStay(ScriptContext&, GameObject other)` | Each later fixed step they still overlap |
| `onTriggerExit(ScriptContext&, GameObject other)` | The first fixed step they don't: moved apart, collider removed, object disabled or destroyed |

On Exit `other` can be gone already; check it with `if (other)`. Triggers are found once
per fixed step, after the simulation, and the overlaps start over each time Play starts.
Unlike Unity no Rigidbody is needed: two static triggers meet too.
`samples/Sandbox/src/scripts/TriggerLogger.cpp` logs them.

## Collisions

When a dynamic body touches another body, the scripts on the objects owning the two bodies
(the Rigidbody's object, or the static collider's) get:

| Hook | When |
| --- | --- |
| `onCollisionEnter(ScriptContext&, const Collision&)` | The first fixed step they touch |
| `onCollisionStay(ScriptContext&, const Collision&)` | Each later fixed step they touch, while awake |
| `onCollisionExit(ScriptContext&, const Collision&)` | They stopped touching, or one was removed, disabled or destroyed |

`Collision` has `other` (a `GameObject`), and the latest contact's `point`, `normal`
(from `other` towards this object) and `relativeVelocity` (this object's minus other's, at
the point; on Enter it's the impact speed). They're zero on Exit.

Bodies that fall asleep keep touching: no Exit, and no Stay until they wake up. Editing a
collider or Rigidbody field while playing rebuilds the body: Exit, then Enter.
`samples/Sandbox/src/scripts/CollisionLogger.cpp` logs hits and can kick its object.

```cpp
void onCollisionEnter(ScriptContext& ctx, const Collision& c)
{
    if (glm::length(c.relativeVelocity) > 5.0f)
        std::printf("%s hit %s hard\n", ctx.gameObject().name().c_str(), c.other.name().c_str());
}
```

## Debug view

**Physics** on the Scene view's toolbar draws what Jolt sees: every body as a wireframe
(static grey, kinematic green, dynamic in its own color), over the scene. The arrow next to
it picks what's drawn: shapes, triggers, sleep colors (awake yellow, asleep red), bounding
boxes, centers of mass, velocities, and contact points with their normals. It works in
Edit mode too. The Debug panel's **Physics** section counts bodies, awake bodies and
touching pairs, and times the last step.

The debug renderer is compiled in with the editor only (`POTATO_BUILD_EDITOR`); player
builds leave it out and the button is greyed.

## Order in a fixed step

1. `onFixedUpdate` of the game and the scripts
2. World transforms are updated
3. Sync: bodies are added, rebuilt, removed; static and trigger bodies move to their
   Transform, kinematic ones are driven there, teleported dynamic ones jump
4. Queued forces and velocities are applied
5. Jolt simulates the step (one collision step per 1/60 s)
6. Dynamic poses go back to Transforms; world transforms are updated again
7. Collision and trigger events, then their hooks: triggers first, then collisions
8. Objects marked for destruction are destroyed

Each frame, after the world transforms are updated, a lighter sync moves static and
trigger bodies so queries between steps see them, and interpolated Rigidbodies are drawn
between their last two step poses.

## Cost

Jolt does the broad phase, so queries and triggers no longer test every collider. What's
left is the sync: each frame and each step it walks every collider to see what changed
(about 0.6 ms for 2500 colliders on a desktop CPU). A dynamic body stepping costs what Jolt
costs; 500 falling spheres add about 0.7 ms per step on 8 worker threads (the most it uses).

The world holds up to 32768 bodies; past that, new colliders are ignored with a warning.
