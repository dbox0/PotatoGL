#include "AnimGraphPlayer.h"

#include "engine/anim/Ik.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
constexpr float MinWeight = 1e-3f;
constexpr float EmptyStateSeconds = 1.0f;
constexpr int MaxLoopsPerStep = 4;  // events and root motion of a huge step stop counting after this
}  // namespace

ClipBinding makeClipBinding(const ClipData& clip, const SkeletonData& skeleton)
{
    ClipBinding binding;
    binding.joints = bindClip(clip, skeleton);
    binding.trackOfJoint.assign(skeleton.jointCount(), -1);
    for (std::size_t k = 0; k < binding.joints.size(); ++k) {
        if (binding.joints[k] >= 0)
            binding.trackOfJoint[static_cast<std::size_t>(binding.joints[k])] = static_cast<std::int16_t>(k);
    }
    binding.reference.setBind(skeleton);
    sampleClip(clip, binding.joints, 0.0f, binding.reference);
    return binding;
}

int rootMotionJoint(const SkeletonData& skeleton, const std::string& name,
                    std::span<const ClipBinding* const> bindings, std::span<const ClipData* const> clips)
{
    if (!name.empty()) {
        if (const int joint = skeleton.findJoint(name); joint >= 0)
            return joint;
        std::fprintf(stderr, "Root motion joint '%s' isn't in the skeleton, using the default\n", name.c_str());
    }
    if (skeleton.jointCount() == 0)
        return -1;
    if (const HumanoidRig rig = detectHumanoid(skeleton); rig.hips >= 0)
        return rig.hips;
    // The shallowest joint a clip moves
    std::vector<int> depth(skeleton.jointCount(), 0);
    for (std::size_t j = 0; j < skeleton.jointCount(); ++j) {
        const int parent = skeleton.parents[j];
        depth[j] = parent < 0 ? 0 : depth[static_cast<std::size_t>(parent)] + 1;
    }
    int best = -1;
    for (std::size_t c = 0; c < bindings.size() && c < clips.size(); ++c) {
        for (std::size_t j = 0; j < skeleton.jointCount(); ++j) {
            const int track = bindings[c]->trackOfJoint[j];
            if (track < 0 || !(clips[c]->tracks[static_cast<std::size_t>(track)].animated & ClipData::Translation))
                continue;
            if (best < 0 || depth[j] < depth[static_cast<std::size_t>(best)])
                best = static_cast<int>(j);
        }
    }
    return best >= 0 ? best : 0;
}

int CompiledAnimGraph::findParam(std::uint32_t hash) const
{
    const auto it = std::find(paramHashes.begin(), paramHashes.end(), hash);
    return it == paramHashes.end() ? -1 : static_cast<int>(it - paramHashes.begin());
}

int CompiledAnimGraph::findState(std::size_t layer, std::uint32_t hash) const
{
    if (layer >= layers.size())
        return -1;
    const std::vector<CompiledState>& states = layers[layer].states;
    for (std::size_t i = 0; i < states.size(); ++i) {
        if (states[i].hash == hash)
            return static_cast<int>(i);
    }
    return -1;
}

std::shared_ptr<const CompiledAnimGraph> compileAnimGraph(std::shared_ptr<const AnimGraph> graph,
                                                          std::shared_ptr<const SkeletonData> skeleton,
                                                          const ClipResolver& clips, const BindingResolver& bindings)
{
    if (!graph || !skeleton)
        return nullptr;
    auto compiled = std::make_shared<CompiledAnimGraph>();
    const SkeletonData& sk = *skeleton;
    for (const AnimParam& p : graph->params) {
        compiled->paramHashes.push_back(animHash(p.name));
        compiled->paramTypes.push_back(p.type);
        compiled->defaults.push_back(p.type == AnimParamType::Trigger ? 0.0f : p.value);
    }
    auto param = [&](const std::string& name) {
        if (name.empty())
            return -1;
        const int index = graph->findParam(name);
        if (index < 0)
            std::fprintf(stderr, "Animator graph: no parameter '%s'\n", name.c_str());
        return index;
    };
    auto motion = [&](const std::string& ref, glm::vec2 position, float timeScale) {
        CompiledMotion m;
        m.position = position;
        m.timeScale = timeScale > 1e-4f ? timeScale : 1.0f;
        if (!ref.empty()) {
            m.clip = clips(ref);
            if (m.clip)
                m.binding = bindings(m.clip);
            else
                std::fprintf(stderr, "Animator graph: no clip '%s'\n", ref.c_str());
        }
        return m;
    };

    for (const AnimLayer& layer : graph->layers) {
        CompiledLayer& out = compiled->layers.emplace_back();
        out.weight = std::clamp(layer.weight, 0.0f, 1.0f);
        out.blend = layer.blend;
        if (!layer.mask.empty()) {
            out.mask.assign(sk.jointCount(), 0.0f);
            for (const std::string& joint : layer.mask) {
                // Every joint by that name: some rigs repeat names
                for (std::size_t j = 0; j < sk.jointCount(); ++j) {
                    if (sk.names[j] == joint)
                        out.mask[j] = 1.0f;
                }
            }
        }
        for (const AnimState& state : layer.states) {
            CompiledState& s = out.states.emplace_back();
            s.hash = animHash(state.name);
            s.speed = state.speed;
            s.speedParam = param(state.speedParam);
            s.loop = state.loop;
            s.tree = state.blendTree;
            if (state.blendTree) {
                s.type = state.tree.type;
                s.paramX = param(state.tree.paramX);
                if (state.tree.type != BlendTreeType::Simple1D)
                    s.paramY = param(state.tree.paramY);
                for (const BlendChild& child : state.tree.children) {
                    CompiledMotion m = motion(child.clip, child.position, child.timeScale);
                    if (m.clip)
                        s.motions.push_back(std::move(m));
                }
                for (std::size_t i = 0; i < s.motions.size(); ++i)
                    s.order.push_back(static_cast<int>(i));
                std::stable_sort(s.order.begin(), s.order.end(), [&](int a, int b) {
                    return s.motions[static_cast<std::size_t>(a)].position.x < s.motions[static_cast<std::size_t>(b)].position.x;
                });
            } else if (!state.clip.empty()) {
                CompiledMotion m = motion(state.clip, glm::vec2(0.0f), 1.0f);
                if (m.clip)
                    s.motions.push_back(std::move(m));
            }
        }
        const int stateCount = static_cast<int>(out.states.size());
        out.defaultState = stateCount == 0 ? -1 : std::clamp(layer.defaultState, 0, stateCount - 1);
        for (const AnimTransition& t : layer.transitions) {
            if (t.to < 0 || t.to >= stateCount || t.from >= stateCount)
                continue;
            // Without exit time or conditions a transition would fire every frame; Unity ignores those too
            if (t.conditions.empty() && (!t.hasExitTime || t.from < 0))
                continue;
            CompiledTransition& c = out.transitions.emplace_back();
            c.from = t.from;
            c.to = t.to;
            c.hasExitTime = t.hasExitTime && t.from >= 0;
            c.exitTime = t.exitTime;
            c.duration = t.duration;
            c.offset = t.offset;
            c.interruption = t.interruption;
            c.canTransitionToSelf = t.canTransitionToSelf;
            for (const AnimCondition& condition : t.conditions)
                c.conditions.push_back({param(condition.param), condition.mode, condition.threshold});
            const int index = static_cast<int>(out.transitions.size()) - 1;
            if (t.from < 0)
                out.anyState.push_back(index);
            else
                out.states[static_cast<std::size_t>(t.from)].transitions.push_back(index);
        }
    }
    std::vector<const ClipBinding*> rootBindings;
    std::vector<const ClipData*> rootClips;
    if (!compiled->layers.empty()) {
        for (const CompiledState& state : compiled->layers[0].states) {
            for (const CompiledMotion& m : state.motions) {
                rootBindings.push_back(m.binding.get());
                rootClips.push_back(m.clip.get());
            }
        }
    }
    compiled->rootJoint = rootMotionJoint(sk, graph->rootMotionJoint, rootBindings, rootClips);
    compiled->source = std::move(graph);
    compiled->skeleton = std::move(skeleton);
    return compiled;
}

// --- Blend trees ---

static float signedAngle(const glm::vec2& a, const glm::vec2& b)
{
    if (glm::dot(a, a) < 1e-12f || glm::dot(b, b) < 1e-12f)
        return 0.0f;
    return std::atan2(a.x * b.y - a.y * b.x, glm::dot(a, b));
}

void blendTreeWeights(const CompiledState& state, const std::vector<float>& params, std::vector<float>& weights)
{
    const std::size_t n = state.motions.size();
    weights.assign(n, 0.0f);
    if (n == 0)
        return;
    if (!state.tree || n == 1) {
        weights[0] = 1.0f;
        return;
    }
    auto value = [&](int p) { return p >= 0 && static_cast<std::size_t>(p) < params.size() ? params[static_cast<std::size_t>(p)] : 0.0f; };
    if (state.type == BlendTreeType::Simple1D) {
        const float v = value(state.paramX);
        const auto x = [&](std::size_t i) { return state.motions[static_cast<std::size_t>(state.order[i])].position.x; };
        if (v <= x(0)) {
            weights[static_cast<std::size_t>(state.order[0])] = 1.0f;
            return;
        }
        if (v >= x(n - 1)) {
            weights[static_cast<std::size_t>(state.order[n - 1])] = 1.0f;
            return;
        }
        for (std::size_t i = 0; i + 1 < n; ++i) {
            const float a = x(i), b = x(i + 1);
            if (v >= a && v <= b) {
                const float t = b - a > 1e-6f ? (v - a) / (b - a) : 0.0f;
                weights[static_cast<std::size_t>(state.order[i])] = 1.0f - t;
                weights[static_cast<std::size_t>(state.order[i + 1])] = t;
                return;
            }
        }
        weights[static_cast<std::size_t>(state.order[0])] = 1.0f;
        return;
    }

    // Gradient band interpolation (Johansen 2009), cartesian or polar
    const glm::vec2 p(value(state.paramX), value(state.paramY));
    constexpr float Alpha = 2.0f;
    float total = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec2 pi = state.motions[i].position;
        float w = 1.0f;
        for (std::size_t j = 0; j < n && w > 0.0f; ++j) {
            if (j == i)
                continue;
            const glm::vec2 pj = state.motions[j].position;
            glm::vec2 pip, pipj;
            if (state.type == BlendTreeType::Freeform2D) {
                pip = p - pi;
                pipj = pj - pi;
            } else {
                const float li = glm::length(pi), lj = glm::length(pj), lp = glm::length(p);
                const float avg = (li + lj) * 0.5f;
                if (avg < 1e-6f)
                    continue;
                pip = glm::vec2((lp - li) / avg, signedAngle(pi, p) * Alpha);
                pipj = glm::vec2((lj - li) / avg, signedAngle(pi, pj) * Alpha);
            }
            const float len2 = glm::dot(pipj, pipj);
            if (len2 < 1e-12f)
                continue;
            w = std::min(w, 1.0f - glm::dot(pip, pipj) / len2);
        }
        weights[i] = std::max(w, 0.0f);
        total += weights[i];
    }
    if (total > 1e-6f) {
        for (float& w : weights)
            w /= total;
        return;
    }
    // Outside every band: the nearest child
    std::size_t nearest = 0;
    float best = 1e30f;
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec2 d = state.motions[i].position - p;
        if (glm::dot(d, d) < best) {
            best = glm::dot(d, d);
            nearest = i;
        }
    }
    weights[nearest] = 1.0f;
}

float stateDuration(const CompiledState& state, const std::vector<float>& weights)
{
    float duration = 0.0f;
    for (std::size_t i = 0; i < state.motions.size() && i < weights.size(); ++i) {
        const CompiledMotion& m = state.motions[i];
        duration += weights[i] * m.clip->duration / m.timeScale;
    }
    return duration > 1e-4f ? duration : EmptyStateSeconds;
}

static float stateSpeed(const CompiledState& state, const std::vector<float>& params)
{
    float speed = state.speed;
    if (state.speedParam >= 0 && static_cast<std::size_t>(state.speedParam) < params.size())
        speed *= params[static_cast<std::size_t>(state.speedParam)];
    return speed;
}

// Seconds into the clip at normalized time t
static float clipTime(const ClipData& clip, float t, bool loop)
{
    if (clip.duration <= 0.0f)
        return 0.0f;
    if (loop) {
        const float f = t - std::floor(t);
        return f * clip.duration;
    }
    return std::clamp(t, 0.0f, 1.0f) * clip.duration;
}

glm::vec3 rootDisplacement(const ClipData& clip, const ClipBinding& binding, int rootJoint, float from, float to,
                           bool loop)
{
    if (rootJoint < 0 || static_cast<std::size_t>(rootJoint) >= binding.trackOfJoint.size() || clip.duration <= 0.0f)
        return glm::vec3(0.0f);
    const int track = binding.trackOfJoint[static_cast<std::size_t>(rootJoint)];
    if (track < 0 || !(clip.tracks[static_cast<std::size_t>(track)].animated & ClipData::Translation))
        return glm::vec3(0.0f);
    const auto at = [&](float seconds) { return sampleTrackTranslation(clip, static_cast<std::size_t>(track), seconds); };
    if (!loop)
        return at(std::clamp(to, 0.0f, 1.0f) * clip.duration) - at(std::clamp(from, 0.0f, 1.0f) * clip.duration);
    const float loops = std::floor(to) - std::floor(from);
    glm::vec3 delta = at(clipTime(clip, to, true)) - at(clipTime(clip, from, true));
    if (loops != 0.0f)
        delta += std::clamp(loops, -static_cast<float>(MaxLoopsPerStep), static_cast<float>(MaxLoopsPerStep)) *
                 (at(clip.duration) - at(0.0f));
    return delta;
}

void collectEvents(const ClipData& clip, float from, float to, bool loop, bool inclusiveStart,
                   std::vector<const ClipEvent*>& out)
{
    if (clip.events.empty() || clip.duration <= 0.0f || to < from)
        return;
    auto passed = [&](float x) { return (x > from || (inclusiveStart && x == from)) && x <= to; };
    if (!loop) {
        for (const ClipEvent& e : clip.events) {
            if (passed(std::min(e.time / clip.duration, 1.0f)))
                out.push_back(&e);
        }
        return;
    }
    const float first = std::floor(from);
    const float last = std::min(std::floor(to), first + static_cast<float>(MaxLoopsPerStep));
    for (float k = first; k <= last; k += 1.0f) {
        for (const ClipEvent& e : clip.events) {
            if (passed(k + e.time / clip.duration))
                out.push_back(&e);
        }
    }
}

// --- State machine ---

static bool conditionHolds(const CompiledCondition& c, const std::vector<float>& params)
{
    if (c.param < 0 || static_cast<std::size_t>(c.param) >= params.size())
        return false;
    const float v = params[static_cast<std::size_t>(c.param)];
    switch (c.mode) {
    case ConditionMode::If: return v > 0.5f;
    case ConditionMode::IfNot: return v <= 0.5f;
    case ConditionMode::Greater: return v > c.threshold;
    case ConditionMode::Less: return v < c.threshold;
    case ConditionMode::Equals: return std::abs(v - c.threshold) < 1e-4f;
    case ConditionMode::NotEquals: return std::abs(v - c.threshold) >= 1e-4f;
    }
    return false;
}

// Exit time below 1 on a looping state counts in every pass: from exitTime to the end of it
static bool exitTimeReached(const CompiledTransition& t, float prev, float now, bool loop)
{
    if (!t.hasExitTime)
        return true;
    if (loop && t.exitTime < 1.0f)
        return now - std::floor(now) >= t.exitTime || std::floor(now) > std::floor(prev);
    return now >= t.exitTime;
}

static void enterState(AnimLayerState& layer, int state, float time)
{
    layer.state = state;
    layer.time = layer.prevTime = time;
    layer.fresh = true;
    layer.next = -1;
    layer.transition = -1;
    layer.frozen = false;
    layer.elapsed = layer.duration = 0.0f;
}

static void startTransition(AnimLayerState& layer, int to, float duration, float offset, int transition,
                            Interruption interruption)
{
    if (duration <= 0.0f) {
        enterState(layer, to, offset);
        return;
    }
    if (layer.next >= 0) {
        // Interrupted: what is on screen now becomes the source
        if (layer.posed) {
            layer.frozenPose = layer.pose;
            layer.frozen = true;
            layer.state = -1;
        } else {
            layer.state = layer.next;
            layer.time = layer.nextTime;
            layer.prevTime = layer.nextPrevTime;
            layer.frozen = false;
        }
    }
    layer.next = to;
    layer.nextTime = layer.nextPrevTime = offset;
    layer.nextFresh = true;
    layer.elapsed = 0.0f;
    layer.duration = duration;
    layer.transition = transition;
    layer.interruption = interruption;
}

// The first transition whose conditions hold: Any State, then the state's own
static int chooseTransition(const CompiledLayer& compiled, const AnimLayerState& layer, const std::vector<float>& params)
{
    const bool inTransition = layer.next >= 0;
    const int target = inTransition ? layer.next : layer.state;
    auto ready = [&](int index, int fromState, float prev, float now) {
        if (index == layer.transition)
            return false;
        const CompiledTransition& t = compiled.transitions[static_cast<std::size_t>(index)];
        if (t.from < 0 && !t.canTransitionToSelf && t.to == target)
            return false;
        if (fromState >= 0 && !exitTimeReached(t, prev, now, compiled.states[static_cast<std::size_t>(fromState)].loop))
            return false;
        for (const CompiledCondition& c : t.conditions) {
            if (!conditionHolds(c, params))
                return false;
        }
        return true;
    };

    int fromState = layer.state;
    float prev = layer.prevTime, now = layer.time;
    if (inTransition) {
        if (layer.interruption == Interruption::None)
            return -1;
        if (layer.interruption == Interruption::Destination) {
            fromState = layer.next;
            prev = layer.nextPrevTime;
            now = layer.nextTime;
        } else if (layer.frozen) {
            fromState = -1;
        }
    }
    for (const int index : compiled.anyState) {
        if (ready(index, -1, 0.0f, 0.0f))
            return index;
    }
    if (fromState < 0)
        return -1;
    for (const int index : compiled.states[static_cast<std::size_t>(fromState)].transitions) {
        if (ready(index, fromState, prev, now))
            return index;
    }
    return -1;
}

static void consumeTriggers(const CompiledAnimGraph& graph, const CompiledTransition& t, std::vector<float>& params)
{
    for (const CompiledCondition& c : t.conditions) {
        if (c.param >= 0 && graph.paramTypes[static_cast<std::size_t>(c.param)] == AnimParamType::Trigger)
            params[static_cast<std::size_t>(c.param)] = 0.0f;
    }
}

// Advances one state's time; adds its root motion (scaled by weight) and events
static void advanceState(const CompiledState& state, AnimGraphInstance& instance, float dt, float& time, float& prev,
                         bool& fresh, float weight, int rootJoint, glm::vec3* rootDelta,
                         std::vector<const ClipEvent*>* events)
{
    blendTreeWeights(state, instance.params, instance.weights);
    const bool wasFresh = fresh;
    prev = time;
    time += dt * stateSpeed(state, instance.params) / stateDuration(state, instance.weights);
    fresh = false;
    if (time < 0.0f && !state.loop)
        time = 0.0f;
    if (rootDelta && rootJoint >= 0 && weight > 0.0f) {
        for (std::size_t i = 0; i < state.motions.size(); ++i) {
            if (instance.weights[i] < MinWeight)
                continue;
            const CompiledMotion& m = state.motions[i];
            *rootDelta += rootDisplacement(*m.clip, *m.binding, rootJoint, prev, time, state.loop) *
                          (weight * instance.weights[i]);
        }
    }
    if (events && weight > 0.0f && !state.motions.empty()) {
        // Both states of a transition send theirs (like Unity), but of a blend tree only the
        // clip that counts most, so a footstep doesn't come once per child
        const auto most = static_cast<std::size_t>(
            std::max_element(instance.weights.begin(), instance.weights.end()) - instance.weights.begin());
        collectEvents(*state.motions[most].clip, prev, time, state.loop, wasFresh, *events);
    }
}

void tickGraph(AnimGraphInstance& instance, float dt, glm::vec3* rootDelta, std::vector<const ClipEvent*>* events)
{
    if (!instance.graph)
        return;
    const CompiledAnimGraph& graph = *instance.graph;
    for (std::size_t li = 0; li < graph.layers.size() && li < instance.layers.size(); ++li) {
        const CompiledLayer& compiled = graph.layers[li];
        AnimLayerState& layer = instance.layers[li];
        if (compiled.states.empty())
            continue;
        if (layer.state < 0 && layer.next < 0 && !layer.frozen)
            enterState(layer, compiled.defaultState, 0.0f);

        const int rootJoint = li == 0 ? graph.rootJoint : -1;
        glm::vec3* root = li == 0 ? rootDelta : nullptr;
        if (layer.next >= 0) {
            layer.elapsed += dt;
            const float w = layer.blend();
            if (!layer.frozen && layer.state >= 0)
                advanceState(compiled.states[static_cast<std::size_t>(layer.state)], instance, dt, layer.time,
                             layer.prevTime, layer.fresh, 1.0f - w, rootJoint, root, events);
            advanceState(compiled.states[static_cast<std::size_t>(layer.next)], instance, dt, layer.nextTime,
                         layer.nextPrevTime, layer.nextFresh, w, rootJoint, root, events);
            if (layer.elapsed >= layer.duration) {
                layer.state = layer.next;
                layer.time = layer.nextTime;
                layer.prevTime = layer.nextPrevTime;
                layer.fresh = false;
                layer.next = -1;
                layer.transition = -1;
                layer.frozen = false;
            }
        } else if (layer.state >= 0) {
            advanceState(compiled.states[static_cast<std::size_t>(layer.state)], instance, dt, layer.time,
                         layer.prevTime, layer.fresh, 1.0f, rootJoint, root, events);
        }

        const int chosen = chooseTransition(compiled, layer, instance.params);
        if (chosen >= 0) {
            const CompiledTransition& t = compiled.transitions[static_cast<std::size_t>(chosen)];
            consumeTriggers(graph, t, instance.params);
            startTransition(layer, t.to, t.duration, t.offset, chosen, t.interruption);
        }
    }
}

// --- Evaluation ---

static void sampleMotion(const CompiledMotion& m, float time, bool loop, Pose& out)
{
    sampleClip(*m.clip, m.binding->joints, clipTime(*m.clip, time, loop), out);
}

static void evalState(AnimGraphInstance& instance, const CompiledState& state, float time, Pose& out)
{
    const SkeletonData& skeleton = *instance.graph->skeleton;
    out.setBind(skeleton);
    if (state.motions.empty())
        return;
    if (!state.tree) {
        sampleMotion(state.motions[0], time, state.loop, out);
        return;
    }
    blendTreeWeights(state, instance.params, instance.weights);
    float accumulated = 0.0f;
    for (std::size_t i = 0; i < state.motions.size(); ++i) {
        const float w = instance.weights[i];
        if (w < MinWeight)
            continue;
        if (accumulated == 0.0f) {
            sampleMotion(state.motions[i], time, state.loop, out);
        } else {
            instance.scratch.setBind(skeleton);
            sampleMotion(state.motions[i], time, state.loop, instance.scratch);
            blendPoses(out, instance.scratch, w / (accumulated + w));
        }
        accumulated += w;
    }
}

// The first frames of the state's clips, weighted like evalState
static void evalStateReference(AnimGraphInstance& instance, const CompiledState& state, Pose& out)
{
    const SkeletonData& skeleton = *instance.graph->skeleton;
    if (state.motions.empty()) {
        out.setBind(skeleton);
        return;
    }
    if (!state.tree) {
        out = state.motions[0].binding->reference;
        return;
    }
    blendTreeWeights(state, instance.params, instance.weights);
    float accumulated = 0.0f;
    for (std::size_t i = 0; i < state.motions.size(); ++i) {
        const float w = instance.weights[i];
        if (w < MinWeight)
            continue;
        if (accumulated == 0.0f)
            out = state.motions[i].binding->reference;
        else
            blendPoses(out, state.motions[i].binding->reference, w / (accumulated + w));
        accumulated += w;
    }
}

static bool hasMotion(const CompiledLayer& compiled, int state)
{
    return state >= 0 && !compiled.states[static_cast<std::size_t>(state)].motions.empty();
}

// How much of an upper layer is showing: its empty states (no clip) let the layers below
// through, like Unity's, so a layer can idle in an empty state and blend in for a gesture
static float coverage(const CompiledLayer& compiled, const AnimLayerState& layer)
{
    if (layer.next < 0)
        return hasMotion(compiled, layer.state) ? 1.0f : 0.0f;
    const float b = layer.blend();
    const float source = layer.frozen || hasMotion(compiled, layer.state) ? 1.0f : 0.0f;
    return source * (1.0f - b) + (hasMotion(compiled, layer.next) ? b : 0.0f);
}

// overlay: an upper layer, where an empty side of a transition takes the other side's pose
// (coverage() fades the layer instead)
static void evalLayer(AnimGraphInstance& instance, const CompiledLayer& compiled, AnimLayerState& layer, bool overlay)
{
    const SkeletonData& skeleton = *instance.graph->skeleton;
    if (layer.next < 0) {
        if (layer.state >= 0)
            evalState(instance, compiled.states[static_cast<std::size_t>(layer.state)], layer.time, layer.pose);
        else
            layer.pose.setBind(skeleton);
        layer.posed = true;
        return;
    }
    const bool sourceShows = layer.frozen || !overlay || hasMotion(compiled, layer.state);
    const bool nextShows = !overlay || hasMotion(compiled, layer.next);
    if (layer.frozen)
        layer.pose = layer.frozenPose;
    else if (layer.state >= 0 && sourceShows)
        evalState(instance, compiled.states[static_cast<std::size_t>(layer.state)], layer.time, layer.pose);
    else
        layer.pose.setBind(skeleton);
    if (nextShows) {
        evalState(instance, compiled.states[static_cast<std::size_t>(layer.next)], layer.nextTime, instance.nextPose);
        if (sourceShows)
            blendPoses(layer.pose, instance.nextPose, layer.blend());
        else
            layer.pose = instance.nextPose;
    }
    layer.posed = true;
}

void evaluateGraph(AnimGraphInstance& instance, Pose& out)
{
    if (!instance.graph)
        return;
    const CompiledAnimGraph& graph = *instance.graph;
    const SkeletonData& skeleton = *graph.skeleton;
    if (graph.layers.empty() || instance.layers.empty()) {
        out.setBind(skeleton);
        return;
    }
    evalLayer(instance, graph.layers[0], instance.layers[0], false);
    out = instance.layers[0].pose;
    for (std::size_t li = 1; li < graph.layers.size() && li < instance.layers.size(); ++li) {
        const CompiledLayer& compiled = graph.layers[li];
        AnimLayerState& layer = instance.layers[li];
        if (layer.weight <= 0.0f || compiled.states.empty())
            continue;
        const float weight = layer.weight * coverage(compiled, layer);
        if (weight <= 0.0f) {
            layer.posed = false;  // nothing to freeze from if a transition interrupts now
            continue;
        }
        evalLayer(instance, compiled, layer, true);
        if (compiled.blend == LayerBlend::Override) {
            blendPosesMasked(out, layer.pose, weight, compiled.mask);
            continue;
        }
        // Additive: relative to the first frames of the state that counts most
        int state = layer.state;
        if (layer.next >= 0 && (layer.frozen || layer.blend() >= 0.5f || !hasMotion(compiled, layer.state)))
            state = layer.next;
        if (!hasMotion(compiled, state) && hasMotion(compiled, layer.state))
            state = layer.state;
        if (state < 0)
            instance.reference = layer.pose;
        else
            evalStateReference(instance, compiled.states[static_cast<std::size_t>(state)], instance.reference);
        addPose(out, layer.pose, instance.reference, weight, compiled.mask);
    }
}

// --- Binding and script operations ---

static void applyCommand(AnimGraphInstance& instance, const AnimGraphInstance::Command& c);

// Replaces a queued command with the same effect, so a script setting a parameter every frame
// before the graph exists doesn't grow the queue
static void queue(AnimGraphInstance& instance, const AnimGraphInstance::Command& c)
{
    using Kind = AnimGraphInstance::Command::Kind;
    for (AnimGraphInstance::Command& queued : instance.pending) {
        const bool play = (c.kind == Kind::Play || c.kind == Kind::CrossFade) &&
                          (queued.kind == Kind::Play || queued.kind == Kind::CrossFade) && queued.layer == c.layer;
        const bool param = c.kind == Kind::Param && queued.kind == Kind::Param && queued.hash == c.hash;
        const bool weight = c.kind == Kind::LayerWeight && queued.kind == Kind::LayerWeight && queued.layer == c.layer;
        if (play || param || weight) {
            queued = c;
            return;
        }
    }
    instance.pending.push_back(c);
}

void bindGraph(AnimGraphInstance& instance, std::shared_ptr<const CompiledAnimGraph> graph)
{
    const std::shared_ptr<const CompiledAnimGraph> old = std::move(instance.graph);
    instance.graph = std::move(graph);
    if (!instance.graph) {
        instance.layers.clear();
        return;
    }
    const CompiledAnimGraph& g = *instance.graph;

    std::vector<float> params = g.defaults;
    if (old) {
        for (std::size_t i = 0; i < old->paramHashes.size() && i < instance.params.size(); ++i) {
            if (const int p = g.findParam(old->paramHashes[i]); p >= 0)
                params[static_cast<std::size_t>(p)] = instance.params[i];
        }
    }
    instance.params = std::move(params);

    std::vector<AnimLayerState> layers(g.layers.size());
    for (std::size_t li = 0; li < layers.size(); ++li) {
        AnimLayerState& layer = layers[li];
        layer.weight = g.layers[li].weight;
        if (!old || li >= instance.layers.size() || li >= old->layers.size())
            continue;
        const AnimLayerState& before = instance.layers[li];
        auto same = [&](int state) {
            return state >= 0 && static_cast<std::size_t>(state) < old->layers[li].states.size()
                       ? g.findState(li, old->layers[li].states[static_cast<std::size_t>(state)].hash)
                       : -1;
        };
        layer.weight = before.weight;
        layer.state = same(before.state);
        layer.time = before.time;
        layer.prevTime = before.prevTime;
        layer.fresh = before.fresh;
        layer.pose = before.pose;
        layer.posed = before.posed;
        if (before.next >= 0 && same(before.next) >= 0 && (layer.state >= 0 || before.frozen)) {
            layer.next = same(before.next);
            layer.nextTime = before.nextTime;
            layer.nextPrevTime = before.nextPrevTime;
            layer.nextFresh = before.nextFresh;
            layer.elapsed = before.elapsed;
            layer.duration = before.duration;
            layer.transition = -2;  // its index may mean something else now
            layer.frozen = before.frozen;
            layer.frozenPose = before.frozenPose;
        } else if (layer.state < 0 && before.next >= 0) {
            layer.state = same(before.next);
            layer.time = before.nextTime;
            layer.prevTime = before.nextPrevTime;
        }
    }
    instance.layers = std::move(layers);
    const SkeletonData& skeleton = *g.skeleton;
    instance.scratch.setBind(skeleton);
    instance.nextPose.setBind(skeleton);
    instance.reference.setBind(skeleton);
    for (const AnimGraphInstance::Command& c : instance.pending)
        applyCommand(instance, c);
    instance.pending.clear();
}

void resetGraph(AnimGraphInstance& instance)
{
    if (!instance.graph)
        return;
    instance.params = instance.graph->defaults;
    for (std::size_t li = 0; li < instance.layers.size(); ++li) {
        AnimLayerState& layer = instance.layers[li];
        layer = AnimLayerState{};
        layer.weight = instance.graph->layers[li].weight;
    }
}

static void applyCommand(AnimGraphInstance& instance, const AnimGraphInstance::Command& c)
{
    switch (c.kind) {
    case AnimGraphInstance::Command::Kind::Param: graphSetParam(instance, c.hash, c.value); break;
    case AnimGraphInstance::Command::Kind::Play: graphPlay(instance, c.hash, c.layer, c.value); break;
    case AnimGraphInstance::Command::Kind::CrossFade: graphCrossFade(instance, c.hash, c.value, c.layer); break;
    case AnimGraphInstance::Command::Kind::LayerWeight: graphSetLayerWeight(instance, c.layer, c.value); break;
    }
}

void graphSetParam(AnimGraphInstance& instance, std::uint32_t hash, float value)
{
    if (!instance.graph) {
        queue(instance, {AnimGraphInstance::Command::Kind::Param, hash, 0, value});
        return;
    }
    const int p = instance.graph->findParam(hash);
    if (p >= 0 && static_cast<std::size_t>(p) < instance.params.size())
        instance.params[static_cast<std::size_t>(p)] = value;
}

float graphParam(const AnimGraphInstance& instance, std::uint32_t hash)
{
    if (!instance.graph) {
        for (auto it = instance.pending.rbegin(); it != instance.pending.rend(); ++it) {
            if (it->kind == AnimGraphInstance::Command::Kind::Param && it->hash == hash)
                return it->value;
        }
        return 0.0f;
    }
    const int p = instance.graph->findParam(hash);
    return p >= 0 && static_cast<std::size_t>(p) < instance.params.size() ? instance.params[static_cast<std::size_t>(p)]
                                                                           : 0.0f;
}

void graphPlay(AnimGraphInstance& instance, std::uint32_t state, int layer, float normalizedTime)
{
    if (!instance.graph) {
        queue(instance, {AnimGraphInstance::Command::Kind::Play, state, layer, normalizedTime});
        return;
    }
    const int s = instance.graph->findState(static_cast<std::size_t>(std::max(layer, 0)), state);
    if (s < 0 || layer < 0 || static_cast<std::size_t>(layer) >= instance.layers.size())
        return;
    enterState(instance.layers[static_cast<std::size_t>(layer)], s, normalizedTime);
}

void graphCrossFade(AnimGraphInstance& instance, std::uint32_t state, float duration, int layer)
{
    if (!instance.graph) {
        queue(instance, {AnimGraphInstance::Command::Kind::CrossFade, state, layer, duration});
        return;
    }
    const int s = instance.graph->findState(static_cast<std::size_t>(std::max(layer, 0)), state);
    if (s < 0 || layer < 0 || static_cast<std::size_t>(layer) >= instance.layers.size())
        return;
    AnimLayerState& l = instance.layers[static_cast<std::size_t>(layer)];
    if (l.state < 0 && l.next < 0 && !l.frozen) {
        enterState(l, s, 0.0f);
        return;
    }
    startTransition(l, s, duration, 0.0f, -2, Interruption::None);
}

void graphSetLayerWeight(AnimGraphInstance& instance, int layer, float weight)
{
    if (!instance.graph) {
        queue(instance, {AnimGraphInstance::Command::Kind::LayerWeight, 0, layer, weight});
        return;
    }
    if (layer > 0 && static_cast<std::size_t>(layer) < instance.layers.size())
        instance.layers[static_cast<std::size_t>(layer)].weight = std::clamp(weight, 0.0f, 1.0f);
}
