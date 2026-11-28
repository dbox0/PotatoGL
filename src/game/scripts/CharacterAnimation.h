#pragma once

struct AnimationEvent;
struct ComponentInfo;
struct ScriptContext;

// Drives an Animator Controller from the keyboard, like a third-person character (see
// assets/Characters/RobotExpressive.animgraph): arrow keys walk on the ground plane, Shift
// runs, Space jumps, E waves, Q toggles dancing. Sets the controller's Speed (m/s), Jump,
// Wave and Dance parameters and turns the object to face where it goes. Clip events
// ("Footstep" ...) are printed as they arrive.
struct CharacterAnimation
{
    float walkSpeed = 1.5f;
    float runSpeed = 4.5f;
    float acceleration = 8.0f;   // m/s per second towards the wanted speed
    float turnSpeed = 720.0f;    // degrees per second
    bool moveTransform = true;   // off when the Animator moves it with root motion

    float speed = 0.0f;
    bool dancing = false;
    bool wasJump = false;
    bool wasWave = false;
    bool wasDance = false;

    void onStart(ScriptContext& ctx);
    void onUpdate(ScriptContext& ctx, float dt);
    void onAnimationEvent(ScriptContext& ctx, const AnimationEvent& event);
    static void fields(ComponentInfo& info);
};
