#include "InspectorPanel.h"

#include "editor/AssetOps.h"
#include "editor/DragDrop.h"
#include "editor/EditCommands.h"
#include "editor/ModelImport.h"
#include "editor/ProjectPanel.h"
#include "editor/ThumbnailCache.h"

#include "engine/assets/AssetCache.h"
#include "engine/input/InputActions.h"
#include "engine/physics/Physics.h"
#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/Scene.h"
#include "engine/scene/TagsAndLayers.h"
#include "engine/ui/UiComponents.h"

#include <glm/glm.hpp>

#include <imgui.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

namespace fs = std::filesystem;

// nullptr if there are none, the command itself if there is one, else a group
static std::unique_ptr<EditCommand> combine(std::string name, std::vector<std::unique_ptr<EditCommand>> commands)
{
    if (commands.empty())
        return nullptr;
    if (commands.size() == 1)
        return std::move(commands.front());
    return groupCommand(std::move(name), std::move(commands));
}

InspectorPanel::Requests InspectorPanel::takeRequests()
{
    return std::exchange(m_requests, {});
}

// A collider added to an object with a mesh fits the mesh, like a new primitive's does
static std::string fittedColliderData(const std::string& component, entt::registry& registry, entt::entity e,
                                      AssetCache& assets)
{
    MeshRenderer* mesh = registry.try_get<MeshRenderer>(e);
    if (!mesh || mesh->mesh.empty())
        return "{}";
    if (mesh->model == InvalidModel)
        mesh->model = assets.model(mesh->mesh);
    glm::vec3 min, max;
    if (!assets.modelBounds(mesh->model, min, max))
        return "{}";
    const auto vec = [](const glm::vec3& v) { return nlohmann::json::array({v.x, v.y, v.z}); };
    nlohmann::json data = nlohmann::json::object();
    if (component == "BoxCollider") {
        BoxCollider c;
        physics::fitToBounds(c, min, max);
        data = {{"center", vec(c.center)}, {"size", vec(c.size)}};
    } else if (component == "SphereCollider") {
        SphereCollider c;
        physics::fitToBounds(c, min, max);
        data = {{"center", vec(c.center)}, {"radius", c.radius}};
    } else if (component == "CapsuleCollider") {
        CapsuleCollider c;
        physics::fitToBounds(c, min, max);
        data = {{"center", vec(c.center)}, {"radius", c.radius}, {"height", c.height}};
    }
    return data.dump();
}

static bool containsNoCase(const std::string& text, const char* query)
{
    std::string a = text, b = query;
    for (std::string* s : {&a, &b})
        std::transform(s->begin(), s->end(), s->begin(), [](unsigned char c) { return std::tolower(c); });
    return a.find(b) != std::string::npos;
}

bool InspectorPanel::assetSlot(const char* label, AssetKind kind, std::string& value,
                               const std::vector<std::string>& extra)
{
    bool changed = false;
    ImGui::PushID(label);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float pickerWidth = ImGui::GetFrameHeight();
    const float width = std::max(ImGui::CalcItemWidth() - pickerWidth - style.ItemInnerSpacing.x, 20.0f);

    const std::string shown = value.empty() ? std::string("None (") + assetKindName(kind) + ")"
                                            : fs::path(value).filename().string();
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_FrameBg]);
    if (ImGui::Button((shown + "##slot").c_str(), ImVec2(width, 0.0f)) && !value.empty())
        m_requests.ping = value;
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (!value.empty())
        ImGui::SetItemTooltip("%s\nClick to show it in the Project view", assetops::displayPath(value).c_str());
    if (ImGui::BeginDragDropTarget()) {
        if (const char* ref = acceptAssetDrop({kind})) {
            value = ref;
            changed = true;
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (ImGui::Button("o", ImVec2(pickerWidth, 0.0f))) {
        m_pickerItems = extra;
        const std::vector<std::string> files = assetops::findAssets(kind);
        m_pickerItems.insert(m_pickerItems.end(), files.begin(), files.end());
        m_pickerFilter[0] = '\0';
        ImGui::OpenPopup("##picker");
    }
    ImGui::SetItemTooltip("Select %s", assetKindName(kind));
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::TextUnformatted(label);

    if (ImGui::BeginPopup("##picker")) {
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(320.0f);
        ImGui::InputTextWithHint("##filter", "Search", m_pickerFilter, sizeof(m_pickerFilter));
        if (ImGui::BeginChild("##items", ImVec2(320.0f, 240.0f))) {
            if (ImGui::Selectable("None", value.empty())) {
                changed = !value.empty();
                value.clear();
                ImGui::CloseCurrentPopup();
            }
            for (const std::string& item : m_pickerItems) {
                const std::string name = assetops::displayPath(item);
                if (m_pickerFilter[0] && !containsNoCase(name, m_pickerFilter))
                    continue;
                if (ImGui::Selectable(name.c_str(), item == value)) {
                    changed = item != value;
                    value = item;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (m_pickerItems.empty())
                ImGui::TextDisabled("No %s assets in the project", assetKindName(kind));
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

// A scene object reference: shows its name, takes drops from the Hierarchy, and has a picker
bool InspectorPanel::entitySlot(const char* label, entt::entity& value)
{
    const entt::registry& registry = m_scene->registry();
    const auto nameOf = [&](entt::entity e) {
        const Name* name = registry.try_get<Name>(e);
        return name && !name->value.empty() ? name->value : std::string("Object");
    };
    const bool valid = value != entt::null && registry.valid(value);
    bool changed = false;
    ImGui::PushID(label);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float pickerWidth = ImGui::GetFrameHeight();
    const float width = std::max(ImGui::CalcItemWidth() - pickerWidth - style.ItemInnerSpacing.x, 20.0f);
    const std::string shown = valid ? nameOf(value) : std::string("None (Object)");
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_FrameBg]);
    ImGui::Button((shown + "##slot").c_str(), ImVec2(width, 0.0f));
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(EntityPayload)) {
            entt::entity dropped;
            std::memcpy(&dropped, payload->Data, sizeof(dropped));
            changed = dropped != value;
            value = dropped;
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (ImGui::Button("o", ImVec2(pickerWidth, 0.0f))) {
        m_pickerFilter[0] = '\0';
        ImGui::OpenPopup("##entityPicker");
    }
    ImGui::SetItemTooltip("Select an object, or drag one here from the Hierarchy");
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    ImGui::TextUnformatted(label);

    if (ImGui::BeginPopup("##entityPicker")) {
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(320.0f);
        ImGui::InputTextWithHint("##filter", "Search", m_pickerFilter, sizeof(m_pickerFilter));
        if (ImGui::BeginChild("##items", ImVec2(320.0f, 240.0f))) {
            if (ImGui::Selectable("None", !valid)) {
                changed = valid;
                value = entt::null;
                ImGui::CloseCurrentPopup();
            }
            for (const entt::entity e : registry.view<Name>()) {
                if (e == m_scene->root())
                    continue;
                const std::string name = nameOf(e);
                if (m_pickerFilter[0] && !containsNoCase(name, m_pickerFilter))
                    continue;
                ImGui::PushID(static_cast<int>(entt::to_integral(e)));
                if (ImGui::Selectable(name.c_str(), e == value)) {
                    changed = e != value;
                    value = e;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

bool InspectorPanel::drawField(const FieldInfo& field, void* data)
{
    FieldValue value = field.get(data);
    bool changed = false;

    ImGui::BeginDisabled(field.set == nullptr);
    switch (field.type) {
    case FieldType::Float: {
        float v = std::get<float>(value);
        changed = ImGui::DragFloat(field.label.c_str(), &v, field.speed);
        value = v;
        break;
    }
    case FieldType::Int: {
        int v = std::get<int>(value);
        changed = ImGui::DragInt(field.label.c_str(), &v, field.speed);
        value = v;
        break;
    }
    case FieldType::Bool: {
        bool v = std::get<bool>(value);
        changed = ImGui::Checkbox(field.label.c_str(), &v);
        value = v;
        break;
    }
    case FieldType::Vec3: {
        glm::vec3 v = std::get<glm::vec3>(value);
        changed = field.color ? ImGui::ColorEdit3(field.label.c_str(), &v.x, ImGuiColorEditFlags_Float)
                              : ImGui::DragFloat3(field.label.c_str(), &v.x, field.speed);
        value = v;
        break;
    }
    case FieldType::String: {
        if (field.asset != AssetKind::None) {
            std::string v = std::get<std::string>(value);
            changed = assetSlot(field.label.c_str(), field.asset, v,
                                field.asset == AssetKind::Animation ? m_embeddedClips : std::vector<std::string>{});
            value = std::move(v);
            break;
        }
        if (field.joint) {
            const std::string current = std::get<std::string>(value);
            if (ImGui::BeginCombo(field.label.c_str(), current.empty() ? "None" : current.c_str())) {
                if (m_jointNames.empty())
                    ImGui::TextDisabled("The parent has no skinned mesh");
                for (const std::string& name : m_jointNames) {
                    if (ImGui::Selectable(name.c_str(), name == current) && name != current) {
                        value = name;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            break;
        }
        // Committed on Enter or focus loss, so e.g. a mesh path isn't loaded per keystroke.
        // Only one text field is active at a time; it edits s_editBuffer.
        static char s_editBuffer[2048];
        static ImGuiID s_editId = 0;
        const ImGuiID id = ImGui::GetID(field.label.c_str());
        char local[2048];
        std::snprintf(local, sizeof(local), "%s", std::get<std::string>(value).c_str());
        char* buffer = id == s_editId ? s_editBuffer : local;
        if (field.multiline)
            ImGui::InputTextMultiline(field.label.c_str(), buffer, sizeof(local),
                                      ImVec2(0.0f, ImGui::GetTextLineHeight() * 4.0f + ImGui::GetStyle().FramePadding.y * 2.0f));
        else
            ImGui::InputText(field.label.c_str(), buffer, sizeof(local));
        if (ImGui::IsItemActivated()) {
            std::snprintf(s_editBuffer, sizeof(s_editBuffer), "%s", local);
            s_editId = id;
        }
        if (ImGui::IsItemDeactivated()) {
            changed = ImGui::IsItemDeactivatedAfterEdit();
            value = std::string(s_editBuffer);
            s_editId = 0;
        }
        break;
    }
    case FieldType::Vec2: {
        glm::vec2 v = std::get<glm::vec2>(value);
        changed = ImGui::DragFloat2(field.label.c_str(), &v.x, field.speed);
        value = v;
        break;
    }
    case FieldType::Vec4: {
        glm::vec4 v = std::get<glm::vec4>(value);
        changed = field.color ? ImGui::ColorEdit4(field.label.c_str(), &v.x, ImGuiColorEditFlags_Float)
                              : ImGui::DragFloat4(field.label.c_str(), &v.x, field.speed);
        value = v;
        break;
    }
    case FieldType::Enum: {
        const int current = std::get<int>(value);
        const bool known = current >= 0 && static_cast<std::size_t>(current) < field.options.size();
        const std::string preview =
            known ? nicifyName(field.options[static_cast<std::size_t>(current)]) : std::to_string(current);
        if (ImGui::BeginCombo(field.label.c_str(), preview.c_str())) {
            for (std::size_t i = 0; i < field.options.size(); ++i) {
                const int option = static_cast<int>(i);
                if (ImGui::Selectable(nicifyName(field.options[i]).c_str(), option == current) && option != current) {
                    value = option;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        break;
    }
    case FieldType::Quat: {
        const glm::quat q = std::get<glm::quat>(value);
        ImGui::LabelText(field.label.c_str(), "%.3f %.3f %.3f %.3f", q.x, q.y, q.z, q.w);
        break;
    }
    case FieldType::Entity: {
        entt::entity v = std::get<entt::entity>(value);
        changed = entitySlot(field.label.c_str(), v);
        value = v;
        break;
    }
    }
    ImGui::EndDisabled();

    if (changed && field.set)
        field.set(data, value);
    return changed;
}

bool InspectorPanel::sharedByAll(const ComponentInfo& info) const
{
    entt::registry& registry = m_scene->registry();
    return std::all_of(m_targets.begin(), m_targets.end(), [&](entt::entity e) { return info.has(registry, e); });
}

bool InspectorPanel::fieldsMatch(const ComponentInfo& info) const
{
    if (m_targets.size() < 2)
        return true;
    entt::registry& registry = m_scene->registry();
    const void* active = info.get(registry, m_targets.back());
    if (!active)
        return true;  // tag
    for (const FieldInfo& field : info.fields) {
        if (!field.visible)
            continue;
        const FieldValue value = field.get(active);
        for (entt::entity e : m_targets) {
            if (field.get(info.get(registry, e)) != value)
                return false;
        }
    }
    return true;
}

void InspectorPanel::propagate(const ComponentInfo& info, const FieldInfo& field, const FieldValue& value)
{
    if (!field.set)
        return;
    entt::registry& registry = m_scene->registry();
    for (entt::entity e : m_targets) {
        if (e == m_targets.back())
            continue;
        if (void* data = info.get(registry, e))
            field.set(data, value);
    }
}

void InspectorPanel::pushFieldEdit(const ComponentInfo& info, const FieldInfo& field, const FieldValue& before,
                                   const FieldValue& after)
{
    std::vector<std::unique_ptr<EditCommand>> commands;
    for (entt::entity e : m_targets)
        commands.push_back(setFieldCommand(*m_scene, e, info, field, before, after));
    m_history->push(combine("Edit " + info.name + " " + field.label, std::move(commands)));
}

void InspectorPanel::draw(Scene& scene, const ComponentRegistry& components, const std::vector<entt::entity>& selection,
                          EditHistory& history, AssetCache& assets, ThumbnailCache& thumbnails, const std::string& asset)
{
    m_history = &history;
    m_assets = &assets;
    m_components = &components;
    m_scene = &scene;
    entt::registry& registry = scene.registry();
    m_targets.clear();
    for (entt::entity e : selection) {
        if (e != entt::null && registry.valid(e))
            m_targets.push_back(e);
    }
    const entt::entity selected = m_targets.empty() ? entt::null : m_targets.back();
    if (ImGui::Begin("Inspector")) {
        if (selected == entt::null && !asset.empty()) {
            drawAsset(asset, assets, thumbnails);
        } else if (selected == entt::null) {
            ImGui::TextDisabled("Nothing selected");
        } else {
            if (m_targets.size() > 1)
                ImGui::TextDisabled("%zu objects selected", m_targets.size());
            else
                ImGui::TextDisabled("Entity %u", static_cast<unsigned>(entt::to_integral(selected)));
            drawHeader(components);
            ImGui::PushItemWidth(-90.0f);

            // Shown: components every selected object has, with the same values on all
            const auto shown = [&](const ComponentInfo& info) { return sharedByAll(info) && fieldsMatch(info); };
            // A RectTransform places UI; its Transform is ignored
            const bool rectTransform = std::any_of(m_targets.begin(), m_targets.end(), [&](entt::entity e) {
                return registry.all_of<RectTransform>(e);
            });
            for (const auto& info : components.all()) {
                if (info->header || (rectTransform && info->id == "Transform"))
                    continue;
                if (!info->isScript && shown(*info))
                    drawComponent(*info, scene, selected);
            }
            drawAddMenu("Add Component", false, components);

            ImGui::SeparatorText("Scripts");
            for (const auto& info : components.all()) {
                if (info->isScript && shown(*info))
                    drawComponent(*info, scene, selected);
            }
            drawAddMenu("Add Script", true, components);

            ImGui::PopItemWidth();
        }
    }
    ImGui::End();
    saveMaterial(assets);
    drawTagsAndLayers();

    if (selected != entt::null) {
        EditContext context{scene, components};
        if (m_pendingAdd) {
            std::vector<std::unique_ptr<EditCommand>> commands;
            for (entt::entity e : m_targets) {
                if (!m_pendingAdd->has(registry, e))
                    commands.push_back(addComponentCommand(scene, e, *m_pendingAdd,
                                                           fittedColliderData(m_pendingAdd->id, registry, e, assets)));
            }
            history.execute(context, combine("Add " + m_pendingAdd->name, std::move(commands)));
        }
        if (m_pendingRemove) {
            std::vector<std::unique_ptr<EditCommand>> commands;
            for (entt::entity e : m_targets) {
                if (m_pendingRemove->has(registry, e))
                    commands.push_back(removeComponentCommand(scene, e, *m_pendingRemove));
            }
            history.execute(context, combine("Remove " + m_pendingRemove->name, std::move(commands)));
        }
    }
    m_pendingAdd = nullptr;
    m_pendingRemove = nullptr;
    m_targets.clear();
}

void InspectorPanel::drawComponent(const ComponentInfo& info, Scene& scene, entt::entity e)
{
    ImGui::PushID(&info);
    bool keep = true;
    const bool open = ImGui::CollapsingHeader(info.name.c_str(), info.removable ? &keep : nullptr,
                                              ImGuiTreeNodeFlags_DefaultOpen);
    if (!keep)
        m_pendingRemove = &info;

    if (open) {
        entt::registry& registry = scene.registry();
        // Context some fields need: the model's clips, the parent skeleton's joints
        m_embeddedClips.clear();
        m_jointNames.clear();
        if (const SkinnedMeshRenderer* skinned = registry.try_get<SkinnedMeshRenderer>(e);
            skinned && info.id == "Animator" && !skinned->mesh.empty())
            m_embeddedClips = m_assets->clipRefs(skinned->mesh);
        if (info.id == "BoneSocket") {
            const entt::entity parent = registry.get<Relationship>(e).parent;
            const SkinnedMeshRenderer* skinned = parent == entt::null ? nullptr : registry.try_get<SkinnedMeshRenderer>(parent);
            if (skinned && !skinned->mesh.empty()) {
                if (const auto skeleton = m_assets->skeleton(skinned->mesh))
                    m_jointNames = skeleton->names;
            }
        }
        if (info.id == "RectTransform" || info.id == "Canvas") {
            if (info.id == "RectTransform") {
                drawAnchorPresets(info, scene, e);
                ImGui::SameLine();
            }
            if (ImGui::Button("Edit in Canvas"))
                m_requests.editCanvas = true;
        }
        const bool driven = info.id == "Transform" && std::any_of(m_targets.begin(), m_targets.end(), [&](entt::entity t) {
                                return registry.all_of<BoneSocket>(t);
                            });
        if (driven)
            ImGui::TextDisabled("Driven by the Bone Socket");
        ImGui::BeginDisabled(driven);
        void* data = info.get(scene.registry(), e);
        if (!data)
            ImGui::TextDisabled("Tag");
        else if (info.fields.empty())
            ImGui::TextDisabled("No editable fields");
        else
            for (const FieldInfo& field : info.fields) {
                if (field.visible)
                    drawFieldRow(info, field, data);
            }
        ImGui::EndDisabled();
        if (info.id == "Animator") {
            const Animator& animator = registry.get<Animator>(e);
            if (!animator.controller.empty()) {
                if (ImGui::Button("Open Animator", ImVec2(-1.0f, 0.0f)))
                    m_requests.openAnimator = animator.controller;
                if (animator.graph.graph && !animator.graph.layers.empty()) {
                    const std::string_view state = animator.currentState(0);
                    ImGui::TextDisabled("State: %.*s%s", static_cast<int>(state.size()), state.data(),
                                        animator.isInTransition(0) ? " (in transition)" : "");
                }
            } else if (!animator.clip.empty()) {
                ImGui::TextDisabled("Plays the clip; set a Controller for a state machine");
            }
        }
        if (info.id == "ReflectionProbe") {
            if (ImGui::Button(m_targets.size() > 1 ? "Bake Selected" : "Bake", ImVec2(-1.0f, 0.0f))) {
                for (const entt::entity t : m_targets) {
                    if (registry.all_of<ReflectionProbe>(t))
                        m_requests.bakeProbes.push_back(t);
                }
            }
            ImGui::SetItemTooltip("Captures the scene from this object into a cubemap next to the scene file");
        }
        if (info.id == "SkinnedMeshRenderer") {
            const SkinnedMeshRenderer& skinned = registry.get<SkinnedMeshRenderer>(e);
            ImGui::BeginDisabled(!skinned.skeleton);
            if (ImGui::Button("Open in Animation Viewer", ImVec2(-1.0f, 0.0f))) {
                const Animator* animator = registry.try_get<Animator>(e);
                m_requests.openAnimationViewer =
                    Requests::Viewer{skinned.mesh, skinned.material, animator ? animator->clip : std::string()};
            }
            ImGui::EndDisabled();
        }
    }
    ImGui::PopID();
}

void InspectorPanel::drawFieldRow(const ComponentInfo& info, const FieldInfo& field, void* data)
{
    // Own ID scope: a field may share its label with the header ("Name")
    ImGui::PushID(field.key.c_str());
    const FieldValue before = field.get(data);
    const bool changed = drawField(field, data);
    // The other selected objects follow live, so their values keep matching
    if (changed)
        propagate(info, field, field.get(data));
    if (field.asset != AssetKind::None || field.joint || field.type == FieldType::Enum ||
        field.type == FieldType::Entity) {
        // Drops and picks are complete edits as they happen
        if (changed)
            pushFieldEdit(info, field, before, field.get(data));
    } else if (ImGui::IsItemActivated())
        m_editStart = before;
    if (ImGui::IsItemDeactivated() && m_editStart) {
        const FieldValue after = field.get(data);
        if (ImGui::IsItemDeactivatedAfterEdit() && after != *m_editStart)
            pushFieldEdit(info, field, *m_editStart, after);
        m_editStart.reset();
    }
    ImGui::PopID();
}

void InspectorPanel::setOnAll(const ComponentInfo& info, const FieldInfo& field, const FieldValue& value)
{
    entt::registry& registry = m_scene->registry();
    std::vector<std::unique_ptr<EditCommand>> commands;
    for (entt::entity e : m_targets) {
        void* data = info.has(registry, e) ? info.get(registry, e) : nullptr;
        if (!data)
            continue;
        const FieldValue before = field.get(data);
        if (before == value)
            continue;
        field.set(data, value);
        commands.push_back(setFieldCommand(*m_scene, e, info, field, before, value));
    }
    m_history->push(combine("Edit " + info.name, std::move(commands)));
}

// Name across the top, Tag and Layer under it. Selected objects with different values show "-";
// picking one sets it on all of them.
void InspectorPanel::drawHeader(const ComponentRegistry& components)
{
    entt::registry& registry = m_scene->registry();
    const entt::entity active = m_targets.back();
    const ComponentInfo* nameInfo = components.find("Name");
    const ComponentInfo* tagInfo = components.find("Tag");
    const ComponentInfo* layerInfo = components.find("Layer");
    TagsAndLayers& settings = projectTagsAndLayers();
    ImGui::PushID("##header");

    if (nameInfo && !nameInfo->fields.empty() && sharedByAll(*nameInfo)) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (fieldsMatch(*nameInfo)) {
            FieldInfo field = nameInfo->fields.front();
            field.label = "##name";
            drawFieldRow(*nameInfo, field, nameInfo->get(registry, active));
        } else {
            if (!m_mixedNameEditing)
                m_mixedName[0] = '\0';
            ImGui::InputTextWithHint("##mixedName", "-  (different names)", m_mixedName, sizeof(m_mixedName));
            if (ImGui::IsItemActivated())
                m_mixedNameEditing = true;
            if (ImGui::IsItemDeactivated()) {
                if (ImGui::IsItemDeactivatedAfterEdit() && m_mixedName[0])
                    setOnAll(*nameInfo, nameInfo->fields.front(), std::string(m_mixedName));
                m_mixedNameEditing = false;
            }
        }
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float labelWidth = std::max(ImGui::CalcTextSize("Layer").x, ImGui::CalcTextSize("Tag").x) +
                             style.ItemInnerSpacing.x;
    const float half = (ImGui::GetContentRegionAvail().x - style.ItemSpacing.x) * 0.5f;
    const float comboWidth = std::max(half - labelWidth, 40.0f);

    if (tagInfo && !tagInfo->fields.empty() && sharedByAll(*tagInfo)) {
        const FieldInfo& field = tagInfo->fields.front();
        const std::string current = std::get<std::string>(field.get(tagInfo->get(registry, active)));
        const bool mixed = !fieldsMatch(*tagInfo);
        const float x = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Tag");
        ImGui::SameLine(x + labelWidth);
        ImGui::SetNextItemWidth(comboWidth);
        const std::string preview = mixed ? "-" : settings.hasTag(current) ? current : current + " (missing)";
        if (ImGui::BeginCombo("##tag", preview.c_str())) {
            const auto item = [&](const std::string& tag) {
                if (ImGui::Selectable(tag.c_str(), !mixed && tag == current))
                    setOnAll(*tagInfo, field, tag);
            };
            item(TagsAndLayers::Untagged);
            item(TagsAndLayers::EditorOnly);
            for (const std::string& tag : settings.tags)
                item(tag);
            ImGui::Separator();
            if (ImGui::Selectable("Add Tag..."))
                m_tagsAndLayersOpen = true;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
    }

    if (layerInfo && !layerInfo->fields.empty() && sharedByAll(*layerInfo)) {
        const FieldInfo& field = layerInfo->fields.front();
        const int current = std::get<int>(field.get(layerInfo->get(registry, active)));
        const bool mixed = !fieldsMatch(*layerInfo);
        const float x = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Layer");
        ImGui::SameLine(x + labelWidth);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const std::string preview = mixed ? "-" : settings.layerLabel(current);
        if (ImGui::BeginCombo("##layer", preview.c_str())) {
            for (int i = 0; i < TagsAndLayers::LayerCount; ++i) {
                // Unnamed layers are left out, unless an object is on one
                if (settings.layers[static_cast<std::size_t>(i)].empty() && (mixed || i != current))
                    continue;
                const std::string label = std::to_string(i) + ": " + settings.layerLabel(i);
                if (ImGui::Selectable(label.c_str(), !mixed && i == current))
                    setOnAll(*layerInfo, field, i);
            }
            ImGui::Separator();
            if (ImGui::Selectable("Add Layer..."))
                m_tagsAndLayersOpen = true;
            ImGui::EndCombo();
        }
    }
    ImGui::PopID();
    ImGui::Separator();
}

// Project-wide; saved as soon as an edit is let go
void InspectorPanel::drawTagsAndLayers()
{
    if (!m_tagsAndLayersOpen)
        return;
    ImGui::SetNextWindowSize(ImVec2(340.0f, 520.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Tags & Layers", &m_tagsAndLayersOpen)) {
        ImGui::End();
        return;
    }
    TagsAndLayers& settings = projectTagsAndLayers();
    bool save = false;

    ImGui::SeparatorText("Tags");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Objects keep their tag's text: renaming or removing a tag doesn't change them.");
    ImGui::PopStyleColor();
    ImGui::BeginDisabled();
    char untagged[] = "Untagged";
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::InputText("##untagged", untagged, sizeof(untagged));
    char editorOnly[] = "EditorOnly";
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::InputText("##editoronly", editorOnly, sizeof(editorOnly));
    ImGui::EndDisabled();
    std::size_t removed = SIZE_MAX;
    for (std::size_t i = 0; i < settings.tags.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        char buffer[128];
        std::snprintf(buffer, sizeof(buffer), "%s", settings.tags[i].c_str());
        ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::InputText("##tag", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue) ||
            ImGui::IsItemDeactivatedAfterEdit()) {
            const std::string name = buffer;
            const std::string old = std::exchange(settings.tags[i], std::string());
            const bool valid = !name.empty() && !settings.hasTag(name);
            settings.tags[i] = valid ? name : old;
            save |= valid;
        }
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
            removed = i;
        ImGui::SetItemTooltip("Remove tag");
        ImGui::PopID();
    }
    if (removed < settings.tags.size()) {
        settings.tags.erase(settings.tags.begin() + static_cast<std::ptrdiff_t>(removed));
        save = true;
    }
    ImGui::SetNextItemWidth(-ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
    const bool enter = ImGui::InputTextWithHint("##newTag", "New tag", m_newTag, sizeof(m_newTag),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    const bool add = ImGui::Button("+", ImVec2(ImGui::GetFrameHeight(), 0.0f)) || enter;
    if (add && m_newTag[0] && !settings.hasTag(m_newTag)) {
        settings.tags.emplace_back(m_newTag);
        m_newTag[0] = '\0';
        save = true;
    }

    ImGui::SeparatorText("Layers");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Objects store the layer's number: renaming a layer keeps them on it.");
    ImGui::PopStyleColor();
    if (ImGui::BeginTable("##layers", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("##index", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthStretch);
        for (int i = 0; i < TagsAndLayers::LayerCount; ++i) {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%d", i);
            ImGui::TableNextColumn();
            std::string& name = settings.layers[static_cast<std::size_t>(i)];
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "%s", name.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::BeginDisabled(i == 0);
            if (ImGui::InputTextWithHint("##layer", "(unnamed)", buffer, sizeof(buffer),
                                         ImGuiInputTextFlags_EnterReturnsTrue) ||
                ImGui::IsItemDeactivatedAfterEdit()) {
                if (name != buffer) {
                    name = buffer;
                    save = true;
                }
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::End();

    std::string error;
    if (save && !saveProjectTagsAndLayers(&error))
        m_requests.errors.push_back("Can't save Tags & Layers: " + error);
}

// Unity's 4x4 grid: left, centre, right, stretch by top, middle, bottom, stretch (y down).
// The rect stays where it is; Shift also sets the pivot, Alt also moves it onto the anchors.
void InspectorPanel::drawAnchorPresets(const ComponentInfo& info, Scene& scene, entt::entity e)
{
    static const glm::vec2 Ranges[4] = {{0.0f, 0.0f}, {0.5f, 0.5f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    entt::registry& registry = scene.registry();
    RectTransform& rt = registry.get<RectTransform>(e);
    if (ImGui::Button("Anchor Presets"))
        ImGui::OpenPopup("##anchorPresets");
    if (!ImGui::BeginPopup("##anchorPresets"))
        return;
    ImGui::TextDisabled("Shift: also set pivot   Alt: also set position");
    const ImGuiIO& io = ImGui::GetIO();
    constexpr float cell = 38.0f;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            const glm::vec2 h = Ranges[col], v = Ranges[row];
            ImGui::PushID(row * 4 + col);
            if (col > 0)
                ImGui::SameLine();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::InvisibleButton("##preset", ImVec2(cell, cell));
            const bool current = rt.anchorMin == glm::vec2(h.x, v.x) && rt.anchorMax == glm::vec2(h.y, v.y);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(p, ImVec2(p.x + cell, p.y + cell),
                                ImGui::IsItemHovered() ? IM_COL32(80, 80, 90, 255) : IM_COL32(50, 50, 55, 255), 3.0f);
            if (current)
                draw->AddRect(p, ImVec2(p.x + cell, p.y + cell), IM_COL32(60, 150, 255, 255), 3.0f, 0, 2.0f);
            const ImVec2 lo(p.x + 7.0f, p.y + 7.0f), hi(p.x + cell - 7.0f, p.y + cell - 7.0f);
            draw->AddRect(lo, hi, IM_COL32(150, 150, 150, 255));
            const auto span = [](float from, float to, glm::vec2 range) {
                constexpr float box = 8.0f;
                if (range.x != range.y)
                    return glm::vec2(from, to);
                const float at = from + (to - from) * range.x;
                return glm::vec2(std::clamp(at - box * 0.5f, from, to - box), std::clamp(at + box * 0.5f, from + box, to));
            };
            const glm::vec2 xs = span(lo.x, hi.x, h), ys = span(lo.y, hi.y, v);
            draw->AddRectFilled(ImVec2(xs.x + 2.0f, ys.x + 2.0f), ImVec2(xs.y - 2.0f, ys.y - 2.0f), IM_COL32(220, 90, 90, 255));
            if (clicked) {
                // Each selected object keeps its own rect
                EditContext context{scene, *m_components};
                std::vector<std::unique_ptr<EditCommand>> commands;
                for (entt::entity target : m_targets) {
                    RectTransform& t = registry.get<RectTransform>(target);
                    const RectTransform before = t;
                    const glm::vec2 anchorMin(h.x, v.x), anchorMax(h.y, v.y);
                    glm::vec2 pivot = t.pivot;
                    if (io.KeyShift)
                        pivot = glm::vec2(h.x == h.y ? h.x : 0.5f, v.x == v.y ? v.x : 0.5f);
                    const UIRect* rect = registry.try_get<UIRect>(target);
                    const UIRect* parentRect = registry.try_get<UIRect>(scene.parentOf(target));
                    if (rect && parentRect) {
                        const glm::vec2 size = rect->max - rect->min;
                        const glm::vec2 parentSize = parentRect->max - parentRect->min;
                        const glm::vec2 aMin = parentRect->min + anchorMin * parentSize;
                        const glm::vec2 aMax = parentRect->min + anchorMax * parentSize;
                        t.sizeDelta = size - (aMax - aMin);
                        t.anchoredPosition = rect->min + size * pivot - (aMin + (aMax - aMin) * pivot);
                    }
                    t.anchorMin = anchorMin;
                    t.anchorMax = anchorMax;
                    t.pivot = pivot;
                    if (io.KeyAlt) {
                        t.anchoredPosition = glm::vec2(0.0f);
                        if (h.x != h.y)
                            t.sizeDelta.x = 0.0f;
                        if (v.x != v.y)
                            t.sizeDelta.y = 0.0f;
                    }
                    if (auto command = componentEditCommand(context, target, info, &before, &t, "Anchor Preset"))
                        commands.push_back(std::move(command));
                }
                m_history->push(combine("Anchor Preset", std::move(commands)));
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndPopup();
}

// Lists what some selected object lacks, by category; adding gives it to every one that lacks it.
// Typing searches every category; Enter adds the first match.
void InspectorPanel::drawAddMenu(const char* button, bool scripts, const ComponentRegistry& components)
{
    ImGui::Spacing();
    if (ImGui::Button(button, ImVec2(-1.0f, 0.0f))) {
        m_addFilter[0] = '\0';
        ImGui::OpenPopup(button);
    }
    if (!ImGui::BeginPopup(button))
        return;
    if (ImGui::IsWindowAppearing())
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(260.0f);
    const bool enter = ImGui::InputTextWithHint("##search", "Search", m_addFilter, sizeof(m_addFilter),
                                                ImGuiInputTextFlags_EnterReturnsTrue);

    std::vector<const ComponentInfo*> candidates;
    for (const auto& info : components.all()) {
        if (info->isScript == scripts && info->addable && !info->header && !sharedByAll(*info))
            candidates.push_back(info.get());
    }
    const auto pick = [&](const ComponentInfo* info) {
        m_pendingAdd = info;
        ImGui::CloseCurrentPopup();
    };

    if (m_addFilter[0]) {
        const ComponentInfo* first = nullptr;
        for (const ComponentInfo* info : candidates) {
            if (!containsNoCase(info->name, m_addFilter) && !containsNoCase(info->category, m_addFilter))
                continue;
            if (!first)
                first = info;
            if (ImGui::MenuItem(info->name.c_str(), info->category.empty() ? nullptr : info->category.c_str()))
                pick(info);
        }
        if (enter && first)
            pick(first);
        if (!first)
            ImGui::TextDisabled("No match");
    } else {
        // Categories in the order they were first registered in, then the uncategorized ones
        std::vector<std::string> categories;
        bool uncategorized = false;
        for (const ComponentInfo* info : candidates) {
            if (info->category.empty())
                uncategorized = true;
            else if (std::find(categories.begin(), categories.end(), info->category) == categories.end())
                categories.push_back(info->category);
        }
        for (const std::string& category : categories) {
            if (!ImGui::BeginMenu(category.c_str()))
                continue;
            for (const ComponentInfo* info : candidates) {
                if (info->category == category && ImGui::MenuItem(info->name.c_str()))
                    pick(info);
            }
            ImGui::EndMenu();
        }
        if (!categories.empty() && uncategorized)
            ImGui::Separator();
        for (const ComponentInfo* info : candidates) {
            if (info->category.empty() && ImGui::MenuItem(info->name.c_str()))
                pick(info);
        }
        if (candidates.empty())
            ImGui::TextDisabled("Nothing to add");
    }
    ImGui::EndPopup();
}

// Thumbnail or a plain frame, size x size
static void drawPreview(ThumbnailCache& thumbnails, const std::string& ref, AssetKind kind, float size)
{
    std::error_code ec;
    const auto stamp = fs::last_write_time(assetops::fromRef(ref), ec);
    const ThumbnailCache::Image image = thumbnails.get(ref, kind, stamp);
    if (!image) {
        ImGui::Dummy(ImVec2(size, size));
        return;
    }
    const float scale = size / static_cast<float>(std::max(image.width, image.height));
    const ImVec2 extent(static_cast<float>(image.width) * scale, static_cast<float>(image.height) * scale);
    const auto texture = static_cast<ImTextureID>(image.texture);
    if (image.flipY)
        ImGui::Image(texture, extent, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
    else
        ImGui::Image(texture, extent);
}

void InspectorPanel::drawAsset(const std::string& ref, AssetCache& assets, ThumbnailCache& thumbnails)
{
    const fs::path file = assetops::fromRef(ref);
    const AssetKind kind = assetops::kindOf(file);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        ImGui::TextDisabled("Nothing selected");
        return;
    }

    const std::string name = ref == std::string(AssetsFolder) ? std::string("Assets") : file.filename().string();
    ImGui::TextUnformatted(name.c_str());
    ImGui::TextDisabled("%s  -  %s", assetKindName(kind), assetops::displayPath(ref).c_str());
    ImGui::Separator();

    const float previewSize = std::min(ImGui::GetContentRegionAvail().x, 256.0f);
    switch (kind) {
    case AssetKind::Material:
        drawMaterial(ref, assets, thumbnails);
        break;
    case AssetKind::Texture: {
        drawPreview(thumbnails, ref, kind, previewSize);
        std::error_code stampError;
        const ThumbnailCache::Image image = thumbnails.get(ref, kind, fs::last_write_time(file, stampError));
        if (image)
            ImGui::Text("%d x %d", image.sourceWidth, image.sourceHeight);
        ImGui::TextDisabled("Imported as sRGB color, scaled to the texture array's layer size");
        ImGui::TextDisabled("Sprites and UI images use it at full size");

        ImGui::SeparatorText("Sprite");
        SpriteMeta meta = assets.spriteMeta(ref);
        bool changed = ImGui::DragFloat4("Border", &meta.border.x, 0.5f, 0.0f, 8192.0f, "%.0f");
        bool commit = ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("Left, top, right, bottom, in pixels; Sliced UI images keep them unscaled");
        changed |= ImGui::DragFloat("Pixels Per Unit", &meta.pixelsPerUnit, 1.0f, 1.0f, 10000.0f, "%.0f");
        commit |= ImGui::IsItemDeactivatedAfterEdit();
        int filter = static_cast<int>(meta.filter);
        if (ImGui::Combo("Filter", &filter, "Linear\0Point\0")) {
            meta.filter = static_cast<SpriteFilter>(filter);
            changed = commit = true;
        }
        meta.pixelsPerUnit = std::max(meta.pixelsPerUnit, 1.0f);
        if (changed || commit)
            assets.setSpriteMeta(ref, meta, commit);
        break;
    }
    case AssetKind::Model:
        drawModel(ref, assets, thumbnails);
        break;
    case AssetKind::Prefab:
        if (ImGui::Button("Open Prefab", ImVec2(-1.0f, 0.0f)))
            m_requests.openPrefab = ref;
        if (ImGui::Button("Add to Scene", ImVec2(-1.0f, 0.0f)))
            m_requests.instantiate = ref;
        ImGui::TextDisabled("Or drag it into the Scene view or the Hierarchy");
        break;
    case AssetKind::Scene:
        if (ImGui::Button("Open Scene", ImVec2(-1.0f, 0.0f)))
            m_requests.openScene = ref;
        break;
    case AssetKind::AnimGraph:
        if (ImGui::Button("Open in Animator", ImVec2(-1.0f, 0.0f)))
            m_requests.openAnimator = ref;
        ImGui::TextDisabled("Put it in an Animator's Controller field to use it");
        break;
    case AssetKind::InputActions: {
        if (ImGui::Button("Open in Input Actions", ImVec2(-1.0f, 0.0f)))
            m_requests.openInputActions = ref;
        ImGui::TextDisabled("Put it in a PlayerInput's Actions field to use it");
        if (const std::shared_ptr<const InputActionAsset> asset = inputActionLibrary().get(ref)) {
            for (const InputActionMap& map : asset->maps) {
                ImGui::SeparatorText(map.name.c_str());
                for (const InputAction& action : map.actions) {
                    std::string bindings;
                    for (const InputBinding& binding : action.bindings)
                        bindings += (bindings.empty() ? "" : ", ") + bindingLabel(binding);
                    ImGui::BulletText("%s: %s", action.name.c_str(), bindings.empty() ? "(unbound)" : bindings.c_str());
                }
            }
        }
        break;
    }
    case AssetKind::Folder:
        break;
    default: {
        if (ImGui::Button("Open", ImVec2(-1.0f, 0.0f)))
            openExternally(file);
        if (m_textRef != ref) {
            m_textRef = ref;
            m_text = assetops::readText(file, 32 * 1024).value_or("");
            if (m_text.find('\0') != std::string::npos)
                m_text = "(binary file)";
        }
        if (ImGui::BeginChild("##text", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_HorizontalScrollbar))
            ImGui::TextUnformatted(m_text.c_str(), m_text.c_str() + m_text.size());
        ImGui::EndChild();
        break;
    }
    }
}

// Preview, then what the file holds: meshes, materials (each can be replaced by a .mat asset,
// saved in the model's .meta) and animation clips (dragged onto Animators and Animator states)
void InspectorPanel::drawModel(const std::string& ref, AssetCache& assets, ThumbnailCache& thumbnails)
{
    const AssetCache::ModelInfo* info = assets.modelInfo(ref);
    if (!info) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Can't read this model");
        return;
    }
    const bool hasMeshes = !info->meshes.empty();
    if (hasMeshes) {
        drawPreview(thumbnails, ref, AssetKind::Model, std::min(ImGui::GetContentRegionAvail().x, 256.0f));
        if (info->joints > 0 && ImGui::Button("Open in Animation Viewer", ImVec2(-1.0f, 0.0f)))
            m_requests.openAnimationViewer = Requests::Viewer{ref, {}, {}};
        if (ImGui::Button("Add to Scene", ImVec2(-1.0f, 0.0f)))
            m_requests.instantiate = ref;
        ImGui::TextDisabled("Or drag it into the Scene view or the Hierarchy");
    } else {
        ImGui::TextWrapped("Animation only: its clips play on any model whose skeleton has the same joint names.");
    }
    if (info->joints > 0)
        ImGui::TextDisabled("Skeleton: %zu joints", info->joints);

    const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY;
    const auto tableHeight = [](std::size_t rows) {
        return ImVec2(0.0f, ImGui::GetFrameHeightWithSpacing() * static_cast<float>(std::min<std::size_t>(rows, 8) + 1));
    };

    if (hasMeshes) {
        std::size_t vertices = 0, triangles = 0;
        for (const AssetCache::ModelInfo::Mesh& mesh : info->meshes) {
            vertices += mesh.vertices;
            triangles += mesh.triangles;
        }
        ImGui::SeparatorText(("Meshes (" + std::to_string(info->meshes.size()) + ")").c_str());
        ImGui::TextDisabled("%zu vertices, %zu triangles", vertices, triangles);
        if (ImGui::BeginTable("##meshes", 4, tableFlags, tableHeight(info->meshes.size()))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Mesh", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Tris", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Material", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn("Skin", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableHeadersRow();
            for (const AssetCache::ModelInfo::Mesh& mesh : info->meshes) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(mesh.name.empty() ? "(unnamed)" : mesh.name.c_str());
                ImGui::SetItemTooltip("%s\n%zu vertices, %zu triangles", mesh.name.c_str(), mesh.vertices, mesh.triangles);
                ImGui::TableNextColumn();
                ImGui::Text("%zu", mesh.triangles);
                ImGui::TableNextColumn();
                const bool known = mesh.material >= 0 && static_cast<std::size_t>(mesh.material) < info->materials.size();
                ImGui::TextUnformatted(known ? info->materials[static_cast<std::size_t>(mesh.material)].name.c_str()
                                             : "Default");
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(mesh.skinned ? "yes" : "");
            }
            ImGui::EndTable();
        }
    }

    if (!info->materials.empty()) {
        ImGui::SeparatorText(("Materials (" + std::to_string(info->materials.size()) + ")").c_str());
        ImGui::TextWrapped("Each imported material can be replaced by a material asset. Empty: the "
                           "imported values are used.");
        ModelMeta meta = assets.modelMeta(ref);
        bool changed = false;
        ImGui::PushItemWidth(-110.0f);
        for (std::size_t i = 0; i < info->materials.size(); ++i) {
            const MaterialData& imported = info->materials[i];
            ImGui::PushID(static_cast<int>(i));
            std::string value = meta.materialFor(i, imported.name);
            const std::string label = imported.name.empty() ? "Material " + std::to_string(i) : imported.name;
            if (assetSlot(label.c_str(), AssetKind::Material, value)) {
                meta.setMaterial(i, imported.name, value);
                changed = true;
            }
            if (ImGui::BeginItemTooltip()) {
                const glm::vec3 c = glm::vec3(imported.baseColor);
                ImGui::Text("Imported: %s", label.c_str());
                ImGui::Text("Base color (linear) %.2f %.2f %.2f, alpha %.2f", c.r, c.g, c.b, imported.baseColor.a);
                ImGui::Text("Metallic %.2f, smoothness %.2f%s", imported.metallic, imported.smoothness,
                            imported.transparent ? ", transparent" : "");
                const bool textured =
                    imported.texture >= 0 && static_cast<std::size_t>(imported.texture) < info->textures.size();
                if (textured)
                    ImGui::Text("Base map: %s", info->textures[static_cast<std::size_t>(imported.texture)].name.c_str());
                ImGui::EndTooltip();
            }
            ImGui::PopID();
        }
        ImGui::PopItemWidth();
        if (changed) {
            if (!assets.setModelMeta(ref, meta, true))
                m_requests.errors.push_back("Can't save " + assetops::displayPath(ref) + ".meta");
            thumbnails.invalidate(ref);
        }
        if (ImGui::Button("Extract Materials", ImVec2(-1.0f, 0.0f))) {
            std::string error;
            if (!modelimport::extractMaterials(assets, ref, {}, &error))
                m_requests.errors.push_back("Can't extract materials: " + error);
            thumbnails.invalidate(ref);
            m_requests.refreshProject = true;
        }
        ImGui::SetItemTooltip("Writes a .mat for each imported material (and its texture) into\n\"%s Materials\" "
                              "next to the model, and uses them.\nExisting files there are kept.",
                              fs::path(ref).stem().string().c_str());
    }

    if (!info->clips.empty()) {
        ImGui::SeparatorText(("Animation Clips (" + std::to_string(info->clips.size()) + ")").c_str());
        ImGui::TextDisabled(hasMeshes ? "Drag one onto an Animator; double-click to preview it"
                                      : "Drag one onto an Animator or an Animator state");
        if (ImGui::BeginTable("##clips", 3, tableFlags, tableHeight(info->clips.size()))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Clip", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Frames", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableHeadersRow();
            for (const AssetCache::ModelInfo::Clip& clip : info->clips) {
                const std::string clipRef = ref + "#" + clip.name;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Selectable(clip.name.c_str(), false,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);
                if (hasMeshes && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    m_requests.openAnimationViewer = Requests::Viewer{ref, {}, clipRef};
                if (ImGui::BeginDragDropSource()) {
                    setAssetPayload(clipRef);
                    ImGui::Text("%s", clip.name.c_str());
                    ImGui::EndDragDropSource();
                }
                ImGui::TableNextColumn();
                ImGui::Text("%.2f s", clip.duration);
                ImGui::TableNextColumn();
                ImGui::Text("%u", clip.frames);
            }
            ImGui::EndTable();
        }
    }
}

void InspectorPanel::drawMaterial(const std::string& ref, AssetCache& assets, ThumbnailCache& thumbnails)
{
    const MaterialAsset* current = assets.materialAsset(ref);
    if (!current) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "Can't read this material");
        return;
    }
    MaterialAsset m = *current;
    bool changed = false;

    ImGui::PushItemWidth(-110.0f);
    ImGui::TextDisabled("Shader: Lit (GGX)");
    ImGui::SeparatorText("Surface");
    int surface = static_cast<int>(m.surface);
    if (ImGui::Combo("Surface Type", &surface, "Opaque\0Transparent\0")) {
        m.surface = static_cast<SurfaceType>(surface);
        changed = true;
    }
    ImGui::SetItemTooltip("Transparent: blended by base color alpha times the base map's alpha,\n"
                          "drawn after opaque objects, sorted per object. Doesn't cast shadows.");
    const bool transparent = m.surface == SurfaceType::Transparent;
    if (transparent) {
        changed |= ImGui::Checkbox("Preserve Specular", &m.preserveSpecular);
        ImGui::SetItemTooltip("On: alpha fades only the diffuse part; reflections stay (glass, water).\n"
                              "Off: alpha fades everything (fading an object out).");
    }
    changed |= assetSlot("Base Map", AssetKind::Texture, m.baseMap);
    if (transparent)
        changed |= ImGui::ColorEdit4("Base Color", &m.baseColor.x, ImGuiColorEditFlags_AlphaBar);
    else
        changed |= ImGui::ColorEdit3("Base Color", &m.baseColor.x);
    changed |= ImGui::SliderFloat("Metallic", &m.metallic, 0.0f, 1.0f);
    changed |= ImGui::SliderFloat("Smoothness", &m.smoothness, 0.0f, 1.0f);
    changed |= ImGui::DragFloat2("Tiling", &m.tiling.x, 0.01f);
    changed |= ImGui::DragFloat2("Offset", &m.offset.x, 0.01f);
    ImGui::SeparatorText("Emission");
    changed |= ImGui::ColorEdit3("Emission Color", &m.emission.x);
    changed |= ImGui::DragFloat("Intensity", &m.emissionIntensity, 0.02f, 0.0f, 100.0f);
    ImGui::PopItemWidth();

    if (changed && m != *current) {
        assets.setMaterialAsset(ref, m);
        thumbnails.invalidate(ref);
        if (!m_unsavedMaterial.empty() && m_unsavedMaterial != ref)
            saveMaterial(assets);
        m_unsavedMaterial = ref;
    }

    ImGui::SeparatorText("Preview");
    drawPreview(thumbnails, ref, AssetKind::Material, std::min(ImGui::GetContentRegionAvail().x, 256.0f));
}

// Live edits go to the renderer at once; the file is written when the drag or pick ends
void InspectorPanel::saveMaterial(AssetCache& assets)
{
    if (m_unsavedMaterial.empty() || ImGui::IsAnyItemActive())
        return;
    const std::string ref = std::exchange(m_unsavedMaterial, {});
    const MaterialAsset* material = assets.materialAsset(ref);
    std::string error;
    if (material && !saveMaterialFile(assetops::fromRef(ref).string(), *material, &error))
        m_requests.errors.push_back("Can't save material: " + error);
}
