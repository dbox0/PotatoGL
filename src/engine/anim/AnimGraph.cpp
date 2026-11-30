#include "AnimGraph.h"

#include <entt/core/hashed_string.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>

using json = nlohmann::ordered_json;

static constexpr int GraphVersion = 1;

std::uint32_t animHash(std::string_view name)
{
    return entt::hashed_string::value(name.data(), name.size());
}

int AnimGraph::findParam(std::string_view name) const
{
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (params[i].name == name)
            return static_cast<int>(i);
    }
    return -1;
}

AnimGraph defaultAnimGraph(std::string model)
{
    AnimGraph graph;
    graph.model = std::move(model);
    graph.layers.emplace_back();
    return graph;
}

// --- Names in the file ---

template<typename E>
struct EnumName
{
    E value;
    const char* name;
};

static constexpr EnumName<AnimParamType> ParamTypes[] = {
    {AnimParamType::Float, "float"},
    {AnimParamType::Int, "int"},
    {AnimParamType::Bool, "bool"},
    {AnimParamType::Trigger, "trigger"},
};
static constexpr EnumName<BlendTreeType> TreeTypes[] = {
    {BlendTreeType::Simple1D, "1d"},
    {BlendTreeType::Directional2D, "2dDirectional"},
    {BlendTreeType::Freeform2D, "2dFreeform"},
};
static constexpr EnumName<ConditionMode> Modes[] = {
    {ConditionMode::If, "if"},           {ConditionMode::IfNot, "ifNot"},   {ConditionMode::Greater, "greater"},
    {ConditionMode::Less, "less"},       {ConditionMode::Equals, "equals"}, {ConditionMode::NotEquals, "notEquals"},
};
static constexpr EnumName<Interruption> Interruptions[] = {
    {Interruption::None, "none"},
    {Interruption::Source, "source"},
    {Interruption::Destination, "destination"},
};
static constexpr EnumName<LayerBlend> Blends[] = {
    {LayerBlend::Override, "override"},
    {LayerBlend::Additive, "additive"},
};

template<typename E, std::size_t N>
static const char* nameOf(const EnumName<E> (&names)[N], E value)
{
    for (const auto& n : names) {
        if (n.value == value)
            return n.name;
    }
    return names[0].name;
}

template<typename E, std::size_t N>
static E valueOf(const EnumName<E> (&names)[N], const std::string& name, E fallback)
{
    for (const auto& n : names) {
        if (name == n.name)
            return n.value;
    }
    return fallback;
}

const char* animParamTypeName(AnimParamType type)
{
    switch (type) {
    case AnimParamType::Float: return "Float";
    case AnimParamType::Int: return "Int";
    case AnimParamType::Bool: return "Bool";
    case AnimParamType::Trigger: return "Trigger";
    }
    return "?";
}

const char* conditionModeName(ConditionMode mode)
{
    switch (mode) {
    case ConditionMode::If: return "true";
    case ConditionMode::IfNot: return "false";
    case ConditionMode::Greater: return "Greater";
    case ConditionMode::Less: return "Less";
    case ConditionMode::Equals: return "Equals";
    case ConditionMode::NotEquals: return "NotEqual";
    }
    return "?";
}

const char* blendTreeTypeName(BlendTreeType type)
{
    switch (type) {
    case BlendTreeType::Simple1D: return "1D";
    case BlendTreeType::Directional2D: return "2D Directional";
    case BlendTreeType::Freeform2D: return "2D Freeform";
    }
    return "?";
}

// Shortest decimal that round-trips the float
static double jsonFloat(float f)
{
    if (!std::isfinite(f))
        return 0.0;
    char buffer[32];
    const auto end = std::to_chars(buffer, buffer + sizeof(buffer), f).ptr;
    double d = 0.0;
    std::from_chars(buffer, end, d);
    return d;
}

static json vec2Json(const glm::vec2& v)
{
    return json::array({jsonFloat(v.x), jsonFloat(v.y)});
}

static glm::vec2 vec2From(const json& j, const char* key, glm::vec2 fallback)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array() || it->size() != 2 || !(*it)[0].is_number() || !(*it)[1].is_number())
        return fallback;
    return {(*it)[0].get<float>(), (*it)[1].get<float>()};
}

std::string saveAnimGraphText(const AnimGraph& graph)
{
    json root;
    root["version"] = GraphVersion;
    root["type"] = "animgraph";
    root["model"] = graph.model;
    if (!graph.rootMotionJoint.empty())
        root["rootMotionJoint"] = graph.rootMotionJoint;

    json params = json::array();
    for (const AnimParam& p : graph.params)
        params.push_back(json{{"name", p.name}, {"type", nameOf(ParamTypes, p.type)}, {"default", jsonFloat(p.value)}});
    root["parameters"] = std::move(params);

    json layers = json::array();
    for (const AnimLayer& layer : graph.layers) {
        json l;
        l["name"] = layer.name;
        l["weight"] = jsonFloat(layer.weight);
        l["blending"] = nameOf(Blends, layer.blend);
        l["mask"] = layer.mask;
        const bool hasDefault = layer.defaultState >= 0 && layer.defaultState < static_cast<int>(layer.states.size());
        l["default"] = hasDefault ? layer.states[static_cast<std::size_t>(layer.defaultState)].name : std::string();
        l["entry"] = vec2Json(layer.entryPosition);
        l["anyState"] = vec2Json(layer.anyStatePosition);

        json states = json::array();
        for (const AnimState& state : layer.states) {
            json s;
            s["name"] = state.name;
            s["position"] = vec2Json(state.position);
            s["speed"] = jsonFloat(state.speed);
            if (!state.speedParam.empty())
                s["speedParam"] = state.speedParam;
            s["loop"] = state.loop;
            if (state.blendTree) {
                json tree;
                tree["type"] = nameOf(TreeTypes, state.tree.type);
                tree["x"] = state.tree.paramX;
                if (state.tree.type != BlendTreeType::Simple1D)
                    tree["y"] = state.tree.paramY;
                json children = json::array();
                for (const BlendChild& child : state.tree.children) {
                    json c{{"clip", child.clip}};
                    if (state.tree.type == BlendTreeType::Simple1D)
                        c["threshold"] = jsonFloat(child.position.x);
                    else
                        c["position"] = vec2Json(child.position);
                    c["timeScale"] = jsonFloat(child.timeScale);
                    children.push_back(std::move(c));
                }
                tree["children"] = std::move(children);
                s["blendTree"] = std::move(tree);
            } else {
                s["clip"] = state.clip;
            }
            states.push_back(std::move(s));
        }
        l["states"] = std::move(states);

        auto stateName = [&](int index) {
            return index >= 0 && index < static_cast<int>(layer.states.size())
                       ? layer.states[static_cast<std::size_t>(index)].name
                       : std::string();
        };
        json transitions = json::array();
        for (const AnimTransition& t : layer.transitions) {
            if (t.to < 0 || t.to >= static_cast<int>(layer.states.size()) || t.from >= static_cast<int>(layer.states.size()))
                continue;
            json jt;
            if (t.from >= 0)
                jt["from"] = stateName(t.from);
            jt["to"] = stateName(t.to);
            jt["hasExitTime"] = t.hasExitTime;
            jt["exitTime"] = jsonFloat(t.exitTime);
            jt["duration"] = jsonFloat(t.duration);
            jt["offset"] = jsonFloat(t.offset);
            jt["interruption"] = nameOf(Interruptions, t.interruption);
            if (t.from < 0)
                jt["canTransitionToSelf"] = t.canTransitionToSelf;
            json conditions = json::array();
            for (const AnimCondition& c : t.conditions)
                conditions.push_back(
                    json{{"param", c.param}, {"mode", nameOf(Modes, c.mode)}, {"threshold", jsonFloat(c.threshold)}});
            jt["conditions"] = std::move(conditions);
            transitions.push_back(std::move(jt));
        }
        l["transitions"] = std::move(transitions);
        layers.push_back(std::move(l));
    }
    root["layers"] = std::move(layers);
    return root.dump(2);
}

static bool fail(std::string* error, const std::string& message)
{
    if (error)
        *error = message;
    return false;
}

static float numberOr(const json& j, const char* key, float fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<float>() : fallback;
}

static std::string stringOr(const json& j, const char* key)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

static bool boolOr(const json& j, const char* key, bool fallback)
{
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

static bool loadLayer(const json& l, AnimLayer& layer, std::string* error)
{
    layer.name = stringOr(l, "name");
    if (layer.name.empty())
        layer.name = "Layer";
    layer.weight = std::clamp(numberOr(l, "weight", 1.0f), 0.0f, 1.0f);
    layer.blend = valueOf(Blends, stringOr(l, "blending"), LayerBlend::Override);
    if (const auto mask = l.find("mask"); mask != l.end() && mask->is_array()) {
        for (const json& joint : *mask) {
            if (joint.is_string())
                layer.mask.push_back(joint.get<std::string>());
        }
    }
    layer.entryPosition = vec2From(l, "entry", layer.entryPosition);
    layer.anyStatePosition = vec2From(l, "anyState", layer.anyStatePosition);

    if (const auto states = l.find("states"); states != l.end() && states->is_array()) {
        for (const json& s : *states) {
            if (!s.is_object())
                continue;
            AnimState state;
            state.name = stringOr(s, "name");
            if (state.name.empty())
                return fail(error, "a state of layer '" + layer.name + "' has no name");
            state.position = vec2From(s, "position", state.position);
            state.speed = numberOr(s, "speed", 1.0f);
            state.speedParam = stringOr(s, "speedParam");
            state.loop = boolOr(s, "loop", true);
            if (const auto tree = s.find("blendTree"); tree != s.end() && tree->is_object()) {
                state.blendTree = true;
                state.tree.type = valueOf(TreeTypes, stringOr(*tree, "type"), BlendTreeType::Simple1D);
                state.tree.paramX = stringOr(*tree, "x");
                state.tree.paramY = stringOr(*tree, "y");
                if (const auto children = tree->find("children"); children != tree->end() && children->is_array()) {
                    for (const json& c : *children) {
                        if (!c.is_object())
                            continue;
                        BlendChild child;
                        child.clip = stringOr(c, "clip");
                        if (state.tree.type == BlendTreeType::Simple1D)
                            child.position.x = numberOr(c, "threshold", 0.0f);
                        else
                            child.position = vec2From(c, "position", glm::vec2(0.0f));
                        child.timeScale = numberOr(c, "timeScale", 1.0f);
                        state.tree.children.push_back(std::move(child));
                    }
                }
            } else {
                state.clip = stringOr(s, "clip");
            }
            layer.states.push_back(std::move(state));
        }
    }

    auto stateIndex = [&](const std::string& name) {
        for (std::size_t i = 0; i < layer.states.size(); ++i) {
            if (layer.states[i].name == name)
                return static_cast<int>(i);
        }
        return -1;
    };
    layer.defaultState = layer.states.empty() ? 0 : std::max(stateIndex(stringOr(l, "default")), 0);

    if (const auto transitions = l.find("transitions"); transitions != l.end() && transitions->is_array()) {
        for (const json& jt : *transitions) {
            if (!jt.is_object())
                continue;
            AnimTransition t;
            const std::string from = stringOr(jt, "from"), to = stringOr(jt, "to");
            t.from = jt.contains("from") ? stateIndex(from) : -1;
            t.to = stateIndex(to);
            if (t.to < 0 || (jt.contains("from") && t.from < 0)) {
                std::fprintf(stderr, "Animator graph: transition %s -> %s names a missing state, dropped\n",
                             from.empty() ? "Any State" : from.c_str(), to.c_str());
                continue;
            }
            t.hasExitTime = boolOr(jt, "hasExitTime", false);
            t.exitTime = std::max(numberOr(jt, "exitTime", 0.75f), 0.0f);
            t.duration = std::max(numberOr(jt, "duration", 0.25f), 0.0f);
            t.offset = std::clamp(numberOr(jt, "offset", 0.0f), 0.0f, 1.0f);
            t.interruption = valueOf(Interruptions, stringOr(jt, "interruption"), Interruption::None);
            t.canTransitionToSelf = boolOr(jt, "canTransitionToSelf", false);
            if (const auto conditions = jt.find("conditions"); conditions != jt.end() && conditions->is_array()) {
                for (const json& c : *conditions) {
                    if (!c.is_object())
                        continue;
                    AnimCondition condition;
                    condition.param = stringOr(c, "param");
                    condition.mode = valueOf(Modes, stringOr(c, "mode"), ConditionMode::If);
                    condition.threshold = numberOr(c, "threshold", 0.0f);
                    t.conditions.push_back(std::move(condition));
                }
            }
            layer.transitions.push_back(std::move(t));
        }
    }
    return true;
}

std::optional<AnimGraph> loadAnimGraphText(std::string_view text, std::string* error)
{
    const json root = json::parse(text, nullptr, false);
    if (!root.is_object() || root.value("type", "") != "animgraph") {
        fail(error, "not an .animgraph file");
        return std::nullopt;
    }
    if (root.value("version", 0) > GraphVersion) {
        fail(error, "made by a newer version");
        return std::nullopt;
    }
    AnimGraph graph;
    graph.model = stringOr(root, "model");
    graph.rootMotionJoint = stringOr(root, "rootMotionJoint");
    if (const auto params = root.find("parameters"); params != root.end() && params->is_array()) {
        for (const json& p : *params) {
            if (!p.is_object())
                continue;
            AnimParam param;
            param.name = stringOr(p, "name");
            param.type = valueOf(ParamTypes, stringOr(p, "type"), AnimParamType::Float);
            param.value = numberOr(p, "default", 0.0f);
            if (param.type == AnimParamType::Trigger)
                param.value = 0.0f;
            if (!param.name.empty() && graph.findParam(param.name) < 0)
                graph.params.push_back(std::move(param));
        }
    }
    if (const auto layers = root.find("layers"); layers != root.end() && layers->is_array()) {
        for (const json& l : *layers) {
            if (!l.is_object())
                continue;
            AnimLayer layer;
            if (!loadLayer(l, layer, error))
                return std::nullopt;
            graph.layers.push_back(std::move(layer));
        }
    }
    if (graph.layers.empty())
        graph.layers.emplace_back();
    return graph;
}

void renameAnimParam(AnimGraph& graph, const std::string& from, const std::string& to)
{
    for (AnimParam& p : graph.params) {
        if (p.name == from)
            p.name = to;
    }
    for (AnimLayer& layer : graph.layers) {
        for (AnimState& state : layer.states) {
            if (state.speedParam == from)
                state.speedParam = to;
            if (state.tree.paramX == from)
                state.tree.paramX = to;
            if (state.tree.paramY == from)
                state.tree.paramY = to;
        }
        for (AnimTransition& t : layer.transitions) {
            for (AnimCondition& c : t.conditions) {
                if (c.param == from)
                    c.param = to;
            }
        }
    }
}

void removeAnimState(AnimLayer& layer, int state)
{
    if (state < 0 || state >= static_cast<int>(layer.states.size()))
        return;
    layer.states.erase(layer.states.begin() + state);
    std::erase_if(layer.transitions, [&](const AnimTransition& t) { return t.from == state || t.to == state; });
    for (AnimTransition& t : layer.transitions) {
        if (t.from > state)
            --t.from;
        if (t.to > state)
            --t.to;
    }
    if (layer.defaultState == state)
        layer.defaultState = 0;
    else if (layer.defaultState > state)
        --layer.defaultState;
}

std::string uniqueStateName(const AnimLayer& layer, const std::string& base)
{
    auto taken = [&](const std::string& name) {
        return std::any_of(layer.states.begin(), layer.states.end(), [&](const AnimState& s) { return s.name == name; });
    };
    if (!taken(base))
        return base;
    for (int i = 1;; ++i) {
        std::string name = base + " " + std::to_string(i);
        if (!taken(name))
            return name;
    }
}

std::string uniqueParamName(const AnimGraph& graph, const std::string& base)
{
    if (graph.findParam(base) < 0)
        return base;
    for (int i = 1;; ++i) {
        std::string name = base + " " + std::to_string(i);
        if (graph.findParam(name) < 0)
            return name;
    }
}
