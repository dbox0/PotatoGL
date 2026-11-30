#include "InputActions.h"

#include "engine/core/Input.h"
#include "engine/core/Paths.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_set>

using json = nlohmann::ordered_json;

static_assert(static_cast<int>(GamepadControl::ButtonCount) <= SDL_GAMEPAD_BUTTON_COUNT);
static_assert(static_cast<int>(GamepadControl::South) == SDL_GAMEPAD_BUTTON_SOUTH);
static_assert(static_cast<int>(GamepadControl::Touchpad) == SDL_GAMEPAD_BUTTON_TOUCHPAD);
static_assert(static_cast<int>(MouseControl::Forward) == SDL_BUTTON_X2);

namespace
{
constexpr int InputActionsVersion = 1;

struct ControlName
{
    InputControl control;
    const char* id;     // after "Keyboard/" etc. in paths
    const char* label;  // shown in the editor
};

InputControl key(SDL_Scancode code) { return {InputDevice::Keyboard, static_cast<std::uint16_t>(code)}; }
InputControl mouse(MouseControl code) { return {InputDevice::Mouse, static_cast<std::uint16_t>(code)}; }
InputControl pad(GamepadControl code) { return {InputDevice::Gamepad, static_cast<std::uint16_t>(code)}; }

std::vector<ControlName> buildNames()
{
    std::vector<ControlName> names;
    // Letters and digits: their own character is the id and the label
    static const char* const letters[] = {"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
                                          "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z"};
    for (int i = 0; i < 26; ++i)
        names.push_back({key(static_cast<SDL_Scancode>(SDL_SCANCODE_A + i)), letters[i], letters[i]});
    static const char* const digits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};
    for (int i = 0; i < 10; ++i)
        names.push_back({key(static_cast<SDL_Scancode>(SDL_SCANCODE_1 + i)), digits[i], digits[i]});
    const ControlName keys[] = {
        {key(SDL_SCANCODE_SPACE), "Space", "Space"},
        {key(SDL_SCANCODE_RETURN), "Enter", "Enter"},
        {key(SDL_SCANCODE_ESCAPE), "Escape", "Escape"},
        {key(SDL_SCANCODE_BACKSPACE), "Backspace", "Backspace"},
        {key(SDL_SCANCODE_TAB), "Tab", "Tab"},
        {key(SDL_SCANCODE_LSHIFT), "LeftShift", "Left Shift"},
        {key(SDL_SCANCODE_RSHIFT), "RightShift", "Right Shift"},
        {key(SDL_SCANCODE_LCTRL), "LeftCtrl", "Left Ctrl"},
        {key(SDL_SCANCODE_RCTRL), "RightCtrl", "Right Ctrl"},
        {key(SDL_SCANCODE_LALT), "LeftAlt", "Left Alt"},
        {key(SDL_SCANCODE_RALT), "RightAlt", "Right Alt"},
        {key(SDL_SCANCODE_LGUI), "LeftMeta", "Left Meta"},
        {key(SDL_SCANCODE_RGUI), "RightMeta", "Right Meta"},
        {key(SDL_SCANCODE_UP), "UpArrow", "Up Arrow"},
        {key(SDL_SCANCODE_DOWN), "DownArrow", "Down Arrow"},
        {key(SDL_SCANCODE_LEFT), "LeftArrow", "Left Arrow"},
        {key(SDL_SCANCODE_RIGHT), "RightArrow", "Right Arrow"},
        {key(SDL_SCANCODE_CAPSLOCK), "CapsLock", "Caps Lock"},
        {key(SDL_SCANCODE_INSERT), "Insert", "Insert"},
        {key(SDL_SCANCODE_DELETE), "Delete", "Delete"},
        {key(SDL_SCANCODE_HOME), "Home", "Home"},
        {key(SDL_SCANCODE_END), "End", "End"},
        {key(SDL_SCANCODE_PAGEUP), "PageUp", "Page Up"},
        {key(SDL_SCANCODE_PAGEDOWN), "PageDown", "Page Down"},
        {key(SDL_SCANCODE_MINUS), "Minus", "-"},
        {key(SDL_SCANCODE_EQUALS), "Equals", "="},
        {key(SDL_SCANCODE_LEFTBRACKET), "LeftBracket", "["},
        {key(SDL_SCANCODE_RIGHTBRACKET), "RightBracket", "]"},
        {key(SDL_SCANCODE_BACKSLASH), "Backslash", "\\"},
        {key(SDL_SCANCODE_SEMICOLON), "Semicolon", ";"},
        {key(SDL_SCANCODE_APOSTROPHE), "Quote", "'"},
        {key(SDL_SCANCODE_GRAVE), "Backquote", "`"},
        {key(SDL_SCANCODE_COMMA), "Comma", ","},
        {key(SDL_SCANCODE_PERIOD), "Period", "."},
        {key(SDL_SCANCODE_SLASH), "Slash", "/"},
        {key(SDL_SCANCODE_F1), "F1", "F1"},
        {key(SDL_SCANCODE_F2), "F2", "F2"},
        {key(SDL_SCANCODE_F3), "F3", "F3"},
        {key(SDL_SCANCODE_F4), "F4", "F4"},
        {key(SDL_SCANCODE_F5), "F5", "F5"},
        {key(SDL_SCANCODE_F6), "F6", "F6"},
        {key(SDL_SCANCODE_F7), "F7", "F7"},
        {key(SDL_SCANCODE_F8), "F8", "F8"},
        {key(SDL_SCANCODE_F9), "F9", "F9"},
        {key(SDL_SCANCODE_F10), "F10", "F10"},
        {key(SDL_SCANCODE_F11), "F11", "F11"},
        {key(SDL_SCANCODE_F12), "F12", "F12"},
        {key(SDL_SCANCODE_KP_0), "Numpad0", "Numpad 0"},
        {key(SDL_SCANCODE_KP_1), "Numpad1", "Numpad 1"},
        {key(SDL_SCANCODE_KP_2), "Numpad2", "Numpad 2"},
        {key(SDL_SCANCODE_KP_3), "Numpad3", "Numpad 3"},
        {key(SDL_SCANCODE_KP_4), "Numpad4", "Numpad 4"},
        {key(SDL_SCANCODE_KP_5), "Numpad5", "Numpad 5"},
        {key(SDL_SCANCODE_KP_6), "Numpad6", "Numpad 6"},
        {key(SDL_SCANCODE_KP_7), "Numpad7", "Numpad 7"},
        {key(SDL_SCANCODE_KP_8), "Numpad8", "Numpad 8"},
        {key(SDL_SCANCODE_KP_9), "Numpad9", "Numpad 9"},
        {key(SDL_SCANCODE_KP_PLUS), "NumpadPlus", "Numpad +"},
        {key(SDL_SCANCODE_KP_MINUS), "NumpadMinus", "Numpad -"},
        {key(SDL_SCANCODE_KP_MULTIPLY), "NumpadMultiply", "Numpad *"},
        {key(SDL_SCANCODE_KP_DIVIDE), "NumpadDivide", "Numpad /"},
        {key(SDL_SCANCODE_KP_ENTER), "NumpadEnter", "Numpad Enter"},
        {key(SDL_SCANCODE_KP_PERIOD), "NumpadPeriod", "Numpad ."},
        {key(SDL_SCANCODE_PRINTSCREEN), "PrintScreen", "Print Screen"},
        {key(SDL_SCANCODE_SCROLLLOCK), "ScrollLock", "Scroll Lock"},
        {key(SDL_SCANCODE_PAUSE), "Pause", "Pause"},
        {key(SDL_SCANCODE_NUMLOCKCLEAR), "NumLock", "Num Lock"},
        {key(SDL_SCANCODE_APPLICATION), "ContextMenu", "Context Menu"},

        {mouse(MouseControl::Left), "Left", "Left Mouse Button"},
        {mouse(MouseControl::Right), "Right", "Right Mouse Button"},
        {mouse(MouseControl::Middle), "Middle", "Middle Mouse Button"},
        {mouse(MouseControl::Back), "Back", "Mouse Back Button"},
        {mouse(MouseControl::Forward), "Forward", "Mouse Forward Button"},
        {mouse(MouseControl::Delta), "Delta", "Mouse Delta"},
        {mouse(MouseControl::DeltaX), "DeltaX", "Mouse Delta X"},
        {mouse(MouseControl::DeltaY), "DeltaY", "Mouse Delta Y"},
        {mouse(MouseControl::Scroll), "Scroll", "Mouse Scroll"},
        {mouse(MouseControl::ScrollX), "ScrollX", "Mouse Scroll X"},
        {mouse(MouseControl::ScrollY), "ScrollY", "Mouse Scroll Y"},

        {pad(GamepadControl::South), "South", "Gamepad South (A / Cross)"},
        {pad(GamepadControl::East), "East", "Gamepad East (B / Circle)"},
        {pad(GamepadControl::West), "West", "Gamepad West (X / Square)"},
        {pad(GamepadControl::North), "North", "Gamepad North (Y / Triangle)"},
        {pad(GamepadControl::LeftShoulder), "LeftShoulder", "Left Shoulder (LB / L1)"},
        {pad(GamepadControl::RightShoulder), "RightShoulder", "Right Shoulder (RB / R1)"},
        {pad(GamepadControl::LeftTrigger), "LeftTrigger", "Left Trigger (LT / L2)"},
        {pad(GamepadControl::RightTrigger), "RightTrigger", "Right Trigger (RT / R2)"},
        {pad(GamepadControl::LeftStick), "LeftStick", "Left Stick"},
        {pad(GamepadControl::RightStick), "RightStick", "Right Stick"},
        {pad(GamepadControl::LeftStickX), "LeftStickX", "Left Stick X"},
        {pad(GamepadControl::LeftStickY), "LeftStickY", "Left Stick Y"},
        {pad(GamepadControl::RightStickX), "RightStickX", "Right Stick X"},
        {pad(GamepadControl::RightStickY), "RightStickY", "Right Stick Y"},
        {pad(GamepadControl::LeftStickUp), "LeftStickUp", "Left Stick Up"},
        {pad(GamepadControl::LeftStickDown), "LeftStickDown", "Left Stick Down"},
        {pad(GamepadControl::LeftStickLeft), "LeftStickLeft", "Left Stick Left"},
        {pad(GamepadControl::LeftStickRight), "LeftStickRight", "Left Stick Right"},
        {pad(GamepadControl::RightStickUp), "RightStickUp", "Right Stick Up"},
        {pad(GamepadControl::RightStickDown), "RightStickDown", "Right Stick Down"},
        {pad(GamepadControl::RightStickLeft), "RightStickLeft", "Right Stick Left"},
        {pad(GamepadControl::RightStickRight), "RightStickRight", "Right Stick Right"},
        {pad(GamepadControl::LeftStickPress), "LeftStickPress", "Left Stick Press (L3)"},
        {pad(GamepadControl::RightStickPress), "RightStickPress", "Right Stick Press (R3)"},
        {pad(GamepadControl::DPad), "DPad", "D-Pad"},
        {pad(GamepadControl::DPadUp), "DPadUp", "D-Pad Up"},
        {pad(GamepadControl::DPadDown), "DPadDown", "D-Pad Down"},
        {pad(GamepadControl::DPadLeft), "DPadLeft", "D-Pad Left"},
        {pad(GamepadControl::DPadRight), "DPadRight", "D-Pad Right"},
        {pad(GamepadControl::Start), "Start", "Gamepad Start"},
        {pad(GamepadControl::Back), "Back", "Gamepad Back / Select"},
        {pad(GamepadControl::Guide), "Guide", "Gamepad Guide / Home"},
        {pad(GamepadControl::Touchpad), "Touchpad", "Gamepad Touchpad"},
        {pad(GamepadControl::Misc1), "Misc1", "Gamepad Misc (Share / Capture)"},
        {pad(GamepadControl::LeftPaddle1), "LeftPaddle1", "Left Paddle 1"},
        {pad(GamepadControl::RightPaddle1), "RightPaddle1", "Right Paddle 1"},
        {pad(GamepadControl::LeftPaddle2), "LeftPaddle2", "Left Paddle 2"},
        {pad(GamepadControl::RightPaddle2), "RightPaddle2", "Right Paddle 2"},
    };
    names.insert(names.end(), std::begin(keys), std::end(keys));
    return names;
}

const std::vector<ControlName>& controlNames()
{
    static const std::vector<ControlName> names = buildNames();
    return names;
}

const ControlName* findName(InputControl control)
{
    for (const ControlName& name : controlNames()) {
        if (name.control == control)
            return &name;
    }
    return nullptr;
}

const char* devicePrefix(InputDevice device)
{
    switch (device) {
    case InputDevice::Keyboard: return "Keyboard";
    case InputDevice::Mouse: return "Mouse";
    case InputDevice::Gamepad: return "Gamepad";
    case InputDevice::None: break;
    }
    return "";
}

float axisDeadzone(float v, float deadzone)
{
    const float a = std::abs(v);
    if (a <= deadzone)
        return 0.0f;
    return std::copysign(std::min((a - deadzone) / std::max(1.0f - deadzone, 1e-4f), 1.0f), v);
}

glm::vec2 radialDeadzone(glm::vec2 v, float deadzone)
{
    const float length = glm::length(v);
    if (length <= deadzone)
        return glm::vec2(0.0f);
    return v / length * std::min((length - deadzone) / std::max(1.0f - deadzone, 1e-4f), 1.0f);
}

glm::vec2 readPad(const Input& input, int index, GamepadControl control, float deadzone)
{
    const auto stick = [&](SDL_GamepadAxis x, SDL_GamepadAxis y) {
        return radialDeadzone(glm::vec2(input.gamepadAxis(index, x), -input.gamepadAxis(index, y)), deadzone);
    };
    const auto button = [&](GamepadControl b) {
        return input.gamepadButton(index, static_cast<SDL_GamepadButton>(b)) ? 1.0f : 0.0f;
    };
    switch (control) {
    case GamepadControl::LeftStickX:
        return {axisDeadzone(input.gamepadAxis(index, SDL_GAMEPAD_AXIS_LEFTX), deadzone), 0.0f};
    case GamepadControl::LeftStickY:
        return {axisDeadzone(-input.gamepadAxis(index, SDL_GAMEPAD_AXIS_LEFTY), deadzone), 0.0f};
    case GamepadControl::RightStickX:
        return {axisDeadzone(input.gamepadAxis(index, SDL_GAMEPAD_AXIS_RIGHTX), deadzone), 0.0f};
    case GamepadControl::RightStickY:
        return {axisDeadzone(-input.gamepadAxis(index, SDL_GAMEPAD_AXIS_RIGHTY), deadzone), 0.0f};
    case GamepadControl::LeftTrigger:
        return {axisDeadzone(input.gamepadAxis(index, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), deadzone), 0.0f};
    case GamepadControl::RightTrigger:
        return {axisDeadzone(input.gamepadAxis(index, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), deadzone), 0.0f};
    case GamepadControl::LeftStick:
        return stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY);
    case GamepadControl::RightStick:
        return stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY);
    case GamepadControl::DPad: {
        glm::vec2 v(button(GamepadControl::DPadRight) - button(GamepadControl::DPadLeft),
                    button(GamepadControl::DPadUp) - button(GamepadControl::DPadDown));
        const float length = glm::length(v);
        return length > 1.0f ? v / length : v;
    }
    case GamepadControl::LeftStickUp: return {std::max(stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY).y, 0.0f), 0.0f};
    case GamepadControl::LeftStickDown: return {std::max(-stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY).y, 0.0f), 0.0f};
    case GamepadControl::LeftStickLeft: return {std::max(-stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY).x, 0.0f), 0.0f};
    case GamepadControl::LeftStickRight: return {std::max(stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY).x, 0.0f), 0.0f};
    case GamepadControl::RightStickUp: return {std::max(stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY).y, 0.0f), 0.0f};
    case GamepadControl::RightStickDown: return {std::max(-stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY).y, 0.0f), 0.0f};
    case GamepadControl::RightStickLeft: return {std::max(-stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY).x, 0.0f), 0.0f};
    case GamepadControl::RightStickRight: return {std::max(stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY).x, 0.0f), 0.0f};
    default:
        if (static_cast<int>(control) < static_cast<int>(GamepadControl::ButtonCount))
            return {button(control), 0.0f};
        return glm::vec2(0.0f);
    }
}

// A composite's part: how far it's pushed, 0..
float partValue(const Input& input, InputControl control, int gamepad, float deadzone)
{
    const glm::vec2 v = readControl(input, control, gamepad, deadzone);
    return controlKind(control) == ControlKind::Vector2 ? glm::length(v) : std::max(v.x, 0.0f);
}

const char* typeName(InputActionType type)
{
    switch (type) {
    case InputActionType::Button: return "Button";
    case InputActionType::Axis: return "Axis";
    case InputActionType::Vector2: return "Vector2";
    }
    return "Button";
}

const char* const AxisParts[] = {"negative", "positive"};
const char* const VectorParts[] = {"up", "down", "left", "right"};

json controlJson(InputControl control) { return controlPath(control); }

InputControl controlFrom(const json& value)
{
    if (!value.is_string())
        return {};
    return parseControlPath(value.get<std::string>()).value_or(InputControl{});
}

float number(const json& object, const char* key, float fallback)
{
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<float>() : fallback;
}
}  // namespace

std::string controlPath(InputControl control)
{
    if (!control.valid())
        return {};
    if (const ControlName* name = findName(control))
        return std::string(devicePrefix(control.device)) + "/" + name->id;
    return std::string(devicePrefix(control.device)) + "/#" + std::to_string(control.code);
}

std::optional<InputControl> parseControlPath(std::string_view path)
{
    if (path.empty())
        return InputControl{};
    const std::size_t slash = path.find('/');
    if (slash == std::string_view::npos)
        return std::nullopt;
    const std::string_view prefix = path.substr(0, slash);
    const std::string_view id = path.substr(slash + 1);
    InputDevice device = InputDevice::None;
    for (InputDevice d : {InputDevice::Keyboard, InputDevice::Mouse, InputDevice::Gamepad}) {
        if (prefix == devicePrefix(d))
            device = d;
    }
    if (device == InputDevice::None || id.empty())
        return std::nullopt;
    if (id[0] == '#') {
        int code = 0;
        if (std::sscanf(std::string(id.substr(1)).c_str(), "%d", &code) != 1 || code < 0 || code > 0xffff)
            return std::nullopt;
        return InputControl{device, static_cast<std::uint16_t>(code)};
    }
    for (const ControlName& name : controlNames()) {
        if (name.control.device == device && id == name.id)
            return name.control;
    }
    return std::nullopt;
}

std::string controlLabel(InputControl control)
{
    if (!control.valid())
        return "None";
    if (const ControlName* name = findName(control))
        return name->label;
    if (control.device == InputDevice::Keyboard) {
        const char* sdlName = SDL_GetScancodeName(static_cast<SDL_Scancode>(control.code));
        if (sdlName && *sdlName)
            return sdlName;
    }
    return std::string(devicePrefix(control.device)) + " #" + std::to_string(control.code);
}

ControlKind controlKind(InputControl control)
{
    if (control.device == InputDevice::Mouse) {
        switch (static_cast<MouseControl>(control.code)) {
        case MouseControl::Delta:
        case MouseControl::Scroll:
            return ControlKind::Vector2;
        case MouseControl::DeltaX:
        case MouseControl::DeltaY:
        case MouseControl::ScrollX:
        case MouseControl::ScrollY:
            return ControlKind::Axis;
        default:
            return ControlKind::Button;
        }
    }
    if (control.device == InputDevice::Gamepad) {
        const int code = control.code;
        if (code >= static_cast<int>(GamepadControl::LeftStick) && code <= static_cast<int>(GamepadControl::DPad))
            return ControlKind::Vector2;
        if (code >= static_cast<int>(GamepadControl::LeftStickX))
            return ControlKind::Axis;
    }
    return ControlKind::Button;
}

const std::vector<InputControl>& allControls()
{
    static const std::vector<InputControl> controls = [] {
        std::vector<InputControl> out;
        for (const ControlName& name : controlNames())
            out.push_back(name.control);
        return out;
    }();
    return controls;
}

glm::vec2 readControl(const Input& input, InputControl control, int gamepad, float deadzone)
{
    switch (control.device) {
    case InputDevice::Keyboard:
        return {input.isKeyDown(static_cast<SDL_Scancode>(control.code)) ? 1.0f : 0.0f, 0.0f};
    case InputDevice::Mouse: {
        const glm::vec2 delta = input.mouseDelta() * glm::vec2(1.0f, -1.0f);
        const glm::vec2 wheel = input.mouseWheel2D();
        switch (static_cast<MouseControl>(control.code)) {
        case MouseControl::Delta: return delta;
        case MouseControl::DeltaX: return {delta.x, 0.0f};
        case MouseControl::DeltaY: return {delta.y, 0.0f};
        case MouseControl::Scroll: return wheel;
        case MouseControl::ScrollX: return {wheel.x, 0.0f};
        case MouseControl::ScrollY: return {wheel.y, 0.0f};
        default: return {input.isMouseDown(control.code) ? 1.0f : 0.0f, 0.0f};
        }
    }
    case InputDevice::Gamepad: {
        const auto c = static_cast<GamepadControl>(control.code);
        if (gamepad >= 0)
            return readPad(input, gamepad, c, deadzone);
        glm::vec2 best(0.0f);
        for (int i = 0; i < input.gamepadCount(); ++i) {
            const glm::vec2 v = readPad(input, i, c, deadzone);
            if (glm::dot(v, v) > glm::dot(best, best))
                best = v;
        }
        return best;
    }
    case InputDevice::None:
        break;
    }
    return glm::vec2(0.0f);
}

const char* bindingPartName(BindingKind kind, int part)
{
    static const char* const axis[] = {"Negative", "Positive"};
    static const char* const vector[] = {"Up", "Down", "Left", "Right"};
    if (kind == BindingKind::Axis1D && part >= 0 && part < 2)
        return axis[part];
    if (kind == BindingKind::Vector2D && part >= 0 && part < 4)
        return vector[part];
    return "Binding";
}

std::string bindingLabel(const InputBinding& binding)
{
    if (binding.kind == BindingKind::Control)
        return controlLabel(binding.controls[0]);
    std::string out;
    for (int i = 0; i < binding.partCount(); ++i) {
        if (i > 0)
            out += " / ";
        out += controlLabel(binding.controls[static_cast<std::size_t>(i)]);
    }
    return out;
}

int InputActionAsset::findMap(std::string_view name) const
{
    for (std::size_t i = 0; i < maps.size(); ++i) {
        if (maps[i].name == name)
            return static_cast<int>(i);
    }
    return -1;
}

std::string saveInputActionsText(const InputActionAsset& asset)
{
    json root = json::object();
    root["version"] = InputActionsVersion;
    json maps = json::array();
    for (const InputActionMap& map : asset.maps) {
        json actions = json::array();
        for (const InputAction& action : map.actions) {
            json a = json::object();
            a["name"] = action.name;
            a["type"] = typeName(action.type);
            a["deadzone"] = action.deadzone;
            if (action.type == InputActionType::Button)
                a["pressPoint"] = action.pressPoint;
            json bindings = json::array();
            for (const InputBinding& binding : action.bindings) {
                json b = json::object();
                switch (binding.kind) {
                case BindingKind::Control:
                    b["path"] = controlJson(binding.controls[0]);
                    break;
                case BindingKind::Axis1D:
                    b["composite"] = "Axis1D";
                    for (int i = 0; i < 2; ++i)
                        b[AxisParts[i]] = controlJson(binding.controls[static_cast<std::size_t>(i)]);
                    break;
                case BindingKind::Vector2D:
                    b["composite"] = "Vector2D";
                    for (int i = 0; i < 4; ++i)
                        b[VectorParts[i]] = controlJson(binding.controls[static_cast<std::size_t>(i)]);
                    if (!binding.normalize)
                        b["normalize"] = false;
                    break;
                }
                if (binding.scale != glm::vec2(1.0f))
                    b["scale"] = json::array({binding.scale.x, binding.scale.y});
                bindings.push_back(std::move(b));
            }
            a["bindings"] = std::move(bindings);
            actions.push_back(std::move(a));
        }
        maps.push_back({{"name", map.name}, {"actions", std::move(actions)}});
    }
    root["maps"] = std::move(maps);
    return root.dump(2);
}

std::optional<InputActionAsset> loadInputActionsText(std::string_view text, std::string* error)
{
    const json root = json::parse(text, nullptr, false);
    const auto fail = [&](const char* message) -> std::optional<InputActionAsset> {
        if (error)
            *error = message;
        return std::nullopt;
    };
    if (root.is_discarded() || !root.is_object())
        return fail("not a JSON object");
    if (const auto version = root.find("version");
        version != root.end() && version->is_number_integer() && version->get<int>() > InputActionsVersion)
        return fail("saved by a newer version");

    InputActionAsset asset;
    const auto maps = root.find("maps");
    if (maps == root.end() || !maps->is_array())
        return asset;
    for (const json& m : *maps) {
        if (!m.is_object())
            continue;
        InputActionMap& map = asset.maps.emplace_back();
        map.name = m.value("name", std::string("Map"));
        const auto actions = m.find("actions");
        if (actions == m.end() || !actions->is_array())
            continue;
        for (const json& a : *actions) {
            if (!a.is_object())
                continue;
            InputAction& action = map.actions.emplace_back();
            action.name = a.value("name", std::string("Action"));
            const std::string type = a.value("type", std::string("Button"));
            action.type = type == "Vector2" ? InputActionType::Vector2
                          : type == "Axis"  ? InputActionType::Axis
                                            : InputActionType::Button;
            action.deadzone = std::clamp(number(a, "deadzone", 0.15f), 0.0f, 0.95f);
            action.pressPoint = std::clamp(number(a, "pressPoint", 0.5f), 0.01f, 1.0f);
            const auto bindings = a.find("bindings");
            if (bindings == a.end() || !bindings->is_array())
                continue;
            for (const json& b : *bindings) {
                if (!b.is_object())
                    continue;
                InputBinding binding;
                const std::string composite = b.value("composite", std::string());
                if (composite == "Axis1D") {
                    binding.kind = BindingKind::Axis1D;
                    for (int i = 0; i < 2; ++i)
                        binding.controls[static_cast<std::size_t>(i)] = b.contains(AxisParts[i]) ? controlFrom(b[AxisParts[i]]) : InputControl{};
                } else if (composite == "Vector2D") {
                    binding.kind = BindingKind::Vector2D;
                    for (int i = 0; i < 4; ++i)
                        binding.controls[static_cast<std::size_t>(i)] = b.contains(VectorParts[i]) ? controlFrom(b[VectorParts[i]]) : InputControl{};
                    binding.normalize = b.value("normalize", true);
                } else {
                    binding.controls[0] = b.contains("path") ? controlFrom(b["path"]) : InputControl{};
                }
                if (const auto scale = b.find("scale"); scale != b.end() && scale->is_array() && scale->size() == 2 &&
                                                        (*scale)[0].is_number() && (*scale)[1].is_number())
                    binding.scale = glm::vec2((*scale)[0].get<float>(), (*scale)[1].get<float>());
                action.bindings.push_back(binding);
            }
        }
    }
    return asset;
}

InputActionAsset defaultInputActions()
{
    const auto control = [](InputControl c, glm::vec2 scale = glm::vec2(1.0f)) {
        InputBinding b;
        b.controls[0] = c;
        b.scale = scale;
        return b;
    };
    const auto vector = [](SDL_Scancode up, SDL_Scancode down, SDL_Scancode left, SDL_Scancode right) {
        InputBinding b;
        b.kind = BindingKind::Vector2D;
        b.controls = {key(up), key(down), key(left), key(right)};
        return b;
    };
    InputActionMap player;
    player.name = "Player";
    InputAction move{"Move", InputActionType::Vector2, {}};
    move.bindings = {vector(SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D),
                     vector(SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT),
                     control(pad(GamepadControl::LeftStick))};
    InputAction look{"Look", InputActionType::Vector2, {}};
    // Mouse delta is in points per frame, the stick -1..1: scale the stick to a similar feel
    look.bindings = {control(mouse(MouseControl::Delta)), control(pad(GamepadControl::RightStick), glm::vec2(8.0f))};
    InputAction jump{"Jump", InputActionType::Button, {}};
    jump.bindings = {control(key(SDL_SCANCODE_SPACE)), control(pad(GamepadControl::South))};
    InputAction sprint{"Sprint", InputActionType::Button, {}};
    sprint.bindings = {control(key(SDL_SCANCODE_LSHIFT)), control(pad(GamepadControl::LeftStickPress))};
    InputAction fire{"Fire", InputActionType::Button, {}};
    fire.bindings = {control(mouse(MouseControl::Left)), control(pad(GamepadControl::RightTrigger))};
    player.actions = {move, look, jump, sprint, fire};

    InputActionAsset asset;
    asset.maps.push_back(std::move(player));
    return asset;
}

void evaluateAction(const InputAction& action, const Input& input, int gamepad, bool keyboardMouse,
                    InputActionState& state)
{
    const auto usable = [&](InputControl c) {
        if (c.device == InputDevice::Gamepad)
            return gamepad != -2;
        return c.valid() && keyboardMouse;
    };
    const float dz = action.deadzone;
    glm::vec2 best(0.0f);
    float bestMagnitude = 0.0f;
    for (const InputBinding& binding : action.bindings) {
        glm::vec2 v(0.0f);
        const auto part = [&](int i) {
            const InputControl c = binding.controls[static_cast<std::size_t>(i)];
            return usable(c) ? partValue(input, c, gamepad, dz) : 0.0f;
        };
        switch (binding.kind) {
        case BindingKind::Control:
            if (usable(binding.controls[0]))
                v = readControl(input, binding.controls[0], gamepad, dz);
            break;
        case BindingKind::Axis1D:
            v = glm::vec2(part(1) - part(0), 0.0f);
            break;
        case BindingKind::Vector2D: {
            v = glm::vec2(part(3) - part(2), part(0) - part(1));
            const float length = glm::length(v);
            if (binding.normalize && length > 1.0f)
                v /= length;
            break;
        }
        }
        v *= binding.scale;
        if (action.type == InputActionType::Axis)
            v.y = 0.0f;
        const float magnitude = glm::length(v);
        if (magnitude > bestMagnitude) {
            bestMagnitude = magnitude;
            best = v;
        }
    }

    const bool wasDown = state.down;
    state.magnitude = bestMagnitude;
    state.value = action.type == InputActionType::Button ? glm::vec2(bestMagnitude, 0.0f) : best;
    state.down = action.type == InputActionType::Button ? bestMagnitude >= action.pressPoint : bestMagnitude > 0.0f;
    state.pressed = state.down && !wasDown;
    state.released = !state.down && wasDown;
}

std::shared_ptr<const InputActionAsset> InputActionLibrary::get(const std::string& ref)
{
    if (const auto it = m_assets.find(ref); it != m_assets.end())
        return it->second;
    std::shared_ptr<const InputActionAsset> loaded;
    std::ifstream file(resourcePath(ref));
    if (file) {
        std::stringstream text;
        text << file.rdbuf();
        std::string error;
        if (std::optional<InputActionAsset> asset = loadInputActionsText(text.str(), &error))
            loaded = std::make_shared<const InputActionAsset>(std::move(*asset));
        else
            std::fprintf(stderr, "[Input] can't read %s: %s\n", ref.c_str(), error.c_str());
    } else {
        std::fprintf(stderr, "[Input] can't open %s\n", ref.c_str());
    }
    m_assets[ref] = loaded;  // a missing file isn't retried every frame
    return loaded;
}

void InputActionLibrary::set(const std::string& ref, std::shared_ptr<const InputActionAsset> asset)
{
    m_assets[ref] = std::move(asset);
    ++m_version;
}

void InputActionLibrary::forget(const std::string& ref)
{
    m_assets.erase(ref);
    ++m_version;
}

InputActionLibrary& inputActionLibrary()
{
    static InputActionLibrary library;
    return library;
}

const InputActionState& noInputAction()
{
    static const InputActionState none;
    return none;
}

namespace
{
// -1 any, -2 none, else the pad's index
int gamepadIndex(PlayerGamepad gamepad)
{
    switch (gamepad) {
    case PlayerGamepad::Any: return -1;
    case PlayerGamepad::None: return -2;
    default: return static_cast<int>(gamepad) - static_cast<int>(PlayerGamepad::First);
    }
}

void resolve(PlayerInput& player, InputActionLibrary& library)
{
    const std::string keepMap =
        player.asset && player.map >= 0 && player.map < static_cast<int>(player.asset->maps.size()) &&
                player.resolvedRef == player.actions && player.resolvedMap == player.defaultMap
            ? player.asset->maps[static_cast<std::size_t>(player.map)].name
            : player.defaultMap;
    player.resolvedRef = player.actions;
    player.resolvedMap = player.defaultMap;
    player.asset = player.actions.empty() ? nullptr : library.get(player.actions);
    player.version = library.version();
    player.states.clear();
    player.map = -1;
    if (!player.asset)
        return;
    for (const InputActionMap& map : player.asset->maps)
        player.states.emplace_back(map.actions.size());
    player.map = player.asset->findMap(keepMap);
    if (player.map < 0 && !player.asset->maps.empty())
        player.map = 0;
}

bool splitName(std::string_view name, std::string_view& map, std::string_view& action)
{
    const std::size_t slash = name.find('/');
    if (slash == std::string_view::npos) {
        action = name;
        return false;
    }
    map = name.substr(0, slash);
    action = name.substr(slash + 1);
    return true;
}

// Indices of name's action, or false
bool locate(const PlayerInput& player, std::string_view name, int& mapIndex, int& actionIndex)
{
    if (!player.asset)
        return false;
    std::string_view mapName, actionName;
    mapIndex = splitName(name, mapName, actionName) ? player.asset->findMap(mapName) : player.map;
    if (mapIndex < 0 || mapIndex >= static_cast<int>(player.asset->maps.size()))
        return false;
    const std::vector<InputAction>& actions = player.asset->maps[static_cast<std::size_t>(mapIndex)].actions;
    for (std::size_t i = 0; i < actions.size(); ++i) {
        if (actions[i].name == actionName) {
            actionIndex = static_cast<int>(i);
            return true;
        }
    }
    return false;
}
}  // namespace

const InputActionState& PlayerInput::action(std::string_view name) const
{
    int m = -1, a = -1;
    if (!locate(*this, name, m, a)) {
        if (asset) {
            static std::unordered_set<std::string> warned;
            if (warned.insert(resolvedRef + ":" + std::string(name)).second)
                std::fprintf(stderr, "[Input] %s has no action \"%.*s\" in map \"%.*s\"\n", resolvedRef.c_str(),
                             static_cast<int>(name.size()), name.data(), static_cast<int>(currentMap().size()),
                             currentMap().data());
        }
        return noInputAction();
    }
    return states[static_cast<std::size_t>(m)][static_cast<std::size_t>(a)];
}

bool PlayerInput::hasAction(std::string_view name) const
{
    int m = -1, a = -1;
    return locate(*this, name, m, a);
}

bool PlayerInput::switchCurrentMap(std::string_view name)
{
    const int index = asset ? asset->findMap(name) : -1;
    if (index < 0)
        return false;
    if (index != map) {
        // The old map's actions read zero from now on, and release
        for (InputActionState& state : states[static_cast<std::size_t>(map >= 0 ? map : index)])
            state = InputActionState{};
        map = index;
    }
    return true;
}

std::string_view PlayerInput::currentMap() const
{
    if (!asset || map < 0 || map >= static_cast<int>(asset->maps.size()))
        return {};
    return asset->maps[static_cast<std::size_t>(map)].name;
}

void updatePlayerInputs(entt::registry& registry, const Input& input)
{
    InputActionLibrary& library = inputActionLibrary();
    for (auto [e, player] : registry.view<PlayerInput>(entt::exclude<Disabled>).each()) {
        if (player.resolvedRef != player.actions || player.resolvedMap != player.defaultMap ||
            player.version != library.version())
            resolve(player, library);
        if (!player.asset || player.map < 0)
            continue;
        const InputActionMap& map = player.asset->maps[static_cast<std::size_t>(player.map)];
        std::vector<InputActionState>& states = player.states[static_cast<std::size_t>(player.map)];
        const int gamepad = gamepadIndex(player.gamepad);
        for (std::size_t i = 0; i < map.actions.size(); ++i)
            evaluateAction(map.actions[i], input, gamepad, player.keyboardMouse, states[i]);
    }
}

PlayerInput* findPlayerInput(Scene& scene, entt::entity e)
{
    entt::registry& registry = scene.registry();
    for (entt::entity it = e; it != entt::null && registry.valid(it);) {
        if (PlayerInput* player = registry.try_get<PlayerInput>(it); player && !registry.all_of<Disabled>(it))
            return player;
        const Relationship* rel = registry.try_get<Relationship>(it);
        it = rel ? rel->parent : entt::null;
    }
    auto view = registry.view<PlayerInput>(entt::exclude<Disabled>);
    return view.begin() == view.end() ? nullptr : &view.get<PlayerInput>(*view.begin());
}
