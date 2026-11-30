#include "AnimatorPanel.h"

#include "editor/AssetOps.h"
#include "editor/DragDrop.h"

#include "engine/anim/AnimAsset.h"
#include "engine/anim/AnimGraphPlayer.h"
#include "engine/anim/Ik.h"
#include "engine/assets/AssetCache.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>

namespace fs = std::filesystem;

namespace
{
constexpr ImU32 GridColor = IM_COL32(255, 255, 255, 14);
constexpr ImU32 GridMajorColor = IM_COL32(255, 255, 255, 30);
constexpr ImU32 NodeColor = IM_COL32(72, 74, 80, 255);
constexpr ImU32 DefaultNodeColor = IM_COL32(196, 112, 40, 255);
constexpr ImU32 EntryColor = IM_COL32(60, 140, 70, 255);
constexpr ImU32 AnyStateColor = IM_COL32(50, 140, 150, 255);
constexpr ImU32 SelectedColor = IM_COL32(90, 170, 255, 255);
constexpr ImU32 LiveColor = IM_COL32(70, 150, 255, 255);
constexpr ImU32 ArrowColor = IM_COL32(220, 220, 220, 200);
constexpr ImU32 DefaultArrowColor = IM_COL32(230, 140, 50, 230);
constexpr int EntryNode = -1;
constexpr int AnyStateNode = -2;
constexpr int NoNode = -3;

std::string clipLabel(const std::string& ref)
{
    if (ref.empty())
        return "None";
    const std::size_t hash = ref.find('#');
    return hash == std::string::npos ? fs::path(ref).stem().string() : ref.substr(hash + 1);
}

float distanceToSegment(glm::vec2 p, glm::vec2 a, glm::vec2 b)
{
    const glm::vec2 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    const float t = len2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t));
}

ImVec2 im(glm::vec2 v)
{
    return ImVec2(v.x, v.y);
}

// The line a transition is drawn on: between the node centres, moved to the right of its
// direction so the two directions of a pair don't overlap
std::pair<glm::vec2, glm::vec2> arrowLine(glm::vec2 a, glm::vec2 b, float zoom)
{
    const glm::vec2 d = b - a;
    const float len = glm::length(d);
    if (len < 1e-3f)
        return {a, b};
    const glm::vec2 side = glm::vec2(-d.y, d.x) / len * (6.0f * zoom);
    return {a + side, b + side};
}

void drawArrowHead(ImDrawList* dl, glm::vec2 at, glm::vec2 dir, float size, ImU32 color)
{
    const glm::vec2 side(-dir.y, dir.x);
    dl->AddTriangleFilled(im(at + dir * size), im(at - dir * size * 0.6f + side * size * 0.8f),
                          im(at - dir * size * 0.6f - side * size * 0.8f), color);
}

// Positions of the children for the blend tree's weights; no clips needed for those
CompiledState weightState(const AnimGraph& graph, const AnimState& state)
{
    CompiledState s;
    s.tree = true;
    s.type = state.tree.type;
    s.paramX = graph.findParam(state.tree.paramX);
    s.paramY = graph.findParam(state.tree.paramY);
    for (const BlendChild& child : state.tree.children) {
        CompiledMotion m;
        m.position = child.position;
        s.motions.push_back(m);
        s.order.push_back(static_cast<int>(s.order.size()));
    }
    std::stable_sort(s.order.begin(), s.order.end(), [&](int a, int b) {
        return s.motions[static_cast<std::size_t>(a)].position.x < s.motions[static_cast<std::size_t>(b)].position.x;
    });
    return s;
}

// Conditions a parameter type allows
std::vector<ConditionMode> modesFor(AnimParamType type)
{
    switch (type) {
    case AnimParamType::Float: return {ConditionMode::Greater, ConditionMode::Less};
    case AnimParamType::Int:
        return {ConditionMode::Greater, ConditionMode::Less, ConditionMode::Equals, ConditionMode::NotEquals};
    case AnimParamType::Bool: return {ConditionMode::If, ConditionMode::IfNot};
    case AnimParamType::Trigger: return {ConditionMode::If};
    }
    return {};
}
}  // namespace

// One step of the window's own history: the whole graph before and after
class AnimatorGraphCommand final : public EditCommand
{
private:
    std::function<void(const AnimGraph&)> m_restore;
    std::string m_name;
    AnimGraph m_before;
    AnimGraph m_after;

public:
    AnimatorGraphCommand(std::function<void(const AnimGraph&)> restore, std::string name, AnimGraph before,
                         AnimGraph after)
        : m_restore(std::move(restore)), m_name(std::move(name)), m_before(std::move(before)), m_after(std::move(after))
    {
    }
    bool undo(EditContext&) override
    {
        m_restore(m_before);
        return true;
    }
    bool redo(EditContext&) override
    {
        m_restore(m_after);
        return true;
    }
    std::string name() const override { return m_name; }
};

AnimatorPanel::AnimatorPanel() = default;
AnimatorPanel::~AnimatorPanel() = default;

bool AnimatorPanel::open(AssetCache& assets, const std::string& ref, std::string* error)
{
    const auto text = assetops::readText(assetops::fromRef(ref));
    std::string problem;
    std::optional<AnimGraph> graph = text ? loadAnimGraphText(*text, &problem) : std::nullopt;
    if (!graph) {
        if (error)
            *error = text ? problem : "can't read it";
        return false;
    }
    if (m_ref != ref) {
        m_history.clear();
        m_layer = 0;
        m_selected = Selected::None;
        m_selection = -1;
        m_frameRequested = true;
    }
    m_assets = &assets;
    m_ref = ref;
    m_graph = std::move(*graph);
    m_committed = m_graph;
    m_appliedText = saveAnimGraphText(m_graph);
    m_pendingCommit = false;
    m_clipsDirty = true;
    m_linkFrom = NoNode;
    m_dragNode = NoNode;
    focus();
    return true;
}

void AnimatorPanel::close()
{
    m_ref.clear();
    m_graph = AnimGraph{};
    m_committed = m_graph;
    m_history.clear();
    m_skeleton.reset();
    m_skeletonModel.clear();
    m_clips.clear();
    m_selected = Selected::None;
}

std::optional<std::string> AnimatorPanel::createAsset(const std::string& dirRef, const std::string& model,
                                                      std::string* error)
{
    const std::string stem = model.empty() ? std::string("New Animator") : fs::path(model).stem().string();
    const fs::path path = assetops::uniquePath(assetops::fromRef(dirRef), stem, ".animgraph");
    if (!assetops::writeText(path, saveAnimGraphText(defaultAnimGraph(model)) + "\n", error))
        return std::nullopt;
    return assetops::toRef(path);
}

void AnimatorPanel::onAssetMoved(const std::string& from, const std::string& to)
{
    if (m_ref.empty())
        return;
    // The editor rewrote the references in the file; reload it, keeping the history's place
    if (pathIsUnder(m_ref, from))
        m_ref = rebasePath(m_ref, from, to);
    if (const auto text = assetops::readText(assetops::fromRef(m_ref))) {
        if (std::optional<AnimGraph> graph = loadAnimGraphText(*text)) {
            m_graph = std::move(*graph);
            m_committed = m_graph;
            m_appliedText = saveAnimGraphText(m_graph);
            m_history.clear();  // its snapshots name the old paths
        }
    }
    m_clipsDirty = true;
}

void AnimatorPanel::onAssetDeleted(const std::string& ref)
{
    if (!m_ref.empty() && pathIsUnder(m_ref, ref))
        close();
    m_clipsDirty = true;
}

// The model's clips, then .anim files made for its skeleton
void AnimatorPanel::reloadClips()
{
    m_clipsDirty = false;
    m_clips.clear();
    m_skeletonModel = m_graph.model;
    m_skeleton = m_graph.model.empty() ? nullptr : m_assets->skeleton(m_graph.model);
    if (!m_skeleton)
        return;
    m_clips = m_assets->clipRefs(m_graph.model);
    const std::uint32_t hash = skeletonHash(*m_skeleton);
    for (const std::string& ref : assetops::findAssets(AssetKind::Animation)) {
        const auto text = assetops::readText(assetops::fromRef(ref));
        const std::optional<AnimHeader> header = text ? readAnimHeader(*text) : std::nullopt;
        if (header && header->skeletonHash == hash)
            m_clips.push_back(ref);
    }
}

AnimLayer* AnimatorPanel::layer()
{
    if (m_graph.layers.empty())
        m_graph.layers.emplace_back();
    m_layer = std::clamp(m_layer, 0, static_cast<int>(m_graph.layers.size()) - 1);
    return &m_graph.layers[static_cast<std::size_t>(m_layer)];
}

void AnimatorPanel::select(Selected kind, int index)
{
    m_selected = kind;
    m_selection = index;
}

// Hands the graph to the AssetCache, so the Animators using it rebind
void AnimatorPanel::apply()
{
    if (m_ref.empty() || !m_assets)
        return;
    m_assets->setAnimGraph(m_ref, std::make_shared<const AnimGraph>(m_graph));
    m_appliedText = saveAnimGraphText(m_graph);
}

void AnimatorPanel::writeFile()
{
    std::string error;
    if (!assetops::writeText(assetops::fromRef(m_ref), saveAnimGraphText(m_graph) + "\n", &error))
        m_requests.errors.push_back("Can't save " + assetops::displayPath(m_ref) + ": " + error);
}

// Changes made this frame go live; once nothing is held any more they are saved and
// become one undo step
void AnimatorPanel::endFrame()
{
    if (m_ref.empty())
        return;
    const std::string text = saveAnimGraphText(m_graph);
    if (text != m_appliedText) {
        apply();
        m_pendingCommit = true;
    }
    if (m_pendingCommit && !ImGui::IsAnyItemActive() && m_dragNode == NoNode) {
        m_pendingCommit = false;
        writeFile();
        auto restore = [this](const AnimGraph& graph) {
            m_graph = graph;
            m_committed = graph;
            apply();
            writeFile();
            m_pendingCommit = false;
        };
        m_history.push(std::make_unique<AnimatorGraphCommand>(restore, m_editName.empty() ? "Edit Animator" : m_editName,
                                                              m_committed, m_graph));
        m_committed = m_graph;
        m_editName.clear();
    } else if (!m_pendingCommit && !ImGui::IsAnyItemActive() && m_dragNode == NoNode) {
        m_editName.clear();  // named, but nothing changed (a click on a state)
    }
}

void AnimatorPanel::draw(const char* window, AssetCache& assets, const ComponentRegistry& components, Scene& scene,
                         Animator* live, const std::string& liveName)
{
    m_assets = &assets;
    m_components = &components;
    m_scene = &scene;
    m_live = live && live->graph.graph && !m_ref.empty() && live->controller == m_ref ? live : nullptr;
    m_liveName = liveName;
    m_focused = false;
    if (!m_open)
        return;
    if (m_focusRequested) {
        ImGui::SetNextWindowFocus();
        m_focusRequested = false;
    }
    ImGui::SetNextWindowSize(ImVec2(1000.0f, 520.0f), ImGuiCond_FirstUseEver);
    const std::string title = m_ref.empty() ? std::string("Animator") : "Animator - " + fs::path(m_ref).stem().string();
    const std::string name = title + "###" + window;
    if (!ImGui::Begin(name.c_str(), &m_open)) {
        ImGui::End();
        return;
    }
    m_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (m_ref.empty()) {
        ImGui::TextDisabled("No Animator Controller open.");
        ImGui::TextDisabled("Double-click an .animgraph in the Project view, or create one with Create > Animator Controller.");
        ImGui::End();
        return;
    }
    if (m_clipsDirty || m_skeletonModel != m_graph.model)
        reloadClips();

    drawToolbar();
    const float leftWidth = 230.0f, rightWidth = 300.0f;
    if (ImGui::BeginChild("##left", ImVec2(leftWidth, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
        if (ImGui::BeginTabBar("##leftTabs")) {
            if (ImGui::BeginTabItem("Parameters")) {
                drawParameters();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Layers")) {
                drawLayers();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    const float graphWidth = std::max(ImGui::GetContentRegionAvail().x - rightWidth - ImGui::GetStyle().ItemSpacing.x, 100.0f);
    if (ImGui::BeginChild("##graph", ImVec2(graphWidth, 0.0f), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        drawGraph();
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("##inspector", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders))
        drawInspector();
    ImGui::EndChild();
    handleShortcuts();
    ImGui::End();
    endFrame();
}

void AnimatorPanel::drawToolbar()
{
    AnimLayer& current = *layer();
    ImGui::TextUnformatted(assetops::displayPath(m_ref).c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Show"))
        m_requests.ping = m_ref;
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::BeginCombo("Layer", current.name.c_str())) {
        for (std::size_t i = 0; i < m_graph.layers.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(m_graph.layers[i].name.c_str(), static_cast<int>(i) == m_layer)) {
                m_layer = static_cast<int>(i);
                select(Selected::None, -1);
                m_frameRequested = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    // The model clips come from and joint masks name
    std::string model = m_graph.model;
    ImGui::SetNextItemWidth(200.0f);
    const std::string shown = model.empty() ? std::string("None (Model)") : fs::path(model).filename().string();
    if (ImGui::BeginCombo("Model", shown.c_str())) {
        if (ImGui::Selectable("None", model.empty()))
            model.clear();
        for (const std::string& ref : assetops::findAssets(AssetKind::Model)) {
            if (ImGui::Selectable(assetops::displayPath(ref).c_str(), ref == model))
                model = ref;
        }
        ImGui::EndCombo();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const char* ref = acceptAssetDrop({AssetKind::Model}))
            model = ref;
        ImGui::EndDragDropTarget();
    }
    ImGui::SetItemTooltip("The skinned model this controller is for: its clips and joints are offered here");
    if (model != m_graph.model) {
        edit("Set Model");
        m_graph.model = model;
        m_clipsDirty = true;
    }
    if (!m_graph.model.empty() && !m_skeleton) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "has no skeleton");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_skeleton);
    if (ImGui::SmallButton("Preview in Viewer"))
        m_requests.previewInViewer = m_ref;
    ImGui::SetItemTooltip("Play this controller on its model in the Animation Viewer");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (m_live)
        ImGui::TextColored(ImVec4(0.4f, 0.7f, 1.0f, 1.0f), "Live: %s", m_liveName.c_str());
    else
        ImGui::TextDisabled("Select an object playing this controller to see it live");
}

// --- Parameters ---

void AnimatorPanel::drawParameters()
{
    if (ImGui::SmallButton("+"))
        ImGui::OpenPopup("##addParam");
    ImGui::SetItemTooltip("Add a parameter");
    if (ImGui::BeginPopup("##addParam")) {
        for (const AnimParamType type : {AnimParamType::Float, AnimParamType::Int, AnimParamType::Bool, AnimParamType::Trigger}) {
            if (ImGui::MenuItem(animParamTypeName(type))) {
                edit("Add Parameter");
                AnimParam param;
                param.name = uniqueParamName(m_graph, std::string("New ") + animParamTypeName(type));
                param.type = type;
                m_graph.params.push_back(std::move(param));
            }
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::TextDisabled(m_live ? "live values" : "defaults");
    ImGui::Separator();
    int removeAt = -1;
    for (std::size_t i = 0; i < m_graph.params.size(); ++i) {
        AnimParam& param = m_graph.params[i];
        ImGui::PushID(static_cast<int>(i));
        // Name: renamed when let go, so conditions follow once
        const float valueWidth = 70.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - valueWidth - ImGui::GetStyle().ItemSpacing.x);
        char buffer[128];
        std::snprintf(buffer, sizeof(buffer), "%s", param.name.c_str());
        if (ImGui::InputText("##name", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
            const std::string to = buffer;
            if (!to.empty() && to != param.name && m_graph.findParam(to) < 0) {
                edit("Rename Parameter");
                renameAnimParam(m_graph, param.name, to);
            }
        }
        ImGui::SetItemTooltip("%s. Enter renames it, and the conditions using it.", animParamTypeName(param.type));
        if (ImGui::BeginPopupContextItem("##paramMenu")) {
            if (ImGui::MenuItem("Delete"))
                removeAt = static_cast<int>(i);
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(valueWidth);
        // Live: the Animator's value; it isn't saved
        float* value = &param.value;
        if (m_live) {
            const int p = m_live->graph.graph->findParam(animHash(param.name));
            if (p >= 0 && static_cast<std::size_t>(p) < m_live->graph.params.size())
                value = &m_live->graph.params[static_cast<std::size_t>(p)];
        }
        switch (param.type) {
        case AnimParamType::Float:
            ImGui::DragFloat("##value", value, 0.01f, 0.0f, 0.0f, "%.2f");
            break;
        case AnimParamType::Int: {
            int v = static_cast<int>(std::lround(*value));
            if (ImGui::DragInt("##value", &v, 0.1f))
                *value = static_cast<float>(v);
            break;
        }
        case AnimParamType::Bool: {
            bool v = *value > 0.5f;
            if (ImGui::Checkbox("##value", &v))
                *value = v ? 1.0f : 0.0f;
            break;
        }
        case AnimParamType::Trigger:
            if (m_live) {
                if (ImGui::RadioButton("##value", *value > 0.5f))
                    *value = *value > 0.5f ? 0.0f : 1.0f;
                ImGui::SetItemTooltip("Set the trigger");
            } else {
                ImGui::TextDisabled("trigger");
            }
            break;
        }
        ImGui::PopID();
    }
    if (removeAt >= 0) {
        edit("Delete Parameter");
        m_graph.params.erase(m_graph.params.begin() + removeAt);
    }
    if (m_graph.params.empty())
        ImGui::TextDisabled("No parameters. Scripts set them:\nanimator.setFloat(\"Speed\", v)");
}

// --- Layers ---

void AnimatorPanel::drawLayers()
{
    if (ImGui::SmallButton("+")) {
        edit("Add Layer");
        AnimLayer added;
        added.name = "New Layer";
        m_graph.layers.push_back(std::move(added));
        m_layer = static_cast<int>(m_graph.layers.size()) - 1;
        select(Selected::None, -1);
    }
    ImGui::SetItemTooltip("Add a layer: it plays over the ones above, on its masked joints");
    ImGui::Separator();
    int removeAt = -1;
    for (std::size_t i = 0; i < m_graph.layers.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(m_graph.layers[i].name.c_str(), static_cast<int>(i) == m_layer)) {
            m_layer = static_cast<int>(i);
            select(Selected::None, -1);
            m_frameRequested = true;
        }
        if (i > 0 && ImGui::BeginPopupContextItem("##layerMenu")) {
            if (ImGui::MenuItem("Delete"))
                removeAt = static_cast<int>(i);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (removeAt > 0) {
        edit("Delete Layer");
        m_graph.layers.erase(m_graph.layers.begin() + removeAt);
        m_layer = std::min(m_layer, static_cast<int>(m_graph.layers.size()) - 1);
        select(Selected::None, -1);
    }

    AnimLayer& current = *layer();
    ImGui::SeparatorText("Layer");
    char name[128];
    std::snprintf(name, sizeof(name), "%s", current.name.c_str());
    if (ImGui::InputText("Name", name, sizeof(name)) && name[0]) {
        edit("Rename Layer");
        current.name = name;
    }
    if (m_layer == 0) {
        ImGui::TextDisabled("The base layer always plays fully");
        return;
    }
    ImGui::DragFloat("Weight", &current.weight, 0.01f, 0.0f, 1.0f, "%.2f");
    current.weight = std::clamp(current.weight, 0.0f, 1.0f);
    ImGui::SetItemTooltip("Default; scripts change it with setLayerWeight()");
    int blend = static_cast<int>(current.blend);
    if (ImGui::Combo("Blending", &blend, "Override\0Additive\0")) {
        edit("Layer Blending");
        current.blend = static_cast<LayerBlend>(blend);
    }
    ImGui::SetItemTooltip("Override replaces the layers below; Additive adds its clips' change from their first frame");
    const std::string maskLabel = current.mask.empty() ? std::string("Mask: all joints")
                                                       : "Mask: " + std::to_string(current.mask.size()) + " joints";
    if (ImGui::Button(maskLabel.c_str(), ImVec2(-1.0f, 0.0f)))
        ImGui::OpenPopup("##mask");
    drawMaskPopup(current);
    if (m_live) {
        if (static_cast<std::size_t>(m_layer) < m_live->graph.layers.size())
            ImGui::SliderFloat("Live Weight", &m_live->graph.layers[static_cast<std::size_t>(m_layer)].weight, 0.0f, 1.0f);
    }
}

void AnimatorPanel::drawMaskPopup(AnimLayer& current)
{
    ImGui::SetNextWindowSize(ImVec2(320.0f, 420.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopup("##mask"))
        return;
    if (!m_skeleton) {
        ImGui::TextDisabled("Set the controller's model to pick joints");
        ImGui::EndPopup();
        return;
    }
    const SkeletonData& skeleton = *m_skeleton;
    std::vector<std::vector<int>> children(skeleton.jointCount());
    for (std::size_t j = 0; j < skeleton.jointCount(); ++j) {
        if (skeleton.parents[j] >= 0)
            children[static_cast<std::size_t>(skeleton.parents[j])].push_back(static_cast<int>(j));
    }
    auto inMask = [&](const std::string& n) { return std::find(current.mask.begin(), current.mask.end(), n) != current.mask.end(); };
    auto setJoint = [&](int j, bool on) {
        const std::string& n = skeleton.names[static_cast<std::size_t>(j)];
        if (on && !inMask(n))
            current.mask.push_back(n);
        else if (!on)
            std::erase(current.mask, n);
    };
    std::function<void(int, bool)> setSubtree = [&](int j, bool on) {
        setJoint(j, on);
        for (const int c : children[static_cast<std::size_t>(j)])
            setSubtree(c, on);
    };

    if (ImGui::SmallButton("All")) {
        edit("Mask");
        current.mask.clear();
    }
    ImGui::SetItemTooltip("An empty mask is every joint");
    ImGui::SameLine();
    const HumanoidRig rig = detectHumanoid(skeleton);
    ImGui::BeginDisabled(rig.hips < 0);
    if (ImGui::SmallButton("Upper Body")) {
        edit("Mask");
        current.mask.clear();
        setSubtree(rig.hips, true);
        setJoint(rig.hips, false);
        for (const IkLimb& limb : rig.limbs) {
            if (limb.kind == IkLimb::Kind::Leg)
                setSubtree(limb.root, false);
        }
    }
    ImGui::SetItemTooltip("Everything above the hips (humanoid rigs)");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("right click: with children");
    ImGui::Separator();
    if (ImGui::BeginChild("##joints", ImVec2(0.0f, 0.0f))) {
        std::function<void(int)> row = [&](int j) {
            ImGui::PushID(j);
            const std::string& n = skeleton.names[static_cast<std::size_t>(j)];
            bool on = current.mask.empty() || inMask(n);
            const bool hasChildren = !children[static_cast<std::size_t>(j)].empty();
            const bool open = ImGui::TreeNodeEx("##node", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                                              (hasChildren ? 0 : ImGuiTreeNodeFlags_Leaf),
                                                "%s", "");
            ImGui::SameLine();
            if (ImGui::Checkbox(n.c_str(), &on)) {
                edit("Mask");
                if (current.mask.empty()) {  // from "all": every joint but this one
                    for (std::size_t k = 0; k < skeleton.jointCount(); ++k)
                        setJoint(static_cast<int>(k), true);
                    setJoint(j, false);
                } else {
                    setJoint(j, on);
                }
            }
            if (ImGui::BeginPopupContextItem("##sub")) {
                if (ImGui::MenuItem("Check with children")) {
                    edit("Mask");
                    setSubtree(j, true);
                }
                if (ImGui::MenuItem("Uncheck with children")) {
                    edit("Mask");
                    if (current.mask.empty()) {
                        for (std::size_t k = 0; k < skeleton.jointCount(); ++k)
                            setJoint(static_cast<int>(k), true);
                    }
                    setSubtree(j, false);
                }
                ImGui::EndPopup();
            }
            if (open) {
                for (const int c : children[static_cast<std::size_t>(j)])
                    row(c);
                ImGui::TreePop();
            }
            ImGui::PopID();
        };
        for (std::size_t j = 0; j < skeleton.jointCount(); ++j) {
            if (skeleton.parents[j] < 0)
                row(static_cast<int>(j));
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();
}

// --- Graph ---

glm::vec2 AnimatorPanel::nodeSize() const
{
    return glm::vec2(170.0f, 42.0f);
}

glm::vec2 AnimatorPanel::nodePosition(int node) const
{
    const AnimLayer& l = m_graph.layers[static_cast<std::size_t>(m_layer)];
    if (node == EntryNode)
        return l.entryPosition;
    if (node == AnyStateNode)
        return l.anyStatePosition;
    return l.states[static_cast<std::size_t>(node)].position;
}

int AnimatorPanel::nodeAt(glm::vec2 view) const
{
    const AnimLayer& l = m_graph.layers[static_cast<std::size_t>(m_layer)];
    const glm::vec2 half = nodeSize() * 0.5f * m_zoom;
    auto inside = [&](glm::vec2 centre) {
        const glm::vec2 c = toView(centre);
        return std::abs(view.x - c.x) <= half.x && std::abs(view.y - c.y) <= half.y;
    };
    for (int i = static_cast<int>(l.states.size()) - 1; i >= 0; --i) {
        if (inside(l.states[static_cast<std::size_t>(i)].position))
            return i;
    }
    if (inside(l.anyStatePosition))
        return AnyStateNode;
    if (inside(l.entryPosition))
        return EntryNode;
    return NoNode;
}

int AnimatorPanel::transitionAt(glm::vec2 view) const
{
    const AnimLayer& l = m_graph.layers[static_cast<std::size_t>(m_layer)];
    for (std::size_t i = 0; i < l.transitions.size(); ++i) {
        const AnimTransition& t = l.transitions[i];
        if (t.to < 0 || t.to >= static_cast<int>(l.states.size()) || t.from >= static_cast<int>(l.states.size()))
            continue;
        const glm::vec2 a = toView(nodePosition(t.from >= 0 ? t.from : AnyStateNode));
        const glm::vec2 b = toView(nodePosition(t.to));
        if (t.from == t.to) {
            const glm::vec2 c = a + glm::vec2(nodeSize().x * 0.5f, -nodeSize().y * 0.5f) * m_zoom;
            if (std::abs(glm::length(view - c) - 12.0f * m_zoom) < 5.0f)
                return static_cast<int>(i);
            continue;
        }
        const auto [p, q] = arrowLine(a, b, m_zoom);
        if (distanceToSegment(view, p, q) < 6.0f)
            return static_cast<int>(i);
    }
    return -1;
}

void AnimatorPanel::frameAll()
{
    const AnimLayer& l = *layer();
    glm::vec2 lo = glm::min(l.entryPosition, l.anyStatePosition), hi = glm::max(l.entryPosition, l.anyStatePosition);
    for (const AnimState& s : l.states) {
        lo = glm::min(lo, s.position);
        hi = glm::max(hi, s.position);
    }
    lo -= nodeSize();
    hi += nodeSize();
    const glm::vec2 size = hi - lo;
    m_zoom = std::clamp(std::min(m_viewSize.x / size.x, m_viewSize.y / size.y), 0.4f, 1.0f);
    m_scroll = m_viewSize / (2.0f * m_zoom) - (lo + hi) * 0.5f;
}

int AnimatorPanel::addState(const std::string& name, glm::vec2 position)
{
    AnimLayer& l = *layer();
    AnimState state;
    state.name = uniqueStateName(l, name.empty() ? std::string("New State") : name);
    state.position = position;
    l.states.push_back(std::move(state));
    const int index = static_cast<int>(l.states.size()) - 1;
    if (l.states.size() == 1)
        l.defaultState = 0;
    select(Selected::State, index);
    return index;
}

void AnimatorPanel::drawGraph()
{
    AnimLayer& l = *layer();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    m_viewPos = glm::vec2(origin.x, origin.y);
    m_viewSize = glm::vec2(std::max(avail.x, 50.0f), std::max(avail.y, 50.0f));
    if (m_frameRequested) {
        frameAll();
        m_frameRequested = false;
    }
    ImGui::InvisibleButton("##canvas", im(m_viewSize),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);

    // .anim files dropped make states
    if (ImGui::BeginDragDropTarget()) {
        if (const char* ref = acceptAssetDrop({AssetKind::Animation})) {
            edit("Add State");
            const int s = addState(clipLabel(ref), toGraph(mouse));
            l.states[static_cast<std::size_t>(s)].clip = ref;
        }
        ImGui::EndDragDropTarget();
    }

    // Pan and zoom
    if (hovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) || (io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left))))
        m_panning = true;
    if (m_panning) {
        m_scroll += glm::vec2(io.MouseDelta.x, io.MouseDelta.y) / m_zoom;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
            m_panning = false;
    }
    if (hovered && io.MouseWheel != 0.0f) {
        const glm::vec2 before = toGraph(mouse);
        m_zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), 0.3f, 2.0f);
        m_scroll += toGraph(mouse) - before;
    }

    dl->PushClipRect(origin, im(m_viewPos + m_viewSize), true);
    dl->AddRectFilled(origin, im(m_viewPos + m_viewSize), IM_COL32(32, 33, 36, 255));
    const float step = 20.0f * m_zoom;
    if (step > 4.0f) {
        const glm::vec2 offset = glm::mod(m_scroll * m_zoom, glm::vec2(step));
        int index = 0;
        const int major = static_cast<int>(std::floor(m_scroll.x * m_zoom / step));
        for (float x = offset.x; x < m_viewSize.x; x += step, ++index)
            dl->AddLine(ImVec2(origin.x + x, origin.y), ImVec2(origin.x + x, origin.y + m_viewSize.y),
                        (index - major) % 5 == 0 ? GridMajorColor : GridColor);
        index = 0;
        const int majorY = static_cast<int>(std::floor(m_scroll.y * m_zoom / step));
        for (float y = offset.y; y < m_viewSize.y; y += step, ++index)
            dl->AddLine(ImVec2(origin.x, origin.y + y), ImVec2(origin.x + m_viewSize.x, origin.y + y),
                        (index - majorY) % 5 == 0 ? GridMajorColor : GridColor);
    }

    // Live state of this layer
    const AnimLayerState* live = nullptr;
    if (m_live && static_cast<std::size_t>(m_layer) < m_live->graph.layers.size() && m_live->graph.graph &&
        static_cast<std::size_t>(m_layer) < m_live->graph.graph->layers.size() &&
        m_live->graph.graph->layers[static_cast<std::size_t>(m_layer)].states.size() == l.states.size())
        live = &m_live->graph.layers[static_cast<std::size_t>(m_layer)];

    // Transitions: one arrow per pair of states, three heads if there are several
    std::map<std::pair<int, int>, int> pairs;
    for (const AnimTransition& t : l.transitions)
        ++pairs[{t.from >= 0 ? t.from : AnyStateNode, t.to}];
    for (const auto& [pair, count] : pairs) {
        const auto [from, to] = pair;
        if (to < 0 || to >= static_cast<int>(l.states.size()) || from >= static_cast<int>(l.states.size()))
            continue;
        bool selected = false;
        bool active = false;
        if (m_selected == Selected::Transition && m_selection >= 0 && m_selection < static_cast<int>(l.transitions.size())) {
            const AnimTransition& t = l.transitions[static_cast<std::size_t>(m_selection)];
            selected = (t.from >= 0 ? t.from : AnyStateNode) == from && t.to == to;
        }
        if (live && live->next == to && live->transition >= 0 && live->transition < static_cast<int>(l.transitions.size())) {
            // Compiled transitions skip invalid ones, so match by end points instead of index
            active = (live->state == from || (from == AnyStateNode)) && live->next == to;
        }
        const ImU32 color = selected ? SelectedColor : active ? LiveColor : ArrowColor;
        const glm::vec2 a = toView(nodePosition(from)), b = toView(nodePosition(to));
        if (from == to) {
            const glm::vec2 c = a + glm::vec2(nodeSize().x * 0.5f, -nodeSize().y * 0.5f) * m_zoom;
            dl->AddCircle(im(c), 12.0f * m_zoom, color, 0, 2.0f);
            drawArrowHead(dl, c + glm::vec2(0.0f, 12.0f * m_zoom), glm::vec2(-1.0f, 0.0f), 5.0f * m_zoom, color);
            continue;
        }
        const auto [p, q] = arrowLine(a, b, m_zoom);
        dl->AddLine(im(p), im(q), color, selected ? 2.5f : 1.8f);
        const glm::vec2 dir = glm::length(q - p) > 1e-3f ? glm::normalize(q - p) : glm::vec2(1.0f, 0.0f);
        const glm::vec2 mid = (p + q) * 0.5f;
        const float head = 6.0f * m_zoom;
        if (count > 1) {
            for (int k = -1; k <= 1; ++k)
                drawArrowHead(dl, mid + dir * (static_cast<float>(k) * head * 1.6f), dir, head, color);
        } else {
            drawArrowHead(dl, mid, dir, head, color);
        }
    }
    // Entry to the default state
    if (!l.states.empty()) {
        const int def = std::clamp(l.defaultState, 0, static_cast<int>(l.states.size()) - 1);
        const glm::vec2 a = toView(l.entryPosition), b = toView(l.states[static_cast<std::size_t>(def)].position);
        dl->AddLine(im(a), im(b), DefaultArrowColor, 1.8f);
        if (glm::length(b - a) > 1e-3f)
            drawArrowHead(dl, (a + b) * 0.5f, glm::normalize(b - a), 6.0f * m_zoom, DefaultArrowColor);
    }
    // A transition being made follows the mouse
    if (m_linkFrom != NoNode) {
        const glm::vec2 a = toView(nodePosition(m_linkFrom));
        dl->AddLine(im(a), im(mouse), SelectedColor, 2.0f);
        if (glm::length(mouse - a) > 1e-3f)
            drawArrowHead(dl, mouse, glm::normalize(mouse - a), 6.0f * m_zoom, SelectedColor);
    }

    // Nodes
    const glm::vec2 half = nodeSize() * 0.5f * m_zoom;
    const float rounding = 5.0f * m_zoom;
    auto node = [&](glm::vec2 centre, const char* label, ImU32 fill, bool selected, float progress, bool live) {
        const glm::vec2 c = toView(centre);
        const ImVec2 lo = im(c - half), hi = im(c + half);
        dl->AddRectFilled(lo, hi, fill, rounding);
        if (progress >= 0.0f) {
            const float x = lo.x + (hi.x - lo.x) * std::clamp(progress, 0.0f, 1.0f);
            dl->AddRectFilled(ImVec2(lo.x + 3.0f, hi.y - 6.0f * m_zoom), ImVec2(std::max(x - 3.0f, lo.x + 3.0f), hi.y - 3.0f * m_zoom),
                              LiveColor, 2.0f);
        }
        if (live)
            dl->AddRect(ImVec2(lo.x - 2.0f, lo.y - 2.0f), ImVec2(hi.x + 2.0f, hi.y + 2.0f), LiveColor, rounding, 0, 2.0f);
        if (selected)
            dl->AddRect(lo, hi, SelectedColor, rounding, 0, 2.5f);
        const float fontSize = ImGui::GetFontSize() * std::clamp(m_zoom, 0.6f, 1.4f);
        const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
        dl->AddText(ImGui::GetFont(), fontSize, ImVec2(c.x - size.x * 0.5f, c.y - size.y * 0.5f), IM_COL32(240, 240, 240, 255), label);
    };
    node(l.entryPosition, "Entry", EntryColor, m_selected == Selected::Entry, -1.0f, false);
    node(l.anyStatePosition, "Any State", AnyStateColor, m_selected == Selected::AnyState, -1.0f, false);
    for (std::size_t i = 0; i < l.states.size(); ++i) {
        const AnimState& s = l.states[i];
        const int index = static_cast<int>(i);
        float progress = -1.0f;
        bool isLive = false;
        if (live && (live->state == index || live->next == index)) {
            isLive = true;
            const float t = live->next == index ? live->nextTime : live->time;
            progress = s.loop ? t - std::floor(t) : std::min(t, 1.0f);
        }
        std::string label = s.name;
        if (s.blendTree)
            label += "  [tree]";
        node(s.position, label.c_str(), index == l.defaultState ? DefaultNodeColor : NodeColor,
             m_selected == Selected::State && m_selection == index, progress, isLive);
    }
    if (l.states.empty())
        dl->AddText(ImVec2(origin.x + 10.0f, origin.y + 10.0f), IM_COL32(200, 200, 200, 140),
                    "Right click to create a state, or drop .anim clips here");
    dl->PopClipRect();

    // Clicks
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
        const int hit = nodeAt(mouse);
        if (m_linkFrom != NoNode) {
            if (hit >= 0) {
                edit("Make Transition");
                AnimTransition t;
                t.from = m_linkFrom == AnyStateNode ? -1 : m_linkFrom;
                t.to = hit;
                // A state's own transition with no conditions waits for its end, like Unity's default
                t.hasExitTime = t.from >= 0;
                t.exitTime = t.from >= 0 ? 0.75f : 0.0f;
                l.transitions.push_back(t);
                select(Selected::Transition, static_cast<int>(l.transitions.size()) - 1);
            }
            m_linkFrom = NoNode;
        } else if (hit != NoNode) {
            select(hit >= 0 ? Selected::State : hit == EntryNode ? Selected::Entry : Selected::AnyState, hit);
            m_dragNode = hit;
            m_dragOffset = nodePosition(hit) - toGraph(mouse);
            edit("Move State");
        } else if (const int t = transitionAt(mouse); t >= 0) {
            select(Selected::Transition, t);
        } else {
            select(Selected::None, -1);
        }
    }
    if (m_dragNode != NoNode) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            glm::vec2 p = toGraph(mouse) + m_dragOffset;
            if (!io.KeyCtrl)
                p = glm::round(p / 10.0f) * 10.0f;  // Ctrl: no snapping
            if (m_dragNode == EntryNode)
                l.entryPosition = p;
            else if (m_dragNode == AnyStateNode)
                l.anyStatePosition = p;
            else if (m_dragNode < static_cast<int>(l.states.size()))
                l.states[static_cast<std::size_t>(m_dragNode)].position = p;
        } else {
            m_dragNode = NoNode;
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (m_linkFrom != NoNode) {
            m_linkFrom = NoNode;
        } else {
            m_contextNode = nodeAt(mouse);
            m_contextPos = toGraph(mouse);
            if (m_contextNode == NoNode) {
                if (const int t = transitionAt(mouse); t >= 0) {
                    select(Selected::Transition, t);
                    ImGui::OpenPopup("##transitionMenu");
                } else {
                    ImGui::OpenPopup("##graphMenu");
                }
            } else {
                select(m_contextNode >= 0 ? Selected::State : m_contextNode == EntryNode ? Selected::Entry : Selected::AnyState,
                       m_contextNode);
                ImGui::OpenPopup("##nodeMenu");
            }
        }
    }
    if (m_linkFrom != NoNode && ImGui::IsKeyPressed(ImGuiKey_Escape))
        m_linkFrom = NoNode;
    drawGraphContextMenu();
}

void AnimatorPanel::drawGraphContextMenu()
{
    AnimLayer& l = *layer();
    if (ImGui::BeginPopup("##graphMenu")) {
        if (ImGui::MenuItem("Create Empty State")) {
            edit("Add State");
            addState("New State", m_contextPos);
        }
        if (ImGui::BeginMenu("Create State From Clip", !m_clips.empty())) {
            ImGui::SetNextItemWidth(200.0f);
            ImGui::InputTextWithHint("##filter", "Search", m_clipFilter, sizeof(m_clipFilter));
            for (const std::string& clip : m_clips) {
                const std::string label = clipLabel(clip);
                if (m_clipFilter[0] && label.find(m_clipFilter) == std::string::npos)
                    continue;
                if (ImGui::MenuItem(label.c_str())) {
                    edit("Add State");
                    const int s = addState(label, m_contextPos);
                    l.states[static_cast<std::size_t>(s)].clip = clip;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Create Blend Tree")) {
            edit("Add Blend Tree");
            const int s = addState("Blend Tree", m_contextPos);
            AnimState& state = l.states[static_cast<std::size_t>(s)];
            state.blendTree = true;
            for (const AnimParam& p : m_graph.params) {
                if (p.type == AnimParamType::Float) {
                    state.tree.paramX = p.name;
                    break;
                }
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Frame All", "F"))
            frameAll();
        if (m_clips.empty())
            ImGui::TextDisabled(m_graph.model.empty() ? "Set the Model for its clips" : "The model has no clips");
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##nodeMenu")) {
        if (m_contextNode != EntryNode && ImGui::MenuItem("Make Transition"))
            m_linkFrom = m_contextNode;
        if (m_contextNode >= 0) {
            if (ImGui::MenuItem("Set as Layer Default State", nullptr, l.defaultState == m_contextNode)) {
                edit("Set Default State");
                l.defaultState = m_contextNode;
            }
            if (ImGui::MenuItem("Duplicate")) {
                edit("Duplicate State");
                AnimState copy = l.states[static_cast<std::size_t>(m_contextNode)];
                copy.name = uniqueStateName(l, copy.name);
                copy.position += glm::vec2(30.0f, 30.0f);
                l.states.push_back(std::move(copy));
                select(Selected::State, static_cast<int>(l.states.size()) - 1);
            }
            if (ImGui::MenuItem("Delete", "Del"))
                deleteSelection();
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##transitionMenu")) {
        if (ImGui::MenuItem("Delete", "Del"))
            deleteSelection();
        ImGui::EndPopup();
    }
}

void AnimatorPanel::deleteSelection()
{
    AnimLayer& l = *layer();
    if (m_selected == Selected::State && m_selection >= 0 && m_selection < static_cast<int>(l.states.size())) {
        edit("Delete State");
        removeAnimState(l, m_selection);
    } else if (m_selected == Selected::Transition && m_selection >= 0 &&
               m_selection < static_cast<int>(l.transitions.size())) {
        edit("Delete Transition");
        l.transitions.erase(l.transitions.begin() + m_selection);
    } else {
        return;
    }
    select(Selected::None, -1);
}

void AnimatorPanel::handleShortcuts()
{
    if (!m_focused || ImGui::GetIO().WantTextInput)
        return;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_RouteFocused)) {
        EditContext context{*m_scene, *m_components};
        m_history.undo(context);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_RouteFocused) ||
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_RouteFocused)) {
        EditContext context{*m_scene, *m_components};
        m_history.redo(context);
    }
    if (ImGui::IsAnyItemActive())
        return;
    if (ImGui::Shortcut(ImGuiKey_Delete, ImGuiInputFlags_RouteFocused))
        deleteSelection();
    if (ImGui::Shortcut(ImGuiKey_F, ImGuiInputFlags_RouteFocused))
        frameAll();
}

// --- Inspector ---

bool AnimatorPanel::clipCombo(const char* label, std::string& clip)
{
    bool changed = false;
    if (ImGui::BeginCombo(label, clipLabel(clip).c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("None", clip.empty())) {
            changed = !clip.empty();
            clip.clear();
        }
        for (const std::string& ref : m_clips) {
            const bool embedded = ref.find('#') != std::string::npos;
            const std::string item = clipLabel(ref) + (embedded ? "" : "  (.anim)");
            if (ImGui::Selectable(item.c_str(), ref == clip)) {
                changed = ref != clip;
                clip = ref;
            }
        }
        if (m_clips.empty())
            ImGui::TextDisabled(m_graph.model.empty() ? "Set the controller's Model first" : "No clips for this model");
        ImGui::EndCombo();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const char* ref = acceptAssetDrop({AssetKind::Animation})) {
            changed = clip != ref;
            clip = ref;
        }
        ImGui::EndDragDropTarget();
    }
    if (!clip.empty())
        ImGui::SetItemTooltip("%s", clip.c_str());
    return changed;
}

bool AnimatorPanel::paramCombo(const char* label, std::string& param, bool floatsOnly)
{
    bool changed = false;
    if (ImGui::BeginCombo(label, param.empty() ? "None" : param.c_str())) {
        if (ImGui::Selectable("None", param.empty())) {
            changed = !param.empty();
            param.clear();
        }
        for (const AnimParam& p : m_graph.params) {
            if (floatsOnly && p.type != AnimParamType::Float)
                continue;
            if (ImGui::Selectable(p.name.c_str(), p.name == param)) {
                changed = p.name != param;
                param = p.name;
            }
        }
        ImGui::EndCombo();
    }
    if (!param.empty() && m_graph.findParam(param) < 0) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "missing");
    }
    return changed;
}

void AnimatorPanel::drawInspector()
{
    AnimLayer& l = *layer();
    switch (m_selected) {
    case Selected::State:
        if (m_selection >= 0 && m_selection < static_cast<int>(l.states.size())) {
            drawStateInspector(l.states[static_cast<std::size_t>(m_selection)], m_selection);
            return;
        }
        break;
    case Selected::Transition:
        if (m_selection >= 0 && m_selection < static_cast<int>(l.transitions.size())) {
            drawTransitionInspector(l.transitions[static_cast<std::size_t>(m_selection)]);
            return;
        }
        break;
    case Selected::Entry: {
        ImGui::SeparatorText("Entry");
        if (l.states.empty()) {
            ImGui::TextDisabled("No states yet");
            return;
        }
        const char* current = l.states[static_cast<std::size_t>(std::clamp(l.defaultState, 0, static_cast<int>(l.states.size()) - 1))].name.c_str();
        if (ImGui::BeginCombo("Default State", current)) {
            for (std::size_t i = 0; i < l.states.size(); ++i) {
                if (ImGui::Selectable(l.states[i].name.c_str(), static_cast<int>(i) == l.defaultState)) {
                    edit("Set Default State");
                    l.defaultState = static_cast<int>(i);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("The layer starts in it");
        return;
    }
    case Selected::AnyState: {
        ImGui::SeparatorText("Any State");
        ImGui::TextWrapped("Its transitions are checked first, whatever state the layer is in. Right click it to make one.");
        for (std::size_t i = 0; i < l.transitions.size(); ++i) {
            const AnimTransition& t = l.transitions[i];
            if (t.from >= 0 || t.to < 0 || t.to >= static_cast<int>(l.states.size()))
                continue;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(("-> " + l.states[static_cast<std::size_t>(t.to)].name).c_str()))
                select(Selected::Transition, static_cast<int>(i));
            ImGui::PopID();
        }
        return;
    }
    case Selected::None:
        break;
    }
    ImGui::TextDisabled("Select a state or a transition");
    ImGui::Spacing();
    ImGui::TextDisabled("Scripts:");
    ImGui::TextDisabled("  auto& anim = ctx.get<Animator>();");
    ImGui::TextDisabled("  anim.setFloat(\"Speed\", v);");
    ImGui::TextDisabled("  anim.setTrigger(\"Jump\");");
}

void AnimatorPanel::drawStateInspector(AnimState& state, int index)
{
    AnimLayer& l = *layer();
    ImGui::SeparatorText("State");
    char name[128];
    std::snprintf(name, sizeof(name), "%s", state.name.c_str());
    if (ImGui::InputText("Name", name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue) && name[0] &&
        state.name != name) {
        edit("Rename State");
        state.name = uniqueStateName(l, name);
    }
    ImGui::SetItemTooltip("Scripts use it: isInState(\"%s\"), play(\"%s\"). Enter applies.", state.name.c_str(),
                          state.name.c_str());
    if (index != l.defaultState) {
        if (ImGui::SmallButton("Set as Layer Default")) {
            edit("Set Default State");
            l.defaultState = index;
        }
    } else {
        ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.3f, 1.0f), "Layer default state");
    }

    int motion = state.blendTree ? 1 : 0;
    bool motionChanged = ImGui::RadioButton("Clip", &motion, 0);
    ImGui::SameLine();
    motionChanged |= ImGui::RadioButton("Blend Tree", &motion, 1);
    if (motionChanged) {
        edit("Motion");
        state.blendTree = motion == 1;
    }
    if (!state.blendTree) {
        if (clipCombo("Motion", state.clip))
            edit("Set Clip");
        if (!state.clip.empty() && !m_graph.model.empty()) {
            if (ImGui::SmallButton("Open in Animation Viewer"))
                m_requests.openClip = std::make_pair(m_graph.model, state.clip);
            ImGui::SetItemTooltip("Edit it, or add events to it (.anim clips)");
        }
    } else {
        drawBlendTree(state);
    }

    ImGui::SeparatorText("Playback");
    ImGui::DragFloat("Speed", &state.speed, 0.01f, -10.0f, 10.0f, "%.2f");
    if (paramCombo("Multiplier", state.speedParam, true))
        edit("Speed Parameter");
    ImGui::SetItemTooltip("A Float parameter the speed is multiplied by");
    if (ImGui::Checkbox("Loop", &state.loop))
        edit("Loop");

    ImGui::SeparatorText("Transitions");
    for (std::size_t i = 0; i < l.transitions.size(); ++i) {
        const AnimTransition& t = l.transitions[i];
        if (t.from != index || t.to < 0 || t.to >= static_cast<int>(l.states.size()))
            continue;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Selectable(("-> " + l.states[static_cast<std::size_t>(t.to)].name).c_str()))
            select(Selected::Transition, static_cast<int>(i));
        ImGui::PopID();
    }
    if (ImGui::Button("Make Transition", ImVec2(-1.0f, 0.0f)))
        m_linkFrom = index;
    ImGui::SetItemTooltip("Then click the state it goes to");
}

void AnimatorPanel::drawBlendTree(AnimState& state)
{
    BlendTree& tree = state.tree;
    int type = static_cast<int>(tree.type);
    if (ImGui::Combo("Type", &type, "1D\0002D Directional\0002D Freeform\0")) {
        edit("Blend Type");
        tree.type = static_cast<BlendTreeType>(type);
    }
    const bool twoD = tree.type != BlendTreeType::Simple1D;
    if (paramCombo(twoD ? "Parameter X" : "Parameter", tree.paramX, true))
        edit("Blend Parameter");
    if (twoD && paramCombo("Parameter Y", tree.paramY, true))
        edit("Blend Parameter");

    // Where the parameters are now (live or defaults), and each child's weight there
    std::vector<float> params(m_graph.params.size(), 0.0f);
    for (std::size_t i = 0; i < m_graph.params.size(); ++i) {
        params[i] = m_graph.params[i].value;
        if (m_live) {
            const int p = m_live->graph.graph->findParam(animHash(m_graph.params[i].name));
            if (p >= 0 && static_cast<std::size_t>(p) < m_live->graph.params.size())
                params[i] = m_live->graph.params[static_cast<std::size_t>(p)];
        }
    }
    const CompiledState weightsOf = weightState(m_graph, state);
    std::vector<float> weights;
    blendTreeWeights(weightsOf, params, weights);
    const glm::vec2 at(weightsOf.paramX >= 0 ? params[static_cast<std::size_t>(weightsOf.paramX)] : 0.0f,
                       weightsOf.paramY >= 0 ? params[static_cast<std::size_t>(weightsOf.paramY)] : 0.0f);

    // Plot: a line of thresholds, or the plane
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = twoD ? std::min(width, 200.0f) : 34.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    dl->AddRectFilled(p0, ImVec2(p0.x + width, p0.y + height), IM_COL32(25, 25, 28, 255), 3.0f);
    glm::vec2 lo(at), hi(at);
    for (const BlendChild& c : tree.children) {
        lo = glm::min(lo, c.position);
        hi = glm::max(hi, c.position);
    }
    if (twoD) {
        const float extent = std::max({std::abs(lo.x), std::abs(lo.y), std::abs(hi.x), std::abs(hi.y), 0.5f}) * 1.15f;
        lo = glm::vec2(-extent);
        hi = glm::vec2(extent);
    } else {
        const float pad = std::max((hi.x - lo.x) * 0.08f, 0.1f);
        lo.x -= pad;
        hi.x += pad;
    }
    auto toPlot = [&](glm::vec2 v) {
        const glm::vec2 t = (v - lo) / glm::max(hi - lo, glm::vec2(1e-4f));
        return ImVec2(p0.x + 8.0f + t.x * (width - 16.0f), twoD ? p0.y + height - 8.0f - t.y * (height - 16.0f) : p0.y + height * 0.5f);
    };
    if (twoD) {
        dl->AddLine(toPlot({lo.x, 0.0f}), toPlot({hi.x, 0.0f}), IM_COL32(255, 255, 255, 40));
        dl->AddLine(toPlot({0.0f, lo.y}), toPlot({0.0f, hi.y}), IM_COL32(255, 255, 255, 40));
    } else {
        dl->AddLine(toPlot({lo.x, 0.0f}), toPlot({hi.x, 0.0f}), IM_COL32(255, 255, 255, 60));
    }
    for (std::size_t i = 0; i < tree.children.size(); ++i) {
        const ImVec2 p = toPlot(tree.children[i].position);
        const float w = i < weights.size() ? weights[i] : 0.0f;
        dl->AddCircleFilled(p, 4.0f + 6.0f * w, IM_COL32(90, 170, 255, static_cast<int>(90 + 165 * w)));
        dl->AddText(ImVec2(p.x + 6.0f, p.y - 16.0f), IM_COL32(220, 220, 220, 200), clipLabel(tree.children[i].clip).c_str());
    }
    const ImVec2 cursor = toPlot(at);
    dl->AddCircle(cursor, 5.0f, IM_COL32(255, 140, 40, 255), 0, 2.0f);

    ImGui::TextDisabled(twoD ? "Motion          X       Y     Speed" : "Motion       Threshold   Speed");
    int removeAt = -1;
    for (std::size_t i = 0; i < tree.children.size(); ++i) {
        BlendChild& child = tree.children[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(twoD ? 90.0f : 110.0f);
        if (clipCombo("##clip", child.clip))
            edit("Blend Motion");
        ImGui::SameLine();
        if (twoD) {
            ImGui::SetNextItemWidth(90.0f);
            ImGui::DragFloat2("##pos", &child.position.x, 0.01f, 0.0f, 0.0f, "%.2f");
        } else {
            ImGui::SetNextItemWidth(60.0f);
            ImGui::DragFloat("##threshold", &child.position.x, 0.01f, 0.0f, 0.0f, "%.2f");
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(40.0f);
        ImGui::DragFloat("##timeScale", &child.timeScale, 0.01f, 0.01f, 10.0f, "%.2f");
        ImGui::SetItemTooltip("Time scale: counts in how long the tree takes");
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            removeAt = static_cast<int>(i);
        ImGui::PopID();
    }
    if (removeAt >= 0) {
        edit("Remove Motion");
        tree.children.erase(tree.children.begin() + removeAt);
    }
    if (ImGui::Button("Add Motion", ImVec2(-1.0f, 0.0f))) {
        edit("Add Motion");
        BlendChild child;
        if (!tree.children.empty())
            child.position = tree.children.back().position + glm::vec2(1.0f, 0.0f);
        tree.children.push_back(child);
    }
    if (!twoD && tree.children.size() > 1 && ImGui::SmallButton("Spread Thresholds")) {
        edit("Thresholds");
        for (std::size_t i = 0; i < tree.children.size(); ++i)
            tree.children[i].position.x = static_cast<float>(i);
    }
}

void AnimatorPanel::drawTransitionInspector(AnimTransition& t)
{
    AnimLayer& l = *layer();
    const std::string from = t.from >= 0 ? l.states[static_cast<std::size_t>(t.from)].name : std::string("Any State");
    const std::string to = l.states[static_cast<std::size_t>(t.to)].name;
    ImGui::SeparatorText("Transition");
    ImGui::Text("%s -> %s", from.c_str(), to.c_str());
    // The others between the same states, which share one arrow
    int siblings = 0;
    for (std::size_t i = 0; i < l.transitions.size(); ++i) {
        if (l.transitions[i].from == t.from && l.transitions[i].to == t.to)
            ++siblings;
    }
    if (siblings > 1) {
        for (std::size_t i = 0, n = 0; i < l.transitions.size(); ++i) {
            if (l.transitions[i].from != t.from || l.transitions[i].to != t.to)
                continue;
            ImGui::PushID(static_cast<int>(i));
            char label[32];
            std::snprintf(label, sizeof(label), "#%zu", ++n);
            if (ImGui::RadioButton(label, static_cast<int>(i) == m_selection))
                select(Selected::Transition, static_cast<int>(i));
            ImGui::SameLine();
            ImGui::PopID();
        }
        ImGui::NewLine();
        ImGui::TextDisabled("Checked in this order; the first that holds fires");
    }

    if (t.from >= 0) {
        if (ImGui::Checkbox("Has Exit Time", &t.hasExitTime))
            edit("Exit Time");
        ImGui::BeginDisabled(!t.hasExitTime);
        ImGui::DragFloat("Exit Time", &t.exitTime, 0.01f, 0.0f, 10.0f, "%.2f");
        ImGui::SetItemTooltip("Normalized time of %s it may leave at (below 1: in every loop)", from.c_str());
        ImGui::EndDisabled();
    } else {
        if (ImGui::Checkbox("Can Transition To Self", &t.canTransitionToSelf))
            edit("Transition To Self");
    }
    ImGui::DragFloat("Duration (s)", &t.duration, 0.005f, 0.0f, 10.0f, "%.3f");
    t.duration = std::max(t.duration, 0.0f);
    ImGui::DragFloat("Offset", &t.offset, 0.01f, 0.0f, 1.0f, "%.2f");
    ImGui::SetItemTooltip("Normalized time %s starts at", to.c_str());
    t.offset = std::clamp(t.offset, 0.0f, 1.0f);
    int interruption = static_cast<int>(t.interruption);
    if (ImGui::Combo("Interruption", &interruption, "None\0Current State\0Next State\0")) {
        edit("Interruption");
        t.interruption = static_cast<Interruption>(interruption);
    }
    ImGui::SetItemTooltip("Which transitions may cut this one short: those of the state it leaves, or the one it enters");

    drawConditions(t);
    if (t.conditions.empty() && (!t.hasExitTime || t.from < 0))
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "Needs a condition%s; it never fires",
                           t.from >= 0 ? " or exit time" : "");

    ImGui::Spacing();
    if (ImGui::Button("Delete Transition", ImVec2(-1.0f, 0.0f)))
        deleteSelection();
}

void AnimatorPanel::drawConditions(AnimTransition& t)
{
    ImGui::SeparatorText("Conditions");
    int removeAt = -1;
    for (std::size_t i = 0; i < t.conditions.size(); ++i) {
        AnimCondition& c = t.conditions[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(100.0f);
        if (paramCombo("##param", c.param, false)) {
            edit("Condition");
            const int p = m_graph.findParam(c.param);
            if (p >= 0) {
                const std::vector<ConditionMode> modes = modesFor(m_graph.params[static_cast<std::size_t>(p)].type);
                if (std::find(modes.begin(), modes.end(), c.mode) == modes.end())
                    c.mode = modes.front();
            }
        }
        const int p = m_graph.findParam(c.param);
        const AnimParamType type = p >= 0 ? m_graph.params[static_cast<std::size_t>(p)].type : AnimParamType::Float;
        const std::vector<ConditionMode> modes = modesFor(type);
        if (type != AnimParamType::Trigger) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80.0f);
            if (ImGui::BeginCombo("##mode", conditionModeName(c.mode))) {
                for (const ConditionMode mode : modes) {
                    if (ImGui::Selectable(conditionModeName(mode), mode == c.mode)) {
                        edit("Condition");
                        c.mode = mode;
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (type == AnimParamType::Float || type == AnimParamType::Int) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(50.0f);
            if (type == AnimParamType::Int) {
                int v = static_cast<int>(std::lround(c.threshold));
                if (ImGui::DragInt("##threshold", &v, 0.1f))
                    c.threshold = static_cast<float>(v);
            } else {
                ImGui::DragFloat("##threshold", &c.threshold, 0.01f, 0.0f, 0.0f, "%.2f");
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            removeAt = static_cast<int>(i);
        ImGui::PopID();
    }
    if (removeAt >= 0) {
        edit("Remove Condition");
        t.conditions.erase(t.conditions.begin() + removeAt);
    }
    ImGui::BeginDisabled(m_graph.params.empty());
    if (ImGui::Button("Add Condition", ImVec2(-1.0f, 0.0f))) {
        edit("Add Condition");
        AnimCondition c;
        c.param = m_graph.params.front().name;
        c.mode = modesFor(m_graph.params.front().type).front();
        t.conditions.push_back(c);
    }
    ImGui::EndDisabled();
    if (m_graph.params.empty())
        ImGui::TextDisabled("Add parameters first");
}
