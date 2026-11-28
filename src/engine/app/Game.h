#pragma once

class Camera;
class ComponentRegistry;
class Renderer;
class Scene;

struct GameContext
{
    Renderer& renderer;
    Scene& scene;
    Camera& camera;
    ComponentRegistry& components;
};

// Gameplay module plugged into App. The engine never depends on the implementation.
class Game
{
public:
    virtual ~Game() = default;

    virtual bool init(const GameContext& context) = 0;
    virtual void update(const GameContext& context, float dt) = 0;
    // After the frame's animation, before world transforms are computed
    virtual void lateUpdate(const GameContext&, float) {}
    virtual void shutdown(const GameContext& context) = 0;
};
