#include "CharacterAnimation.h"

#include <Potato/Script.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

REGISTER_SCRIPT(CharacterAnimation);

void CharacterAnimation::fields(ComponentInfo& info)
{
    info.field<&CharacterAnimation::walkSpeed>("walkSpeed", 0.05f)
        .field<&CharacterAnimation::runSpeed>("runSpeed", 0.05f)
        .field<&CharacterAnimation::acceleration>("acceleration", 0.1f)
        .field<&CharacterAnimation::turnSpeed>("turnSpeed", 1.0f)
        .field<&CharacterAnimation::moveTransform>("moveTransform")
        .field<&CharacterAnimation::jumpHeight>("jumpHeight", 0.05f)
        .field<&CharacterAnimation::gravity>("gravity", 0.1f);
}

void CharacterAnimation::onStart(ScriptContext& ctx)
{
    ctx.on<AnimationEvent, &CharacterAnimation::onAnimationEvent>();
}

void CharacterAnimation::onAnimationEvent(ScriptContext& ctx, const AnimationEvent& event)
{
    if (event.entity != ctx.self)
        return;  // another object's clip
    if (event.name == NamedEvent::hash("Footstep"))
        std::printf("[CharacterAnimation] footstep (%.2f)\n", event.value);
    else
        std::printf("[CharacterAnimation] animation event %08x\n", static_cast<unsigned>(event.name));
}

void CharacterAnimation::onUpdate(ScriptContext& ctx, float dt)
{
    Animator* animator = ctx.tryGet<Animator>();
    if (!animator)
        return;

    // Input Actions when the scene has them, else the keyboard
    const Input& input = ctx.input();
    const PlayerInput* player = ctx.playerInput();
    const bool actions = player && player->hasAction("Move");
    glm::vec3 dir(0.0f);
    bool run = false;
    bool jumpPressed = false;
    if (actions) {
        const glm::vec2 move = player->action("Move").readVector2();
        dir = glm::vec3(move.x, 0.0f, -move.y);  // up on the stick / W walks towards -Z
        run = player->hasAction("Sprint") && player->action("Sprint").isPressed();
        jumpPressed = player->hasAction("Jump") && player->action("Jump").wasPressedThisFrame();
    } else {
        if (input.isKeyDown(SDL_SCANCODE_UP))    dir.z -= 1.0f;
        if (input.isKeyDown(SDL_SCANCODE_DOWN))  dir.z += 1.0f;
        if (input.isKeyDown(SDL_SCANCODE_LEFT))  dir.x -= 1.0f;
        if (input.isKeyDown(SDL_SCANCODE_RIGHT)) dir.x += 1.0f;
        run = input.isKeyDown(SDL_SCANCODE_LSHIFT) || input.isKeyDown(SDL_SCANCODE_RSHIFT);
        const bool jump = input.isKeyDown(SDL_SCANCODE_SPACE);
        jumpPressed = jump && !wasJump;
        wasJump = jump;
    }
    const float push = std::min(glm::length(dir), 1.0f);  // a half-pushed stick walks slower
    const bool moving = push > 0.0f;

    // Speed eases towards what the input asks for; the blend tree follows it
    const float wanted = moving ? (run ? runSpeed : walkSpeed) * push : 0.0f;
    const float step = acceleration * dt;
    speed = speed < wanted ? std::min(speed + step, wanted) : std::max(speed - step, wanted);
    animator->setFloat("Speed", speed);

    Transform& transform = ctx.transform();
    if (moving) {
        dir = glm::normalize(dir);
        // Face where it goes (models look down +Z)
        const glm::quat target = glm::angleAxis(std::atan2(dir.x, dir.z), glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::quat current = transform.getRot();
        const float angle = glm::angle(glm::inverse(current) * target);
        const float maxStep = glm::radians(turnSpeed) * dt;
        transform.setRot(angle <= maxStep ? target : glm::slerp(current, target, maxStep / angle));
    }

    // Model units to world units
    const float scale = std::abs(transform.getScale().y);
    const glm::vec3 forward = transform.getRot() * glm::vec3(0.0f, 0.0f, 1.0f);
    const glm::vec3 flat = glm::normalize(glm::vec3(forward.x, 0.0f, forward.z));
    const glm::vec3 horizontal = moveTransform ? flat * speed * scale : glm::vec3(0.0f);

    // Jump: the trigger once per press, never while the jump is still playing
    CharacterController* controller = ctx.tryGet<CharacterController>();
    const bool grounded = !controller || controller->isGrounded;
    if (jumpPressed && grounded && !animator->isInState("Jump")) {
        animator->setTrigger("Jump");
        if (controller)
            verticalSpeed = std::sqrt(2.0f * gravity * std::max(jumpHeight, 0.0f)) * scale;
    }

    if (controller) {
        if (controller->isGrounded && verticalSpeed < 0.0f)
            verticalSpeed = -0.5f * scale;  // keeps it pressed onto slopes and steps down
        verticalSpeed -= gravity * scale * dt;
        ctx.move((horizontal + glm::vec3(0.0f, verticalSpeed, 0.0f)) * dt);
        if ((controller->collisionFlags & CollisionFlags::Above) != 0 && verticalSpeed > 0.0f)
            verticalSpeed = 0.0f;  // hit its head
    } else if (speed > 0.0f) {
        transform.translate(horizontal * dt);
    }

    // Keys act when pressed, not while held
    const bool wave = input.isKeyDown(SDL_SCANCODE_E);
    const bool dance = input.isKeyDown(SDL_SCANCODE_Q);
    if (wave && !wasWave)
        animator->setTrigger("Wave");
    if (dance && !wasDance) {
        dancing = !dancing;
        animator->setBool("Dance", dancing);
    }
    wasWave = wave;
    wasDance = dance;
}
