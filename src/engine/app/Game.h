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

// Optional gameplay module plugged into App, for components and systems. Scripts need none:
// the engine runs them, steps time and loads the startup scene. Every hook is optional.
class Game
{
public:
    virtual ~Game() = default;

    // Register components here; scripts are registered right after, then the scene loads
    virtual bool init(const GameContext&) { return true; }
    // The startup scene doesn't exist yet; save it from the editor to start editing it
    virtual void buildDefaultScene(const GameContext&) {}
    // After script onUpdate hooks
    virtual void update(const GameContext&, float) {}
    // Each fixed step (Time::fixedDeltaTime()), before script onFixedUpdate hooks
    virtual void fixedUpdate(const GameContext&, float) {}
    // After the frame's animation and script onLateUpdate hooks, before world transforms
    virtual void lateUpdate(const GameContext&, float) {}
    virtual void shutdown(const GameContext&) {}
};
