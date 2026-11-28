#include "Rotator.h"

#include <Potato/Script.h>

REGISTER_SCRIPT(Rotator);

void Rotator::fields(ComponentInfo& info)
{
    info.field<&Rotator::axis>("axis", 0.01f).field<&Rotator::degreesPerSec>("degreesPerSec", "Degrees/sec", 1.0f);
}

void Rotator::onUpdate(ScriptContext& ctx, float dt)
{
    if (glm::dot(axis, axis) < 1e-8f)
        return;
    ctx.transform().rotate(glm::radians(degreesPerSec) * dt, axis);
}
