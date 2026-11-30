#include "CollisionLogger.h"

#include <cstdio>

REGISTER_SCRIPT(CollisionLogger);

void CollisionLogger::onStart(ScriptContext& ctx)
{
    if (kick != Math::Vec3(0.0f))
        ctx.addForce(kick, physics::ForceMode::Impulse);  // kept until the body exists
}

void CollisionLogger::onCollisionEnter(ScriptContext& ctx, const Collision& collision)
{
    const float speed = glm::length(collision.relativeVelocity);
    if (speed < minSpeed)
        return;
    std::printf("[%s] hit %s at %.1f m/s (normal %.2f %.2f %.2f)\n", ctx.gameObject().name().c_str(),
                collision.other.name().c_str(), speed, collision.normal.x, collision.normal.y, collision.normal.z);
}

void CollisionLogger::onCollisionExit(ScriptContext& ctx, const Collision& collision)
{
    std::printf("[%s] left %s\n", ctx.gameObject().name().c_str(),
                collision.other ? collision.other.name().c_str() : "(destroyed)");
}

void CollisionLogger::fields(ComponentInfo& info)
{
    info.field<&CollisionLogger::minSpeed>("minSpeed", 0.1f).field<&CollisionLogger::kick>("kick", 0.1f);
}
