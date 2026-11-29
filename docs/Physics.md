# Physics

Colliders, queries and triggers. There's no simulation yet: nothing falls or collides.
The engine moves to Jolt later behind the same API.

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

`Layer` (`index`, 0-31) puts an object on a layer for query masks. Without one it's on
layer 0.

## Queries

From a script, through `ScriptContext`:

```cpp
RaycastHit hit;
if (ctx.raycast(origin, direction, hit, 50.0f)) {
    GameObject target = ctx.gameObject(hit.entity);
    // hit.point, hit.normal, hit.distance
}

std::vector<RaycastHit> hits = ctx.raycastAll(origin, direction);  // nearest first
std::vector<GameObject> near = ctx.overlapSphere(center, 2.0f);   // each object once
```

Elsewhere (systems, tools), the same functions take the scene:
`physics::raycast(scene, origin, direction, hit)`.

Every query takes, after its required arguments:

- `maxDistance` (rays): default `physics::Infinity`.
- `layerMask`: default `physics::AllLayers`. Build one with `physics::layerBit(3) | physics::layerBit(5)`.
- `triggers`: `physics::Triggers::Ignore` (default) or `physics::Triggers::Hit`.

Rules:

- `direction` needn't be unit length; `hit.distance` is in world units.
- A ray that starts inside a collider doesn't hit it, so casting from an object's own
  center skips its own collider.
- Objects tagged `Disabled` are skipped.
- Queries see colliders where `WorldTransform` last put them: at the end of the previous
  frame, or the last fixed step. An object moved earlier in the same `onUpdate` is still
  at its old place.

## Triggers

A collider with `isTrigger` on reports overlaps instead of being solid. Two objects
overlap when a trigger collider of one touches any collider of the other (trigger or
not). Both objects' scripts get the hooks:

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
per fixed step, after every `onFixedUpdate`, and the overlaps start over each time Play
starts. `samples/Sandbox/src/scripts/TriggerLogger.cpp` logs them.

## Cost

Everything is brute force for now: a ray tests every collider, and each fixed step tests
every trigger against every collider (bounds first, then GJK). That's fine for hundreds
of colliders. Jolt brings a broad phase.
