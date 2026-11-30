#pragma once

#include <Potato/Script.h>

// Example script: on an object with a Rigidbody (or a static collider a Rigidbody hits),
// logs what it hits and how hard. Kick gives it an impulse when Play starts.
struct CollisionLogger
{
    float minSpeed = 0.5f;  // impacts slower than this aren't logged
    Math::Vec3 kick{0.0f};  // impulse at start, N*s

    void onStart(ScriptContext& ctx);
    void onCollisionEnter(ScriptContext& ctx, const Collision& collision);
    void onCollisionExit(ScriptContext& ctx, const Collision& collision);

    static void fields(ComponentInfo& info);
};
