#include "InputActionsPanel.h"

#include "editor/AssetOps.h"
#include "engine/assets/AssetCache.h"

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_stdinc.h>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>

namespace fs = std::filesystem;

namespace
{
template<typename T>
std::string uniqueName(const std::vector<T>& items, const std::string& base, int skip = -1)
{
    const auto taken = [&](const std::string& name) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (static_cast<int>(i) != skip && items[i].name == name)
                return true;
        }
        return false;
    };
    if (!taken(base))
        return base;
    for (int n = 1;; ++n) {
        const std::string name = base + " " + std::to_string(n);
        if (!taken(name))
            return name;
    }
}

bool containsNoCase(const std::string& text, const char* query)
{
    if (!*query)
        return true;
    std::string a = text, b = query;
    for (std::string* s : {&a, &b})
        std::transform(s->begin(), s->end(), s->begin(), [](unsigned char c) { return std::tolower(c); });
    return a.find(b) != std::string::npos;
}

const char* typeLabel(InputActionType type)
{
    switch (type) {
    case InputActionType::Button: return "Button";
    case InputActionType::Axis: return "Axis";
    case InputActionType::Vector2: return "Vector2";
    }
    return "";
}

const char* kindLabel(BindingKind kind)
{
    switch (kind) {
    case BindingKind::Control: return "Binding";
    case BindingKind::Axis1D: return "1D Axis (Negative / Positive)";
    case BindingKind::Vector2D: return "2D Vector (Up / Down / Left / Right)";
    }
    return "";
}

// A text field over a std::string; true when it changed
bool inputString(const char* label, std::string& value)
{
    char buffer[128];
    std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
    if (ImGui::InputText(label, buffer, sizeof(buffer))) {
        value = buffer;
        return true;
    }
    return false;
}

constexpr ImVec4 ErrorColor(1.0f, 0.45f, 0.4f, 1.0f);
}  // namespace

bool InputActionsPanel::open(const std::string& ref, std::string* error)
{
    const auto text = assetops::readText(assetops::fromRef(ref));
    std::string problem;
    std::optional<InputActionAsset> asset = text ? loadInputActionsText(*text, &problem) : std::nullopt;
    if (!asset) {
        if (error)
            *error = text ? problem : "can't read it";
        return false;
    }
    if (m_ref != ref) {
        m_undo.clear();
        m_redo.clear();
        m_map = 0;
        m_action = -1;
        m_binding = -1;
        m_renaming = Renaming::None;
        m_listenPart = -1;
    }
    m_ref = ref;
    m_asset = std::move(*asset);
    m_committedText = saveInputActionsText(m_asset);
    m_appliedText = m_committedText;
    m_pendingCommit = false;
    focus();
    return true;
}

void InputActionsPanel::close()
{
    m_ref.clear();
    m_asset = InputActionAsset{};
    m_undo.clear();
    m_redo.clear();
    m_listenPart = -1;
    m_renaming = Renaming::None;
}

std::optional<std::string> InputActionsPanel::createAsset(const std::string& dirRef, std::string* error)
{
    const fs::path path = assetops::uniquePath(assetops::fromRef(dirRef), "New Input Actions", ".inputactions");
    if (!assetops::writeText(path, saveInputActionsText(defaultInputActions()) + "\n", error))
        return std::nullopt;
    return assetops::toRef(path);
}

void InputActionsPanel::onAssetMoved(const std::string& from, const std::string& to)
{
    if (!m_ref.empty() && pathIsUnder(m_ref, from)) {
        inputActionLibrary().forget(m_ref);
        m_ref = rebasePath(m_ref, from, to);
    }
}

void InputActionsPanel::onAssetDeleted(const std::string& ref)
{
    if (!m_ref.empty() && pathIsUnder(m_ref, ref))
        close();
}

// --- Selection ---

InputActionMap* InputActionsPanel::map()
{
    return m_map >= 0 && m_map < static_cast<int>(m_asset.maps.size()) ? &m_asset.maps[static_cast<std::size_t>(m_map)]
                                                                       : nullptr;
}

InputAction* InputActionsPanel::action()
{
    InputActionMap* m = map();
    return m && m_action >= 0 && m_action < static_cast<int>(m->actions.size())
               ? &m->actions[static_cast<std::size_t>(m_action)]
               : nullptr;
}

InputBinding* InputActionsPanel::binding()
{
    InputAction* a = action();
    return a && m_binding >= 0 && m_binding < static_cast<int>(a->bindings.size())
               ? &a->bindings[static_cast<std::size_t>(m_binding)]
               : nullptr;
}

void InputActionsPanel::clampSelection()
{
    m_map = std::clamp(m_map, 0, std::max(static_cast<int>(m_asset.maps.size()) - 1, 0));
    if (!action())
        m_action = -1;
    if (!binding())
        m_binding = -1;
}

// --- Saving and history ---

void InputActionsPanel::apply()
{
    inputActionLibrary().set(m_ref, std::make_shared<const InputActionAsset>(m_asset));
    m_appliedText = saveInputActionsText(m_asset);
}

void InputActionsPanel::writeFile()
{
    std::string error;
    if (!assetops::writeText(assetops::fromRef(m_ref), saveInputActionsText(m_asset) + "\n", &error))
        m_requests.errors.push_back("Can't save " + assetops::displayPath(m_ref) + ": " + error);
}

// Changes made this frame go live; once nothing is held any more they're saved and become
// one undo step
void InputActionsPanel::endFrame()
{
    if (m_ref.empty())
        return;
    const std::string text = saveInputActionsText(m_asset);
    if (text != m_appliedText) {
        apply();
        m_pendingCommit = true;
    }
    if (m_pendingCommit && !ImGui::IsAnyItemActive()) {
        m_pendingCommit = false;
        writeFile();
        if (text != m_committedText) {
            m_undo.push_back(m_committedText);
            if (m_undo.size() > 128)
                m_undo.erase(m_undo.begin());
            m_redo.clear();
            m_committedText = text;
        }
    }
}

void InputActionsPanel::restore(const std::string& text)
{
    if (std::optional<InputActionAsset> asset = loadInputActionsText(text)) {
        m_asset = std::move(*asset);
        m_committedText = text;
        apply();
        writeFile();
        m_pendingCommit = false;
        clampSelection();
    }
}

void InputActionsPanel::undo()
{
    if (m_undo.empty())
        return;
    m_redo.push_back(m_committedText);
    const std::string text = m_undo.back();
    m_undo.pop_back();
    restore(text);
}

void InputActionsPanel::redo()
{
    if (m_redo.empty())
        return;
    m_undo.push_back(m_committedText);
    const std::string text = m_redo.back();
    m_redo.pop_back();
    restore(text);
}

// --- Drawing ---

void InputActionsPanel::draw()
{
    m_focused = false;
    if (!m_open) {
        endFrame();
        return;
    }
    if (m_focusRequested) {
        ImGui::SetNextWindowFocus();
        m_focusRequested = false;
    }
    ImGui::SetNextWindowSize(ImVec2(900.0f, 480.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(WindowName, &m_open)) {
        ImGui::End();
        endFrame();
        return;
    }
    m_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (m_ref.empty()) {
        ImGui::TextDisabled("No Input Actions asset open.");
        ImGui::TextDisabled("Double-click one in the Project window, or make one with Create > Input Actions.");
        ImGui::End();
        return;
    }
    clampSelection();
    drawToolbar();
    ImGui::Separator();

    if (ImGui::BeginTable("##columns", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("Action Maps", ImGuiTableColumnFlags_WidthStretch, 0.22f);
        ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthStretch, 0.38f);
        ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch, 0.40f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        if (ImGui::BeginChild("##maps"))
            drawMaps();
        ImGui::EndChild();
        ImGui::TableSetColumnIndex(1);
        if (ImGui::BeginChild("##actions"))
            drawActions();
        ImGui::EndChild();
        ImGui::TableSetColumnIndex(2);
        if (ImGui::BeginChild("##properties"))
            drawProperties();
        ImGui::EndChild();
        ImGui::EndTable();
    }

    if (m_openListenPopup) {
        ImGui::OpenPopup("Listening##input");
        m_openListenPopup = false;
    }
    drawListenPopup();
    handleShortcuts();
    endFrame();
    ImGui::End();
}

void InputActionsPanel::drawToolbar()
{
    if (ImGui::SmallButton(assetops::displayPath(m_ref).c_str()))
        m_requests.ping = m_ref;
    ImGui::SetItemTooltip("Show in the Project window");
    ImGui::SameLine();
    ImGui::BeginDisabled(m_undo.empty());
    if (ImGui::SmallButton("Undo"))
        undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_redo.empty());
    if (ImGui::SmallButton("Redo"))
        redo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("Saved as you edit. Scripts read actions with ctx.action(\"Name\") through a PlayerInput.");
}

void InputActionsPanel::beginRename(Renaming what, int index, const std::string& current)
{
    m_renaming = what;
    m_renameIndex = index;
    std::snprintf(m_renameBuffer, sizeof(m_renameBuffer), "%s", current.c_str());
    m_renameFocus = true;
}

// The inline field of the item being renamed; commits on Enter or click away, Esc cancels
bool InputActionsPanel::drawRenameField()
{
    ImGui::SetNextItemWidth(-1.0f);
    if (m_renameFocus) {
        ImGui::SetKeyboardFocusHere();
        m_renameFocus = false;
    }
    const bool enter = ImGui::InputText("##rename", m_renameBuffer, sizeof(m_renameBuffer),
                                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    const bool cancel = ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (cancel) {
        m_renaming = Renaming::None;
        return true;
    }
    if (enter || ImGui::IsItemDeactivated()) {
        const std::string name = m_renameBuffer;
        if (!name.empty()) {
            if (m_renaming == Renaming::Map && m_renameIndex < static_cast<int>(m_asset.maps.size()))
                m_asset.maps[static_cast<std::size_t>(m_renameIndex)].name = uniqueName(m_asset.maps, name, m_renameIndex);
            else if (m_renaming == Renaming::Action && map() && m_renameIndex < static_cast<int>(map()->actions.size()))
                map()->actions[static_cast<std::size_t>(m_renameIndex)].name =
                    uniqueName(map()->actions, name, m_renameIndex);
        }
        m_renaming = Renaming::None;
    }
    return true;
}

void InputActionsPanel::drawMaps()
{
    ImGui::TextUnformatted("Action Maps");
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() + ImGui::GetCursorPosX() -
                    ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::SmallButton("+##map")) {
        InputActionMap m;
        m.name = uniqueName(m_asset.maps, "New Map");
        m_asset.maps.push_back(std::move(m));
        m_map = static_cast<int>(m_asset.maps.size()) - 1;
        m_action = m_binding = -1;
        beginRename(Renaming::Map, m_map, m_asset.maps.back().name);
    }
    ImGui::SetItemTooltip("Add an action map");
    ImGui::Separator();

    int remove = -1, duplicate = -1;
    for (std::size_t i = 0; i < m_asset.maps.size(); ++i) {
        const int index = static_cast<int>(i);
        ImGui::PushID(index);
        if (m_renaming == Renaming::Map && m_renameIndex == index) {
            drawRenameField();
        } else {
            if (ImGui::Selectable(m_asset.maps[i].name.c_str(), m_map == index && m_action < 0,
                                  ImGuiSelectableFlags_AllowDoubleClick)) {
                if (m_map != index)
                    m_action = m_binding = -1;
                m_map = index;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    beginRename(Renaming::Map, index, m_asset.maps[i].name);
            }
            if (m_map == index && m_action >= 0) {
                // The map of the selected action: marked, not highlighted
                const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_HeaderActive));
            }
            if (ImGui::BeginPopupContextItem()) {
                m_map = index;
                if (ImGui::MenuItem("Rename", "F2"))
                    beginRename(Renaming::Map, index, m_asset.maps[i].name);
                if (ImGui::MenuItem("Duplicate"))
                    duplicate = index;
                if (ImGui::MenuItem("Delete", "Del"))
                    remove = index;
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
    }
    if (duplicate >= 0) {
        InputActionMap copy = m_asset.maps[static_cast<std::size_t>(duplicate)];
        copy.name = uniqueName(m_asset.maps, copy.name);
        m_asset.maps.insert(m_asset.maps.begin() + duplicate + 1, std::move(copy));
        m_map = duplicate + 1;
        m_action = m_binding = -1;
    }
    if (remove >= 0) {
        m_asset.maps.erase(m_asset.maps.begin() + remove);
        m_action = m_binding = -1;
        clampSelection();
    }
    if (m_asset.maps.empty())
        ImGui::TextDisabled("No maps. Add one with +.");
}

void InputActionsPanel::drawActionMenu(int index)
{
    InputActionMap* m = map();
    InputAction& a = m->actions[static_cast<std::size_t>(index)];
    m_action = index;
    if (ImGui::MenuItem("Add Binding")) {
        m_binding = -1;
        addBinding(BindingKind::Control);
    }
    if (ImGui::MenuItem("Add Positive / Negative Binding")) {
        m_binding = -1;
        addBinding(BindingKind::Axis1D);
    }
    if (ImGui::MenuItem("Add Up / Down / Left / Right Binding", nullptr, false, a.type == InputActionType::Vector2)) {
        m_binding = -1;
        addBinding(BindingKind::Vector2D);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Rename", "F2"))
        beginRename(Renaming::Action, index, a.name);
    if (ImGui::MenuItem("Duplicate")) {
        InputAction copy = a;
        copy.name = uniqueName(m->actions, copy.name);
        m->actions.insert(m->actions.begin() + index + 1, std::move(copy));
        m_action = index + 1;
        m_binding = -1;
    }
    if (ImGui::MenuItem("Delete", "Del")) {
        m_binding = -1;
        deleteSelection();
    }
}

void InputActionsPanel::drawActions()
{
    InputActionMap* m = map();
    ImGui::TextUnformatted("Actions");
    if (m) {
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() + ImGui::GetCursorPosX() -
                        ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::SmallButton("+##action")) {
            InputAction a;
            a.name = uniqueName(m->actions, "New Action");
            m->actions.push_back(std::move(a));
            m_action = static_cast<int>(m->actions.size()) - 1;
            m_binding = -1;
            beginRename(Renaming::Action, m_action, m->actions.back().name);
        }
        ImGui::SetItemTooltip("Add an action");
    }
    ImGui::Separator();
    if (!m) {
        ImGui::TextDisabled("Add an action map first.");
        return;
    }

    for (std::size_t i = 0; i < m->actions.size() && map(); ++i) {
        const int index = static_cast<int>(i);
        InputAction& a = m->actions[i];
        ImGui::PushID(index);
        if (m_renaming == Renaming::Action && m_renameIndex == index) {
            drawRenameField();
            ImGui::PopID();
            continue;
        }
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                                   ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
        if (m_action == index && m_binding < 0)
            flags |= ImGuiTreeNodeFlags_Selected;
        if (a.bindings.empty())
            flags |= ImGuiTreeNodeFlags_Leaf;
        const bool open = ImGui::TreeNodeEx("##action", flags, "%s", a.name.c_str());
        {
            // The type, right-aligned on the node's row
            const char* type = typeLabel(a.type);
            const ImVec2 max = ImGui::GetItemRectMax(), min = ImGui::GetItemRectMin();
            const ImVec2 size = ImGui::CalcTextSize(type);
            ImGui::GetWindowDrawList()->AddText(
                ImVec2(max.x - size.x - ImGui::GetStyle().FramePadding.x, min.y + (max.y - min.y - size.y) * 0.5f),
                ImGui::GetColorU32(ImGuiCol_TextDisabled), type);
        }
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            m_action = index;
            m_binding = -1;
        }
        bool menuOpen = false;
        if (ImGui::BeginPopupContextItem()) {
            menuOpen = true;  // it may add or remove actions: a is stale after it
            drawActionMenu(index);
            ImGui::EndPopup();
        }
        if (open) {
            if (!menuOpen && map() && index < static_cast<int>(map()->actions.size())) {
                for (std::size_t j = 0; j < a.bindings.size(); ++j) {
                    const int b = static_cast<int>(j);
                    const InputBinding& binding = a.bindings[j];
                    ImGui::PushID(b);
                    std::string label = bindingLabel(binding);
                    if (binding.kind == BindingKind::Axis1D)
                        label = "1D Axis: " + label;
                    else if (binding.kind == BindingKind::Vector2D)
                        label = "2D Vector: " + label;
                    if (ImGui::Selectable(label.c_str(), m_action == index && m_binding == b)) {
                        m_action = index;
                        m_binding = b;
                    }
                    if (ImGui::BeginPopupContextItem()) {
                        m_action = index;
                        m_binding = b;
                        if (ImGui::MenuItem("Delete", "Del"))
                            deleteSelection();
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (m->actions.empty())
        ImGui::TextDisabled("No actions. Add one with +.");
}

void InputActionsPanel::drawProperties()
{
    ImGui::TextUnformatted("Properties");
    ImGui::Separator();
    InputAction* a = action();
    if (InputBinding* b = binding()) {
        drawBindingProperties(*a, *b);
    } else if (a) {
        drawActionProperties(*a);
    } else if (InputActionMap* m = map()) {
        ImGui::SetNextItemWidth(-1.0f);
        std::string name = m->name;
        if (inputString("##mapName", name) && !name.empty())
            m->name = uniqueName(m_asset.maps, name, m_map);
        ImGui::TextDisabled("%zu actions", m->actions.size());
        ImGui::TextWrapped("A PlayerInput reads one map at a time: its Default Map, or the one a script "
                           "switches to with switchCurrentMap(\"%s\").",
                           m->name.c_str());
    } else {
        ImGui::TextDisabled("Nothing selected");
    }
}

void InputActionsPanel::drawActionProperties(InputAction& a)
{
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.0f);
    std::string name = a.name;
    if (inputString("Name", name) && !name.empty())
        a.name = uniqueName(map()->actions, name, m_action);

    int type = static_cast<int>(a.type);
    if (ImGui::Combo("Action Type", &type, "Button\0Axis\0Vector2\0")) {
        a.type = static_cast<InputActionType>(type);
        // 2D composites only make sense for a Vector2
        if (a.type != InputActionType::Vector2) {
            for (InputBinding& b : a.bindings) {
                if (b.kind == BindingKind::Vector2D) {
                    b.kind = BindingKind::Axis1D;
                    b.controls = {b.controls[2], b.controls[3], {}, {}};  // left / right
                }
            }
        }
    }
    switch (a.type) {
    case InputActionType::Button:
        ImGui::TextDisabled("isPressed / wasPressedThisFrame / wasReleasedThisFrame");
        break;
    case InputActionType::Axis:
        ImGui::TextDisabled("readFloat(): -1..1 for sticks and composites");
        break;
    case InputActionType::Vector2:
        ImGui::TextDisabled("readVector2(): +X right, +Y up");
        break;
    }
    ImGui::SliderFloat("Deadzone", &a.deadzone, 0.0f, 0.95f, "%.2f");
    ImGui::SetItemTooltip("Gamepad sticks and triggers read 0 below this, then 0..1 from it");
    if (a.type == InputActionType::Button) {
        ImGui::SliderFloat("Press Point", &a.pressPoint, 0.01f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("Pressed from this value on: for triggers and sticks bound to a button");
    }
    ImGui::PopItemWidth();

    ImGui::Spacing();
    ImGui::SeparatorText("Bindings");
    if (ImGui::Button("Add Binding"))
        addBinding(BindingKind::Control);
    ImGui::SameLine();
    if (ImGui::Button("Add 1D Axis"))
        addBinding(BindingKind::Axis1D);
    ImGui::SetItemTooltip("Negative and positive controls, e.g. Q / E");
    if (a.type == InputActionType::Vector2) {
        ImGui::SameLine();
        if (ImGui::Button("Add 2D Vector"))
            addBinding(BindingKind::Vector2D);
        ImGui::SetItemTooltip("Up, down, left and right controls, e.g. W / S / A / D");
    }
    if (a.bindings.empty())
        ImGui::TextColored(ErrorColor, "No bindings: the action always reads zero");
}

void InputActionsPanel::drawBindingProperties(InputAction& a, InputBinding& b)
{
    ImGui::TextUnformatted(kindLabel(b.kind));
    ImGui::TextDisabled("of %s (%s)", a.name.c_str(), typeLabel(a.type));
    ImGui::Spacing();

    const float labelWidth = ImGui::CalcTextSize("Negative").x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    for (int part = 0; part < b.partCount(); ++part) {
        ImGui::PushID(part);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(b.kind == BindingKind::Control ? "Path" : bindingPartName(b.kind, part));
        ImGui::SameLine(labelWidth);
        InputControl& control = b.controls[static_cast<std::size_t>(part)];
        controlPicker("##control", control);
        ImGui::SameLine();
        if (ImGui::Button("Listen"))
            startListening(part);
        ImGui::SetItemTooltip("Press the key, mouse button or gamepad control to bind");
        ImGui::PopID();
    }

    ImGui::Spacing();
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 7.0f);
    const bool vector = a.type == InputActionType::Vector2 &&
                        (b.kind == BindingKind::Vector2D ||
                         (b.kind == BindingKind::Control && controlKind(b.controls[0]) == ControlKind::Vector2));
    if (vector) {
        ImGui::DragFloat2("Scale", &b.scale.x, 0.01f);
        ImGui::SetItemTooltip("Multiplies the value: sensitivity; a negative axis inverts it");
    } else {
        ImGui::DragFloat("Scale", &b.scale.x, 0.01f);
        ImGui::SetItemTooltip("Multiplies the value; negative inverts it");
    }
    if (b.kind == BindingKind::Vector2D) {
        ImGui::Checkbox("Normalize", &b.normalize);
        ImGui::SetItemTooltip("Diagonals have length 1 instead of 1.41");
    }
    ImGui::PopItemWidth();

    // Controls that don't fit the action
    for (int part = 0; part < b.partCount(); ++part) {
        const InputControl c = b.controls[static_cast<std::size_t>(part)];
        if (!c.valid()) {
            ImGui::TextColored(ErrorColor, "%s has no control", b.kind == BindingKind::Control
                                                                   ? "The binding"
                                                                   : bindingPartName(b.kind, part));
        } else if (b.kind == BindingKind::Control && a.type == InputActionType::Vector2 &&
                   controlKind(c) != ControlKind::Vector2) {
            ImGui::TextDisabled("A %s control gives only X here; use a 2D Vector composite for buttons",
                                controlKind(c) == ControlKind::Button ? "button" : "one-axis");
        }
    }

    ImGui::Spacing();
    if (ImGui::Button("Delete Binding"))
        deleteSelection();
}

bool InputActionsPanel::controlPicker(const char* id, InputControl& control)
{
    bool changed = false;
    const float listenWidth = ImGui::CalcTextSize("Listen").x + ImGui::GetStyle().FramePadding.x * 2.0f +
                              ImGui::GetStyle().ItemSpacing.x;
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
    const std::string label = controlLabel(control) + id;
    if (ImGui::Button(label.c_str(), ImVec2(std::max(ImGui::GetContentRegionAvail().x - listenWidth, 60.0f), 0.0f))) {
        m_controlFilter[0] = '\0';
        ImGui::OpenPopup("##pick");
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (control.valid())
        ImGui::SetItemTooltip("%s", controlPath(control).c_str());

    ImGui::SetNextWindowSizeConstraints(ImVec2(280.0f, 0.0f), ImVec2(400.0f, 420.0f));
    if (ImGui::BeginPopup("##pick")) {
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##filter", "Search", m_controlFilter, sizeof(m_controlFilter));
        if (ImGui::BeginChild("##list", ImVec2(0.0f, 340.0f))) {
            if (ImGui::Selectable("None", !control.valid())) {
                control = {};
                changed = true;
            }
            InputDevice device = InputDevice::None;
            for (const InputControl& c : allControls()) {
                const std::string name = controlLabel(c);
                if (!containsNoCase(name, m_controlFilter) && !containsNoCase(controlPath(c), m_controlFilter))
                    continue;
                if (c.device != device) {
                    device = c.device;
                    ImGui::SeparatorText(device == InputDevice::Keyboard ? "Keyboard"
                                         : device == InputDevice::Mouse  ? "Mouse"
                                                                         : "Gamepad");
                }
                ImGui::PushID(static_cast<int>(c.device) * 65536 + c.code);
                if (ImGui::Selectable(name.c_str(), c == control)) {
                    control = c;
                    changed = true;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        if (changed)
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return changed;
}

void InputActionsPanel::addBinding(BindingKind kind)
{
    InputAction* a = action();
    if (!a)
        return;
    InputBinding b;
    b.kind = kind;
    a->bindings.push_back(b);
    m_binding = static_cast<int>(a->bindings.size()) - 1;
}

void InputActionsPanel::deleteSelection()
{
    if (binding()) {
        InputAction* a = action();
        a->bindings.erase(a->bindings.begin() + m_binding);
        m_binding = -1;
    } else if (action()) {
        map()->actions.erase(map()->actions.begin() + m_action);
        m_action = -1;
    } else if (map()) {
        m_asset.maps.erase(m_asset.maps.begin() + m_map);
        m_action = m_binding = -1;
    }
    clampSelection();
}

// --- Listen ---

void InputActionsPanel::startListening(int part)
{
    m_listenPart = part;
    m_listenArmed = false;
    m_openListenPopup = true;
}

InputControl InputActionsPanel::listenedAxis(GamepadControl stickX, GamepadControl stickY, GamepadControl up,
                                             GamepadControl down, GamepadControl left, GamepadControl right,
                                             GamepadControl stick, float x, float y) const
{
    const InputAction* a = const_cast<InputActionsPanel*>(this)->action();
    const InputBinding* b = const_cast<InputActionsPanel*>(this)->binding();
    const bool horizontal = std::abs(x) >= std::abs(y);
    const auto pad = [](GamepadControl c) { return InputControl{InputDevice::Gamepad, static_cast<std::uint16_t>(c)}; };
    if (b && b->kind == BindingKind::Control && a) {
        if (a->type == InputActionType::Vector2)
            return pad(stick);
        if (a->type == InputActionType::Axis)
            return pad(horizontal ? stickX : stickY);
    }
    // A button or a composite's part: the direction it was pushed (+Y up)
    if (horizontal)
        return pad(x > 0.0f ? right : left);
    return pad(y > 0.0f ? up : down);
}

void InputActionsPanel::finishListening(InputControl control)
{
    if (InputBinding* b = binding(); b && m_listenPart >= 0 && m_listenPart < b->partCount())
        b->controls[static_cast<std::size_t>(m_listenPart)] = control;
    m_listenPart = -1;
}

void InputActionsPanel::pollListening()
{
    int keyCount = 0;
    const bool* keys = SDL_GetKeyboardState(&keyCount);
    const SDL_MouseButtonFlags mouse = SDL_GetMouseState(nullptr, nullptr);
    int padCount = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&padCount);

    if (!m_listenArmed) {
        // Wait for the click on Listen to be let go, then remember what's held
        if (mouse != 0) {
            SDL_free(ids);
            return;
        }
        m_keysHeld.assign(keys, keys + keyCount);
        m_mouseHeld = 0;
        m_padsHeld.clear();
        for (int i = 0; i < padCount; ++i) {
            SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]);
            if (!g)
                continue;
            PadHeld held;
            held.id = ids[i];
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && b < 32; ++b)
                held.buttons[static_cast<std::size_t>(b)] = SDL_GetGamepadButton(g, static_cast<SDL_GamepadButton>(b));
            for (int x = 0; x < SDL_GAMEPAD_AXIS_COUNT && x < 8; ++x)
                held.axes[static_cast<std::size_t>(x)] = SDL_GetGamepadAxis(g, static_cast<SDL_GamepadAxis>(x)) / 32767.0f;
            m_padsHeld.push_back(held);
        }
        m_listenArmed = true;
        SDL_free(ids);
        return;
    }

    std::optional<InputControl> found;
    m_keysHeld.resize(static_cast<std::size_t>(keyCount), false);
    for (int k = 0; k < keyCount && !found; ++k) {
        const bool now = keys[k];
        if (now && !m_keysHeld[static_cast<std::size_t>(k)] && k != SDL_SCANCODE_ESCAPE)
            found = InputControl{InputDevice::Keyboard, static_cast<std::uint16_t>(k)};
        m_keysHeld[static_cast<std::size_t>(k)] = m_keysHeld[static_cast<std::size_t>(k)] && now;
    }
    // Clicks on the popup's Cancel button don't count
    const bool overPopup = ImGui::IsMouseHoveringRect(ImVec2(m_cancelMin.x, m_cancelMin.y), ImVec2(m_cancelMax.x, m_cancelMax.y));
    const SDL_MouseButtonFlags pressed = mouse & ~m_mouseHeld;
    m_mouseHeld &= mouse;
    if (!found && pressed && !overPopup) {
        for (int button = SDL_BUTTON_LEFT; button <= SDL_BUTTON_X2; ++button) {
            if (pressed & SDL_BUTTON_MASK(button)) {
                found = InputControl{InputDevice::Mouse, static_cast<std::uint16_t>(button)};
                break;
            }
        }
    }
    for (int i = 0; i < padCount && !found; ++i) {
        SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]);
        if (!g)
            continue;
        auto held = std::find_if(m_padsHeld.begin(), m_padsHeld.end(), [&](const PadHeld& p) { return p.id == ids[i]; });
        if (held == m_padsHeld.end()) {
            held = m_padsHeld.insert(m_padsHeld.end(), PadHeld{ids[i], {}, {}});
        }
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && b < 32 && !found; ++b) {
            const bool now = SDL_GetGamepadButton(g, static_cast<SDL_GamepadButton>(b));
            if (now && !held->buttons[static_cast<std::size_t>(b)])
                found = InputControl{InputDevice::Gamepad, static_cast<std::uint16_t>(b)};
            held->buttons[static_cast<std::size_t>(b)] = held->buttons[static_cast<std::size_t>(b)] && now;
        }
        float axes[8] = {};
        for (int x = 0; x < SDL_GAMEPAD_AXIS_COUNT && x < 8; ++x)
            axes[x] = SDL_GetGamepadAxis(g, static_cast<SDL_GamepadAxis>(x)) / 32767.0f;
        const auto pushed = [&](int axis) {
            return std::abs(axes[axis]) > 0.6f && std::abs(held->axes[static_cast<std::size_t>(axis)]) < 0.3f;
        };
        if (!found && (pushed(SDL_GAMEPAD_AXIS_LEFTX) || pushed(SDL_GAMEPAD_AXIS_LEFTY)))
            found = listenedAxis(GamepadControl::LeftStickX, GamepadControl::LeftStickY, GamepadControl::LeftStickUp,
                                 GamepadControl::LeftStickDown, GamepadControl::LeftStickLeft,
                                 GamepadControl::LeftStickRight, GamepadControl::LeftStick, axes[SDL_GAMEPAD_AXIS_LEFTX],
                                 -axes[SDL_GAMEPAD_AXIS_LEFTY]);
        if (!found && (pushed(SDL_GAMEPAD_AXIS_RIGHTX) || pushed(SDL_GAMEPAD_AXIS_RIGHTY)))
            found = listenedAxis(GamepadControl::RightStickX, GamepadControl::RightStickY,
                                 GamepadControl::RightStickUp, GamepadControl::RightStickDown,
                                 GamepadControl::RightStickLeft, GamepadControl::RightStickRight,
                                 GamepadControl::RightStick, axes[SDL_GAMEPAD_AXIS_RIGHTX],
                                 -axes[SDL_GAMEPAD_AXIS_RIGHTY]);
        if (!found && pushed(SDL_GAMEPAD_AXIS_LEFT_TRIGGER))
            found = InputControl{InputDevice::Gamepad, static_cast<std::uint16_t>(GamepadControl::LeftTrigger)};
        if (!found && pushed(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))
            found = InputControl{InputDevice::Gamepad, static_cast<std::uint16_t>(GamepadControl::RightTrigger)};
        for (int x = 0; x < 8; ++x) {
            if (std::abs(axes[x]) < 0.3f)
                held->axes[static_cast<std::size_t>(x)] = 0.0f;  // back at rest: may be pushed again
        }
    }
    SDL_free(ids);
    if (found)
        finishListening(*found);
}

void InputActionsPanel::drawListenPopup()
{
    if (!ImGui::BeginPopupModal("Listening##input", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    if (m_listenPart < 0 || !binding()) {
        m_listenPart = -1;
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const InputBinding& b = *binding();
    ImGui::Text("Binding %s of %s", b.kind == BindingKind::Control ? "the control" : bindingPartName(b.kind, m_listenPart),
                action() ? action()->name.c_str() : "");
    ImGui::TextUnformatted("Press a key, mouse button or gamepad control...");
    ImGui::TextDisabled("Esc cancels. For mouse movement and scrolling, pick from the list.");
    ImGui::Spacing();
    // Polled before the button, so a Space or Enter that binds can't also press it
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        m_listenPart = -1;
    else
        pollListening();
    if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f)))
        m_listenPart = -1;
    m_cancelMin = glm::vec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y);
    m_cancelMax = glm::vec2(ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y);
    if (m_listenPart < 0)
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void InputActionsPanel::handleShortcuts()
{
    if (!m_focused || ImGui::GetIO().WantTextInput || m_listenPart >= 0 || m_renaming != Renaming::None)
        return;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_RouteFocused))
        undo();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_RouteFocused) ||
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_RouteFocused))
        redo();
    if (ImGui::IsAnyItemActive())
        return;
    if (ImGui::Shortcut(ImGuiKey_Delete, ImGuiInputFlags_RouteFocused))
        deleteSelection();
    if (ImGui::Shortcut(ImGuiKey_F2, ImGuiInputFlags_RouteFocused)) {
        if (InputAction* a = action(); a && m_binding < 0)
            beginRename(Renaming::Action, m_action, a->name);
        else if (InputActionMap* m = map(); m && m_action < 0)
            beginRename(Renaming::Map, m_map, m->name);
    }
}
