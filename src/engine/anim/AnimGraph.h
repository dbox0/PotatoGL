#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Animator Controller asset (.animgraph, JSON), like Unity's: parameters, then layers, each
// a state machine whose states play a clip or a blend tree of clips. Scripts set the
// parameters (Animator::setFloat ...), transitions read them. Only data here; the runtime
// lives in AnimGraphPlayer.
//
// Names (parameters, states) are what scripts and transitions use; in the file transitions
// name their states, so the order of states never matters.

// Parameter and state names hash like NamedEvent names: entt::hashed_string
std::uint32_t animHash(std::string_view name);

enum class AnimParamType : std::uint8_t
{
    Float,
    Int,
    Bool,
    Trigger,  // a bool that a transition resets when it fires
};

struct AnimParam
{
    std::string name;
    AnimParamType type = AnimParamType::Float;
    float value = 0.0f;  // default; ints and bools are stored as floats too
};

enum class BlendTreeType : std::uint8_t
{
    Simple1D,       // children on a line by threshold (position.x), the two around the parameter blend
    Directional2D,  // children by direction and speed (polar gradient bands): locomotion
    Freeform2D,     // children anywhere in the plane (cartesian gradient bands)
};

struct BlendChild
{
    std::string clip;
    glm::vec2 position{0.0f};  // 1D: x is the threshold
    float timeScale = 1.0f;
};

struct BlendTree
{
    BlendTreeType type = BlendTreeType::Simple1D;
    std::string paramX;
    std::string paramY;  // 2D only
    std::vector<BlendChild> children;
};

struct AnimState
{
    std::string name;
    bool blendTree = false;
    std::string clip;  // when not a blend tree; empty: an empty state (holds the pose, one second long)
    BlendTree tree;
    float speed = 1.0f;
    std::string speedParam;  // multiplies speed when set (a Float parameter)
    bool loop = true;
    glm::vec2 position{0.0f};  // in the graph editor
};

enum class ConditionMode : std::uint8_t
{
    If,  // bool / trigger is set
    IfNot,
    Greater,
    Less,
    Equals,  // ints
    NotEquals,
};

// What may cut a running transition short, like Unity's Interruption Source
enum class Interruption : std::uint8_t
{
    None,
    Source,       // transitions from the state being left (and Any State)
    Destination,  // transitions from the state being entered (and Any State)
};

struct AnimCondition
{
    std::string param;
    ConditionMode mode = ConditionMode::If;
    float threshold = 0.0f;
};

struct AnimTransition
{
    int from = -1;  // state index, -1: Any State
    int to = 0;
    std::vector<AnimCondition> conditions;  // all must hold
    bool hasExitTime = false;
    float exitTime = 0.75f;  // normalized time of from
    float duration = 0.25f;  // seconds of cross-fade
    float offset = 0.0f;     // normalized time to start to at
    Interruption interruption = Interruption::None;
    bool canTransitionToSelf = false;  // Any State only
};

enum class LayerBlend : std::uint8_t
{
    Override,  // replaces the layers below on the masked joints, by weight
    Additive,  // adds its difference from each clip's first frame
};

struct AnimLayer
{
    std::string name = "Base Layer";
    float weight = 1.0f;  // the base layer always counts fully
    LayerBlend blend = LayerBlend::Override;
    // Joint names the layer affects; empty = every joint
    std::vector<std::string> mask;
    std::vector<AnimState> states;
    std::vector<AnimTransition> transitions;
    int defaultState = 0;
    glm::vec2 entryPosition{-260.0f, 0.0f};
    glm::vec2 anyStatePosition{-260.0f, 90.0f};
};

struct AnimGraph
{
    std::string model;  // what it was made for: clip lists and joint names in the editor
    std::vector<AnimParam> params;
    std::vector<AnimLayer> layers;
    // Root motion is taken from this joint's translation; empty: the hips of a humanoid rig,
    // else the first joint
    std::string rootMotionJoint;

    int findParam(std::string_view name) const;
};

// One base layer, no states
AnimGraph defaultAnimGraph(std::string model = {});

std::string saveAnimGraphText(const AnimGraph& graph);
std::optional<AnimGraph> loadAnimGraphText(std::string_view text, std::string* error = nullptr);

// Editing helpers that keep references consistent
// Every condition, blend tree and speed parameter naming from follows it
void renameAnimParam(AnimGraph& graph, const std::string& from, const std::string& to);
// Also its transitions; transition and default indices follow
void removeAnimState(AnimLayer& layer, int state);
// base, or "base 1", "base 2" ... whichever no state of the layer has
std::string uniqueStateName(const AnimLayer& layer, const std::string& base);
std::string uniqueParamName(const AnimGraph& graph, const std::string& base);

const char* animParamTypeName(AnimParamType type);
const char* conditionModeName(ConditionMode mode);
const char* blendTreeTypeName(BlendTreeType type);
