#pragma once

struct AnimationEvent;
struct ComponentInfo;
struct ScriptContext;

// Drives an Animator Controller like a third-person character (see
// assets/Characters/New Animator.animgraph): sets its Speed parameter and Jump trigger and
// turns the object to face where it goes. Clip events ("Footstep" ...) are printed.
//
// Input: the Move, Sprint and Jump actions of a PlayerInput (on this object, a parent, or
// anywhere in the scene) when it has them, else the arrow keys, Shift and Space. E waves and
// Q toggles dancing, for controllers with Wave and Dance parameters.
//
// Speeds are in the model's own units: the object's scale applies to the movement, not to
// the Speed parameter, so a scaled-down robot walks slower but its blend tree thresholds
// still match. With a CharacterController the object moves through ctx.move (collisions,
// gravity, a real jump); without one its Transform slides on its current height.
struct CharacterAnimation
{
    float walkSpeed = 1.5f;
    float runSpeed = 4.5f;
    float acceleration = 8.0f;   // m/s per second towards the wanted speed
    float turnSpeed = 720.0f;    // degrees per second
    bool moveTransform = true;   // off when the Animator moves it with root motion
    float jumpHeight = 2.0f;     // model units; with a CharacterController
    float gravity = 9.81f;       // model units / s^2; with a CharacterController

    float speed = 0.0f;
    float verticalSpeed = 0.0f;
    bool dancing = false;
    bool wasJump = false;
    bool wasWave = false;
    bool wasDance = false;

    void onStart(ScriptContext& ctx);
    void onUpdate(ScriptContext& ctx, float dt);
    void onAnimationEvent(ScriptContext& ctx, const AnimationEvent& event);
    static void fields(ComponentInfo& info);
};
