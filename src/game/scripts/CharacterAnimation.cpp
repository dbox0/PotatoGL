#include "CharacterAnimation.h"

#include "engine/anim/AnimationSystem.h"
#include "engine/script/ScriptRegistry.h"
#include "engine/script/ScriptRunner.h"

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
        .field<&CharacterAnimation::moveTransform>("moveTransform");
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
    const Input& input = ctx.input();
    glm::vec3 dir(0.0f);
    if (input.isKeyDown(SDL_SCANCODE_UP))    dir.z -= 1.0f;
    if (input.isKeyDown(SDL_SCANCODE_DOWN))  dir.z += 1.0f;
    if (input.isKeyDown(SDL_SCANCODE_LEFT))  dir.x -= 1.0f;
    if (input.isKeyDown(SDL_SCANCODE_RIGHT)) dir.x += 1.0f;
    const bool moving = glm::dot(dir, dir) > 0.0f;
    const bool run = input.isKeyDown(SDL_SCANCODE_LSHIFT) || input.isKeyDown(SDL_SCANCODE_RSHIFT);

    // Speed eases towards what the keys ask for; the blend tree follows it
    const float wanted = moving ? (run ? runSpeed : walkSpeed) : 0.0f;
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
    if (moveTransform && speed > 0.0f) {
        const glm::vec3 forward = transform.getRot() * glm::vec3(0.0f, 0.0f, 1.0f);
        transform.translate(glm::normalize(glm::vec3(forward.x, 0.0f, forward.z)) * speed * dt);
    }

    // Keys act when pressed, not while held
    const bool jump = input.isKeyDown(SDL_SCANCODE_SPACE);
    const bool wave = input.isKeyDown(SDL_SCANCODE_E);
    const bool dance = input.isKeyDown(SDL_SCANCODE_Q);
    if (jump && !wasJump)
        animator->setTrigger("Jump");
    if (wave && !wasWave)
        animator->setTrigger("Wave");
    if (dance && !wasDance) {
        dancing = !dancing;
        animator->setBool("Dance", dancing);
    }
    wasJump = jump;
    wasWave = wave;
    wasDance = dance;
}
