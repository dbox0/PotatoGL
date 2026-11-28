#include "Systems.h"

#include "Components.h"

#include <Potato/Game.h>

void movementSystem(entt::registry& registry, float dt)
{
    for (auto [e, transform, velocity] : registry.view<Transform, Velocity>(entt::exclude<Disabled>).each())
        transform.translate(velocity.value * dt);
}

void spinSystem(entt::registry& registry, float dt)
{
    for (auto [e, transform, spin] : registry.view<Transform, Spin>(entt::exclude<Disabled>).each())
        transform.rotate(spin.radiansPerSec * dt, glm::vec3(0.0f, 1.0f, 0.0f));
}

void lifetimeSystem(entt::registry& registry, float dt)
{
    for (auto [e, lifetime] : registry.view<Lifetime>(entt::exclude<Dead>).each()) {
        lifetime.remaining -= dt;
        if (lifetime.remaining <= 0.0f)
            registry.emplace<Dead>(e);
    }
}
