#pragma once

#include "engine/anim/AnimGraph.h"
#include "engine/anim/Clip.h"
#include "engine/anim/Pose.h"
#include "engine/anim/Skeleton.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

// Runtime of Animator Controllers. An AnimGraph compiles once per skeleton into a
// CompiledAnimGraph (names resolved to indices, clips to their data and bindings), shared
// by every Animator using it. Each Animator only keeps an AnimGraphInstance: parameter
// values, the current state and transition of each layer, and a few scratch poses sized
// once, so a frame allocates nothing.
//
// Per layer at most two states are sampled at a time (the one being left and the one
// being entered); an interrupted transition freezes its blended pose instead of keeping a
// third. A blend tree samples only its children with weight.

// A clip's tracks resolved to one skeleton's joints; shared by everything playing that clip
// on that skeleton (AssetCache::clipBinding)
struct ClipBinding
{
    std::vector<std::int16_t> joints;        // per track; -1: the skeleton has no such joint
    std::vector<std::int16_t> trackOfJoint;  // per joint; -1: the clip doesn't animate it
    Pose reference;                          // first frame over the bind pose; what additive layers subtract
};
ClipBinding makeClipBinding(const ClipData& clip, const SkeletonData& skeleton);

// The joint root motion comes from: named, else the hips of a humanoid rig, else the
// shallowest joint one of the clips translates; -1 for an empty skeleton
int rootMotionJoint(const SkeletonData& skeleton, const std::string& name,
                    std::span<const ClipBinding* const> bindings = {}, std::span<const ClipData* const> clips = {});

struct CompiledMotion
{
    std::shared_ptr<const ClipData> clip;
    std::shared_ptr<const ClipBinding> binding;
    glm::vec2 position{0.0f};
    float timeScale = 1.0f;
};

struct CompiledState
{
    std::uint32_t hash = 0;
    bool tree = false;
    BlendTreeType type = BlendTreeType::Simple1D;
    int paramX = -1;
    int paramY = -1;
    int speedParam = -1;
    float speed = 1.0f;
    bool loop = true;
    std::vector<CompiledMotion> motions;  // one for a clip state, none for an empty one
    std::vector<int> order;               // 1D: motions by threshold
    std::vector<int> transitions;         // leaving this state, in priority order
};

struct CompiledCondition
{
    int param = -1;
    ConditionMode mode = ConditionMode::If;
    float threshold = 0.0f;
};

struct CompiledTransition
{
    int from = -1;
    int to = 0;
    std::vector<CompiledCondition> conditions;
    bool hasExitTime = false;
    float exitTime = 0.75f;
    float duration = 0.25f;
    float offset = 0.0f;
    Interruption interruption = Interruption::None;
    bool canTransitionToSelf = false;
};

struct CompiledLayer
{
    float weight = 1.0f;
    LayerBlend blend = LayerBlend::Override;
    std::vector<float> mask;  // per joint; empty: all joints fully
    std::vector<CompiledState> states;
    std::vector<CompiledTransition> transitions;
    std::vector<int> anyState;  // transitions from Any State
    int defaultState = -1;
};

struct CompiledAnimGraph
{
    std::shared_ptr<const AnimGraph> source;
    std::shared_ptr<const SkeletonData> skeleton;
    std::vector<std::uint32_t> paramHashes;
    std::vector<AnimParamType> paramTypes;
    std::vector<float> defaults;
    std::vector<CompiledLayer> layers;
    int rootJoint = -1;

    int findParam(std::uint32_t hash) const;
    int findState(std::size_t layer, std::uint32_t hash) const;
};

using ClipResolver = std::function<std::shared_ptr<const ClipData>(const std::string& ref)>;
using BindingResolver = std::function<std::shared_ptr<const ClipBinding>(const std::shared_ptr<const ClipData>& clip)>;
// Missing clips and parameters warn once here and play as empty / read as 0
std::shared_ptr<const CompiledAnimGraph> compileAnimGraph(std::shared_ptr<const AnimGraph> graph,
                                                          std::shared_ptr<const SkeletonData> skeleton,
                                                          const ClipResolver& clips, const BindingResolver& bindings);

struct AnimLayerState
{
    int state = -1;  // -1 until the first tick enters the default state
    float time = 0.0f;  // normalized: 1 per pass of the motion, keeps growing while looping
    float prevTime = 0.0f;
    bool fresh = true;  // entered since the last tick, so an event at its start time fires
    int next = -1;      // the state being entered, -1 when not in a transition
    float nextTime = 0.0f;
    float nextPrevTime = 0.0f;
    bool nextFresh = true;
    float elapsed = 0.0f;   // seconds into the transition
    float duration = 0.0f;  // seconds the transition takes
    int transition = -1;    // index in the layer's transitions; -2 for crossFade()
    Interruption interruption = Interruption::None;
    bool frozen = false;  // the source is frozenPose: a transition was interrupted
    float weight = 1.0f;
    Pose pose;  // last evaluated output of the layer
    Pose frozenPose;
    bool posed = false;

    // 0..1 through the transition
    float blend() const { return duration > 0.0f ? std::min(elapsed / duration, 1.0f) : 1.0f; }
};

struct AnimGraphInstance
{
    std::shared_ptr<const CompiledAnimGraph> graph;
    std::vector<float> params;
    std::vector<AnimLayerState> layers;
    Pose scratch;
    Pose nextPose;
    Pose reference;
    Pose referenceScratch;
    std::vector<float> weights;

    // What scripts asked for before the graph was bound; bindGraph applies it
    struct Command
    {
        enum class Kind : std::uint8_t
        {
            Param,
            Play,
            CrossFade,
            LayerWeight,
        };
        Kind kind = Kind::Param;
        std::uint32_t hash = 0;
        int layer = 0;
        float value = 0.0f;
    };
    std::vector<Command> pending;
};

// Parameters and the states of layers carry over by name from a graph it had before
void bindGraph(AnimGraphInstance& instance, std::shared_ptr<const CompiledAnimGraph> graph);
// Default states and parameter values again (entering Play)
void resetGraph(AnimGraphInstance& instance);

// Advances every layer's state machine by dt (already scaled by Animator::speed). With
// rootDelta, the base layer's root joint translation over the step, in the root's parent
// space. With events, the clip events passed, from the clips that count most.
void tickGraph(AnimGraphInstance& instance, float dt, glm::vec3* rootDelta, std::vector<const ClipEvent*>* events);
// The pose for the current state of every layer; out is sized like the skeleton
void evaluateGraph(AnimGraphInstance& instance, Pose& out);

// Script operations; before the graph is bound they queue
void graphSetParam(AnimGraphInstance& instance, std::uint32_t hash, float value);
float graphParam(const AnimGraphInstance& instance, std::uint32_t hash);
void graphPlay(AnimGraphInstance& instance, std::uint32_t state, int layer, float normalizedTime);
void graphCrossFade(AnimGraphInstance& instance, std::uint32_t state, float duration, int layer);
void graphSetLayerWeight(AnimGraphInstance& instance, int layer, float weight);

// Blend tree weights per motion for the current parameters, summing to 1
void blendTreeWeights(const CompiledState& state, const std::vector<float>& params, std::vector<float>& weights);
// Seconds one normalized pass of the state takes, at weights (blend trees)
float stateDuration(const CompiledState& state, const std::vector<float>& weights);

// Root translation of one clip between two normalized times (loops counted), in its
// parent's space; zero if the clip doesn't move the joint
glm::vec3 rootDisplacement(const ClipData& clip, const ClipBinding& binding, int rootJoint, float from, float to,
                           bool loop);
// Fires the events of clip between two normalized times into out
void collectEvents(const ClipData& clip, float from, float to, bool loop, bool inclusiveStart,
                   std::vector<const ClipEvent*>& out);
