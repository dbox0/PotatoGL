#pragma once

#include <entt/entity/fwd.hpp>

void movementSystem(entt::registry& registry, float dt);
void spinSystem(entt::registry& registry, float dt);
void lifetimeSystem(entt::registry& registry, float dt);
