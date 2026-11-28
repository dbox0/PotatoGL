#include "Gameplay.h"

#include "Components.h"
#include "Systems.h"
#include "scripts/Rotator.h"

#include <string>

// Used when there's no saved scene yet; save it from the editor to start editing it
void Gameplay::buildDefaultScene(const potato::GameContext& context)
{
    Scene& scene = context.scene;
    entt::registry& registry = scene.registry();
    const std::string duckMesh = "assets/Duck.glb";
    const entt::entity ducks = scene.createGameObject("Ducks");

    constexpr int gridSize = 10;
    constexpr float spacing = 2.5f;
    for (int z = 0; z < gridSize; ++z) {
        for (int x = 0; x < gridSize; ++x) {
            const glm::vec3 pos((x - (gridSize - 1) * 0.5f) * spacing, 0.0f, (z - (gridSize - 1) * 0.5f) * spacing);
            const float yaw = glm::radians(static_cast<float>((x * 37 + z * 61) % 360));
            const entt::entity e = scene.createGameObject("Duck " + std::to_string(z * gridSize + x), ducks);
            Transform& transform = registry.get<Transform>(e);
            transform.setPos(pos);
            transform.rotate(yaw, glm::vec3(0.0f, 1.0f, 0.0f));
            registry.emplace<MeshRenderer>(e).mesh = duckMesh;
            registry.emplace<Spin>(e, 0.5f + static_cast<float>((x * 13 + z * 7) % 16) * 0.1f);

            if (x == 0 && z == 0) {
                const entt::entity duckling = scene.createGameObject("Duckling", e);
                registry.get<Transform>(duckling).setPos({0.0f, 1.5f, 0.0f});
                registry.get<Transform>(duckling).setScale(glm::vec3(0.5f));
                registry.emplace<MeshRenderer>(duckling).mesh = duckMesh;
                registry.emplace<Rotator>(duckling, glm::vec3(1.0f, 0.0f, 0.0f), 180.0f);
            }
        }
    }

    const entt::entity mainCamera = scene.createGameObject("Main Camera");
    registry.get<Transform>(mainCamera).setPos({0.0f, 12.0f, 22.0f});
    registry.get<Transform>(mainCamera).lookAt({0.0f, 0.0f, 0.0f});
    registry.emplace<CameraComponent>(mainCamera);
}

bool Gameplay::init(const potato::GameContext& context)
{
    registerGameComponents(context.components);
    return true;
}

// Runs before the scripts' onFixedUpdate; the engine destroys Dead entities after both
void Gameplay::fixedUpdate(const potato::GameContext& context, float dt)
{
    entt::registry& registry = context.scene.registry();
    movementSystem(registry, dt);
    spinSystem(registry, dt);
    lifetimeSystem(registry, dt);
}
