#include "AnimationSystem.h"

#include "engine/anim/AnimGraphPlayer.h"
#include "engine/anim/Ik.h"
#include "engine/anim/Pose.h"
#include "engine/assets/AssetCache.h"
#include "engine/core/EventBus.h"
#include "engine/render/Renderer.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace
{
AnimationSettings g_settings;
AnimationStats g_stats;
std::uint64_t g_frame = 0;

// Derived once per skeleton; skeletons live as long as the AssetCache
struct SkeletonExtras
{
    int rootJoint = -1;
    HumanoidRig rig;
};

const SkeletonExtras& extrasFor(const SkeletonData& skeleton)
{
    static std::unordered_map<const SkeletonData*, SkeletonExtras> cache;
    auto [it, inserted] = cache.try_emplace(&skeleton);
    if (inserted) {
        it->second.rootJoint = rootMotionJoint(skeleton, {});
        it->second.rig = detectHumanoid(skeleton);
    }
    return it->second;
}

struct Context
{
    Scene& scene;
    AssetCache& assets;
    Renderer& renderer;
    float dt;
    AnimationTick tick;
    const AnimationView* view;
    EventBus* bus;  // Play mode with a bus: events go out
    std::vector<const ClipEvent*> events;
};

// Bounding sphere against the six planes of the view (Gribb / Hartmann)
bool sphereVisible(const glm::mat4& viewProj, const glm::vec3& center, float radius)
{
    const glm::mat4 m = glm::transpose(viewProj);
    const glm::vec4 planes[6] = {m[3] + m[0], m[3] - m[0], m[3] + m[1], m[3] - m[1], m[3] + m[2], m[3] - m[2]};
    for (const glm::vec4& p : planes) {
        const float len = glm::length(glm::vec3(p));
        if (len > 0.0f && (glm::dot(glm::vec3(p), center) + p.w) / len < -radius)
            return false;
    }
    return true;
}
}  // namespace

AnimationSettings& animationSettings()
{
    return g_settings;
}

const AnimationStats& animationStats()
{
    return g_stats;
}

static void restBind(SkinnedMeshRenderer& renderer)
{
    renderer.jointModel = renderer.skeleton->bindModel;
    renderer.posed = false;
}

static void resetAnimator(Animator& animator)
{
    animator.started = false;
    animator.playing = false;
    animator.time = 0.0f;
    animator.evaluated = false;
    animator.lodTime = 0.0f;
    animator.deltaPosition = glm::vec3(0.0f);
    resetGraph(animator.graph);
}

// Model-space matrix of joint's parent, from the bind pose: joints above the root of motion
// rarely animate
static Affine parentModel(const SkeletonData& skeleton, int joint)
{
    const int parent = skeleton.parents[static_cast<std::size_t>(joint)];
    return parent < 0 ? Affine{} : skeleton.bindModel[static_cast<std::size_t>(parent)];
}

static glm::mat3 linearPart(const Affine& a)
{
    return glm::mat3(glm::vec3(a.rows[0].x, a.rows[1].x, a.rows[2].x), glm::vec3(a.rows[0].y, a.rows[1].y, a.rows[2].y),
                     glm::vec3(a.rows[0].z, a.rows[1].z, a.rows[2].z));
}

// Keeps the root joint over its bind position horizontally, so the clip plays in place
static void holdRootInPlace(const SkeletonData& skeleton, Pose& pose, int root)
{
    if (root < 0 || static_cast<std::size_t>(root) >= pose.t.size())
        return;
    const glm::mat4 parent = parentModel(skeleton, root).toMat4();
    glm::vec3 model = glm::vec3(parent * glm::vec4(pose.t[static_cast<std::size_t>(root)], 1.0f));
    const glm::vec3 bind = skeleton.bindModel[static_cast<std::size_t>(root)].translation();
    model.x = bind.x;
    model.z = bind.z;
    pose.t[static_cast<std::size_t>(root)] = glm::vec3(glm::inverse(parent) * glm::vec4(model, 1.0f));
}

static void applyIk(const Animator& animator, const SkeletonData& skeleton, const glm::mat4& world, Pose& pose,
                    std::vector<Affine>& model)
{
    const HumanoidRig& rig = extrasFor(skeleton).rig;
    if (rig.limbs.empty())
        return;
    const glm::mat4 toModel = glm::inverse(world);
    for (std::size_t g = 0; g < IkGoalCount; ++g) {
        const IkTarget& goal = animator.ik[g];
        if (goal.weight <= 0.0f)
            continue;
        const bool leg = g == static_cast<std::size_t>(IkGoal::LeftFoot) || g == static_cast<std::size_t>(IkGoal::RightFoot);
        const bool left = g == static_cast<std::size_t>(IkGoal::LeftFoot) || g == static_cast<std::size_t>(IkGoal::LeftHand);
        const auto limb = std::find_if(rig.limbs.begin(), rig.limbs.end(), [&](const IkLimb& l) {
            return (l.kind == IkLimb::Kind::Leg) == leg && l.left == left;
        });
        if (limb == rig.limbs.end())
            continue;
        const auto at = [&](int j) { return model[static_cast<std::size_t>(j)].translation(); };
        const glm::vec3 root = at(limb->root), mid = at(limb->mid), end = at(limb->end);
        const glm::vec3 target = glm::mix(end, glm::vec3(toModel * glm::vec4(goal.position, 1.0f)), std::min(goal.weight, 1.0f));
        // The knee / elbow keeps bending the way it does, else forward (knees) / back (elbows)
        glm::vec3 bend = mid - (root + end) * 0.5f;
        if (glm::dot(bend, bend) < 1e-8f)
            bend = leg ? rig.forward : -rig.forward;
        const float reach = glm::length(mid - root) + glm::length(end - mid);
        glm::vec3 pole = mid + glm::normalize(bend) * std::max(reach, 1e-3f);
        if (goal.hintWeight > 0.0f)
            pole = glm::mix(pole, glm::vec3(toModel * glm::vec4(goal.hint, 1.0f)), std::min(goal.hintWeight, 1.0f));
        const glm::quat endRotation = modelRotation(model[static_cast<std::size_t>(limb->end)]);
        solveTwoBoneIk(skeleton, pose, model, limb->root, limb->mid, limb->end, target, pole,
                       limb->keepEndRotation ? &endRotation : nullptr);
    }
}

// Hips of humanoids, else the shallowest joint the clip moves
static int singleClipRoot(const SkeletonData& skeleton, const Animator& animator)
{
    const SkeletonExtras& extras = extrasFor(skeleton);
    if (extras.rig.hips >= 0 || !animator.clipData || !animator.clipBinding)
        return extras.rootJoint;
    const ClipBinding* binding = animator.clipBinding.get();
    const ClipData* clip = animator.clipData.get();
    return rootMotionJoint(skeleton, {}, std::span(&binding, 1), std::span(&clip, 1));
}

// True if the pose changed
static bool tickAnimator(Context& ctx, entt::entity e, Animator& animator, SkinnedMeshRenderer& renderer)
{
    const SkeletonData& skeleton = *renderer.skeleton;
    if (ctx.tick == AnimationTick::Rest) {
        const bool changed = renderer.posed;
        resetAnimator(animator);
        if (changed)
            restBind(renderer);
        return changed;
    }

    if (animator.clipVersion != ctx.assets.animVersion()) {
        animator.clipVersion = ctx.assets.animVersion();
        animator.resolved = false;
    }
    if (!animator.resolved || animator.boundTo != &skeleton) {
        const bool rebound = animator.boundTo != &skeleton;
        animator.resolved = true;
        animator.boundTo = &skeleton;
        if (!animator.controller.empty()) {
            if (rebound)
                bindGraph(animator.graph, nullptr);  // another skeleton: nothing carries over
            bindGraph(animator.graph, ctx.assets.compiledAnimGraph(animator.controller, renderer.skeleton));
            animator.clipData.reset();
            animator.clipBinding.reset();
        } else {
            if (animator.graph.graph)
                bindGraph(animator.graph, nullptr);
            std::shared_ptr<const ClipData> clip = animator.clip.empty() ? nullptr : ctx.assets.clip(animator.clip);
            if (clip != animator.clipData || rebound)
                animator.time = 0.0f;
            animator.clipData = std::move(clip);
            animator.clipBinding = ctx.assets.clipBinding(animator.clipData, renderer.skeleton);
            animator.rootJoint = singleClipRoot(skeleton, animator);
        }
        animator.pose.setBind(skeleton);
        animator.evaluated = false;
    }
    const bool graph = animator.graph.graph != nullptr;
    if (!graph && !animator.clipData && animator.overrides.empty()) {
        const bool changed = renderer.posed;
        if (changed)
            restBind(renderer);
        return changed;
    }
    if (!animator.started) {
        animator.started = true;
        animator.playing = animator.playOnStart || ctx.tick == AnimationTick::Preview;
    }

    // Culling and level of detail against the game camera
    int rate = 1;
    animator.visible = true;
    const WorldTransform* world = ctx.scene.registry().try_get<WorldTransform>(e);
    if (ctx.view && world && renderer.model != InvalidModel) {
        const Renderer::Bounds bounds = ctx.renderer.modelBounds(renderer.model);
        const glm::vec3 center = glm::vec3(world->matrix * glm::vec4((bounds.min + bounds.max) * 0.5f, 1.0f));
        const float scale = std::max({glm::length(glm::vec3(world->matrix[0])), glm::length(glm::vec3(world->matrix[1])),
                                      glm::length(glm::vec3(world->matrix[2]))});
        // Poses reach past the bind pose's box
        const float radius = glm::length(bounds.max - bounds.min) * 0.5f * scale * 1.5f;
        animator.visible = sphereVisible(ctx.view->viewProj, center, radius);
        const float depth = (ctx.view->viewProj * glm::vec4(center, 1.0f)).w;
        if (g_settings.lod && depth > 1e-3f) {
            const float size = radius * ctx.view->focal / depth;
            rate = size < g_settings.quarterRateBelow ? 4 : size < g_settings.halfRateBelow ? 2 : 1;
        }
    }

    const bool running = (ctx.tick == AnimationTick::Play || ctx.tick == AnimationTick::Preview) && animator.playing &&
                         !animator.driven && ctx.dt > 0.0f && animator.speed != 0.0f;
    bool advanced = false;
    animator.deltaPosition = glm::vec3(0.0f);
    if (running) {
        animator.lodTime += ctx.dt * animator.speed;
        const bool lodFrame = rate == 1 || (g_frame + entt::to_integral(e)) % static_cast<std::uint64_t>(rate) == 0;
        if (!lodFrame && animator.evaluated) {
            ++g_stats.skipped;
            return false;
        }
        const float step = animator.lodTime;
        animator.lodTime = 0.0f;
        ctx.events.clear();
        const bool rootMotion = animator.rootMotion != RootMotion::Off;
        glm::vec3 rootDelta(0.0f);
        int rootJoint = -1;
        if (graph) {
            tickGraph(animator.graph, step, rootMotion ? &rootDelta : nullptr, ctx.bus ? &ctx.events : nullptr);
            rootJoint = animator.graph.graph->rootJoint;
        } else if (animator.clipData) {
            const ClipData& clip = *animator.clipData;
            const float duration = clip.duration;
            const float before = animator.time;
            animator.time = advanceClipTime(animator.time, step, duration, animator.loop);
            if (duration > 0.0f) {
                const float from = before / duration, to = (before + step) / duration;
                rootJoint = animator.rootJoint;
                if (rootMotion && animator.clipBinding)
                    rootDelta = rootDisplacement(clip, *animator.clipBinding, rootJoint, from, to, animator.loop);
                if (ctx.bus)
                    collectEvents(clip, from, to, animator.loop, before == 0.0f, ctx.events);
            }
        }
        if (rootMotion && rootJoint >= 0) {
            glm::vec3 delta = linearPart(parentModel(skeleton, rootJoint)) * rootDelta;
            delta.y = 0.0f;
            Transform& transform = ctx.scene.registry().get<Transform>(e);
            animator.deltaPosition = transform.getRot() * (transform.getScale() * delta);
            if (animator.rootMotion == RootMotion::Apply && ctx.tick == AnimationTick::Play)
                transform.setPos(transform.getPos() + animator.deltaPosition);
        }
        for (const ClipEvent* event : ctx.events)
            ctx.bus->enqueue(AnimationEvent{e, event->hash, event->value});
        advanced = true;
    }
    if (!advanced && animator.evaluated)
        return false;
    if (!animator.visible && animator.culling == AnimatorCulling::CullUpdate && animator.evaluated) {
        ++g_stats.culled;
        return false;
    }

    // From the bind pose each time, so a joint whose override went away doesn't keep it
    if (graph) {
        if (!advanced && !animator.graph.layers.empty() && animator.graph.layers[0].state < 0)
            tickGraph(animator.graph, 0.0f, nullptr, nullptr);  // not playing: show the default states
        evaluateGraph(animator.graph, animator.pose);
        if (animator.rootMotion != RootMotion::Off)
            holdRootInPlace(skeleton, animator.pose, animator.graph.graph->rootJoint);
    } else {
        animator.pose.setBind(skeleton);
        if (animator.clipData && animator.clipBinding)
            sampleClip(*animator.clipData, animator.clipBinding->joints, animator.time, animator.pose);
        if (animator.rootMotion != RootMotion::Off)
            holdRootInPlace(skeleton, animator.pose, animator.rootJoint);
    }
    for (const auto& [joint, local] : animator.overrides) {
        if (joint < 0 || static_cast<std::size_t>(joint) >= skeleton.jointCount())
            continue;
        const auto j = static_cast<std::size_t>(joint);
        animator.pose.t[j] = local.t;
        animator.pose.r[j] = local.r;
        animator.pose.s[j] = local.s;
    }
    renderer.jointModel.resize(skeleton.jointCount());
    localToModel(skeleton, animator.pose, renderer.jointModel);
    if (world && std::any_of(animator.ik.begin(), animator.ik.end(), [](const IkTarget& t) { return t.weight > 0.0f; }))
        applyIk(animator, skeleton, world->matrix, animator.pose, renderer.jointModel);
    animator.evaluated = true;
    renderer.posed = true;
    ++g_stats.evaluated;
    return true;
}

static void updateSockets(Scene& scene)
{
    entt::registry& registry = scene.registry();
    for (auto [e, socket, transform] : registry.view<BoneSocket, Transform>().each()) {
        const entt::entity parent = registry.get<Relationship>(e).parent;
        const SkinnedMeshRenderer* renderer =
            parent == entt::null ? nullptr : registry.try_get<SkinnedMeshRenderer>(parent);
        if (!renderer || !renderer->skeleton || renderer->jointModel.empty())
            continue;
        if (socket.resolvedFor != renderer->skeleton.get()) {
            socket.jointIndex = renderer->skeleton->findJoint(socket.joint);
            socket.resolvedFor = renderer->skeleton.get();
        }
        if (socket.jointIndex < 0 || static_cast<std::size_t>(socket.jointIndex) >= renderer->jointModel.size())
            continue;
        const JointTrs trs = decompose(renderer->jointModel[static_cast<std::size_t>(socket.jointIndex)]);
        transform.setPos(trs.t);
        transform.setRot(trs.r);
        transform.setScale(trs.s);
    }
}

void updateAnimation(Scene& scene, AssetCache& assets, Renderer& renderer, float dt, AnimationTick tick,
                     const AnimationView* view)
{
    entt::registry& registry = scene.registry();
    g_stats = {};
    ++g_frame;
    EventBus* bus = tick == AnimationTick::Play ? registry.ctx().find<EventBus>() : nullptr;
    Context ctx{scene, assets, renderer, dt, tick, tick == AnimationTick::Play ? view : nullptr, bus, {}};
    for (auto [e, skinned] : registry.view<SkinnedMeshRenderer>().each()) {
        if (skinned.model == InvalidModel && !skinned.mesh.empty())
            skinned.model = assets.model(skinned.mesh);
        if (skinned.materialId == InvalidMaterial && !skinned.material.empty())
            skinned.materialId = assets.material(skinned.material);
        if (skinned.model == InvalidModel || !renderer.modelSkinned(skinned.model)) {
            skinned.skin = InvalidSkin;
            skinned.skeleton.reset();
            skinned.jointModel.clear();
            continue;
        }

        bool write = renderer.acquireSkin(skinned.skin, skinned.model);
        std::shared_ptr<const SkeletonData> skeleton = assets.skeleton(skinned.mesh);
        if (!skeleton)
            continue;
        if (skinned.skeleton != skeleton) {
            skinned.skeleton = std::move(skeleton);
            restBind(skinned);
            write = true;
        }
        if (Animator* animator = registry.try_get<Animator>(e)) {
            ++g_stats.animators;
            write |= tickAnimator(ctx, e, *animator, skinned);
        } else if (skinned.posed) {
            restBind(skinned);
            write = true;
        }
        if (write)
            writePalette(*skinned.skeleton, skinned.jointModel, renderer.writeSkinPalette(skinned.skin));
    }
    updateSockets(scene);
}

void resetAnimation(Scene& scene)
{
    for (auto [e, animator] : scene.registry().view<Animator>().each())
        resetAnimator(animator);
}

// --- Animator's script API ---

void Animator::setFloat(std::string_view name, float value)
{
    graphSetParam(graph, animHash(name), value);
}

void Animator::setInt(std::string_view name, int value)
{
    graphSetParam(graph, animHash(name), static_cast<float>(value));
}

void Animator::setBool(std::string_view name, bool value)
{
    graphSetParam(graph, animHash(name), value ? 1.0f : 0.0f);
}

void Animator::setTrigger(std::string_view name)
{
    graphSetParam(graph, animHash(name), 1.0f);
}

void Animator::resetTrigger(std::string_view name)
{
    graphSetParam(graph, animHash(name), 0.0f);
}

float Animator::getFloat(std::string_view name) const
{
    return graphParam(graph, animHash(name));
}

int Animator::getInt(std::string_view name) const
{
    return static_cast<int>(std::lround(graphParam(graph, animHash(name))));
}

bool Animator::getBool(std::string_view name) const
{
    return graphParam(graph, animHash(name)) > 0.5f;
}

void Animator::play(std::string_view state, int layer, float normalizedTime)
{
    graphPlay(graph, animHash(state), layer, normalizedTime);
    evaluated = false;
}

void Animator::crossFade(std::string_view state, float duration, int layer)
{
    graphCrossFade(graph, animHash(state), duration, layer);
}

static const AnimLayerState* layerState(const AnimGraphInstance& graph, int layer)
{
    if (!graph.graph || layer < 0 || static_cast<std::size_t>(layer) >= graph.layers.size())
        return nullptr;
    return &graph.layers[static_cast<std::size_t>(layer)];
}

// The state being entered during a transition, else the current one
static int activeState(const AnimLayerState& layer)
{
    return layer.next >= 0 ? layer.next : layer.state;
}

bool Animator::isInState(std::string_view state, int layer) const
{
    const AnimLayerState* l = layerState(graph, layer);
    if (!l)
        return false;
    const int s = activeState(*l);
    return s >= 0 && graph.graph->layers[static_cast<std::size_t>(layer)].states[static_cast<std::size_t>(s)].hash ==
                         animHash(state);
}

bool Animator::isInTransition(int layer) const
{
    const AnimLayerState* l = layerState(graph, layer);
    return l && l->next >= 0;
}

float Animator::normalizedTime(int layer) const
{
    const AnimLayerState* l = layerState(graph, layer);
    if (!l)
        return 0.0f;
    return l->next >= 0 ? l->nextTime : l->time;
}

std::string_view Animator::currentState(int layer) const
{
    const AnimLayerState* l = layerState(graph, layer);
    if (!l || !graph.graph->source)
        return {};
    const int s = activeState(*l);
    const auto& layers = graph.graph->source->layers;
    if (s < 0 || static_cast<std::size_t>(layer) >= layers.size() ||
        static_cast<std::size_t>(s) >= layers[static_cast<std::size_t>(layer)].states.size())
        return {};
    return layers[static_cast<std::size_t>(layer)].states[static_cast<std::size_t>(s)].name;
}

void Animator::setLayerWeight(int layer, float weight)
{
    graphSetLayerWeight(graph, layer, weight);
}

float Animator::layerWeight(int layer) const
{
    const AnimLayerState* l = layerState(graph, layer);
    return l ? l->weight : 0.0f;
}

int Animator::layerCount() const
{
    return static_cast<int>(graph.layers.size());
}

void Animator::setIkGoal(IkGoal goal, const glm::vec3& worldPosition, float weight)
{
    IkTarget& target = ik[static_cast<std::size_t>(goal)];
    target.position = worldPosition;
    target.weight = std::clamp(weight, 0.0f, 1.0f);
    evaluated = false;
}

void Animator::setIkHint(IkGoal goal, const glm::vec3& worldPosition, float weight)
{
    IkTarget& target = ik[static_cast<std::size_t>(goal)];
    target.hint = worldPosition;
    target.hintWeight = std::clamp(weight, 0.0f, 1.0f);
}
