#pragma once

// Input Actions, like Unity's Input System: gameplay reads named actions ("Move", "Jump")
// instead of keys, and an .inputactions asset binds each action to keyboard, mouse and
// gamepad controls. Edited in the editor's Input Actions window (double-click the asset).
//
//   asset  -> action maps ("Player", "UI"), one active at a time per PlayerInput
//   map    -> actions: Button, Axis (float) or Vector2
//   action -> bindings: one control, a 1D axis composite (negative / positive) or a 2D
//             vector composite (up / down / left / right). The binding with the largest
//             value this frame wins.
//
// A PlayerInput component points at an asset; scripts read its actions:
//   const glm::vec2 move = ctx.action("Move").readVector2();
//   if (ctx.action("Jump").wasPressedThisFrame()) ...
// Actions update once per frame, before onUpdate. Read the ThisFrame edges in onUpdate:
// onFixedUpdate runs zero or several times per frame and would miss or repeat them.

#include <entt/entity/entity.hpp>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Input;
class Scene;

enum class InputDevice : std::uint8_t
{
    None,
    Keyboard,  // code: SDL_Scancode
    Mouse,     // code: MouseControl
    Gamepad,   // code: GamepadControl
};

enum class MouseControl : std::uint16_t
{
    Left = 1,  // buttons use SDL's numbers
    Middle = 2,
    Right = 3,
    Back = 4,
    Forward = 5,
    Delta = 16,  // Vector2, screen points per frame, +Y up
    DeltaX,
    DeltaY,
    Scroll,      // Vector2, wheel notches per frame, +Y away from you
    ScrollX,
    ScrollY,
};

// Buttons first, in SDL_GamepadButton's order; sticks report +Y up
enum class GamepadControl : std::uint16_t
{
    South,  // A (Xbox), Cross (PlayStation)
    East,   // B, Circle
    West,   // X, Square
    North,  // Y, Triangle
    Back,
    Guide,
    Start,
    LeftStickPress,
    RightStickPress,
    LeftShoulder,
    RightShoulder,
    DPadUp,
    DPadDown,
    DPadLeft,
    DPadRight,
    Misc1,
    RightPaddle1,
    LeftPaddle1,
    RightPaddle2,
    LeftPaddle2,
    Touchpad,
    ButtonCount,
    LeftStickX = 32,  // Axis -1..1
    LeftStickY,
    RightStickX,
    RightStickY,
    LeftTrigger,      // Axis 0..1
    RightTrigger,
    LeftStick = 48,   // Vector2
    RightStick,
    DPad,
    LeftStickUp = 64,  // one direction of a stick, 0..1: for buttons and composite parts
    LeftStickDown,
    LeftStickLeft,
    LeftStickRight,
    RightStickUp,
    RightStickDown,
    RightStickLeft,
    RightStickRight,
};

struct InputControl
{
    InputDevice device = InputDevice::None;
    std::uint16_t code = 0;

    bool valid() const { return device != InputDevice::None; }
    bool operator==(const InputControl&) const = default;
};

enum class ControlKind : std::uint8_t
{
    Button,   // 0 or 1
    Axis,     // one float
    Vector2,
};

// "Keyboard/Space", "Mouse/Left", "Gamepad/LeftStick"; "" for none. What files store.
std::string controlPath(InputControl control);
std::optional<InputControl> parseControlPath(std::string_view path);
// "Space", "Left Mouse Button", "Gamepad South (A)"; "None"
std::string controlLabel(InputControl control);
ControlKind controlKind(InputControl control);
// Every control the editor offers, keyboard first
const std::vector<InputControl>& allControls();
// Its value now. gamepad: -1 any connected pad (the strongest wins), else that pad's index.
// Buttons and axes give (v, 0); gamepad sticks and axes get deadzone applied.
glm::vec2 readControl(const Input& input, InputControl control, int gamepad, float deadzone);

enum class InputActionType : std::uint8_t
{
    Button,   // pressed past pressPoint
    Axis,     // readFloat
    Vector2,  // readVector2
};

enum class BindingKind : std::uint8_t
{
    Control,   // controls[0]
    Axis1D,    // controls[0] negative, [1] positive: positive - negative
    Vector2D,  // controls[0..3] up, down, left, right
};

struct InputBinding
{
    BindingKind kind = BindingKind::Control;
    std::array<InputControl, 4> controls{};
    glm::vec2 scale{1.0f};   // multiplies the value; negative inverts (mouse sensitivity, invert Y)
    bool normalize = true;   // Vector2D: diagonals have length 1, not 1.41

    int partCount() const { return kind == BindingKind::Control ? 1 : kind == BindingKind::Axis1D ? 2 : 4; }
};

// "Negative", "Positive"; "Up", "Down", "Left", "Right"; "Binding"
const char* bindingPartName(BindingKind kind, int part);
// "Space", "W/S/A/D", "Left Stick"
std::string bindingLabel(const InputBinding& binding);

struct InputAction
{
    std::string name;
    InputActionType type = InputActionType::Button;
    std::vector<InputBinding> bindings;
    float deadzone = 0.15f;   // gamepad sticks and triggers below this read 0
    float pressPoint = 0.5f;  // Button: pressed at this value or more
};

struct InputActionMap
{
    std::string name;
    std::vector<InputAction> actions;
};

struct InputActionAsset
{
    std::vector<InputActionMap> maps;

    int findMap(std::string_view name) const;  // -1 if none
};

std::string saveInputActionsText(const InputActionAsset& asset);
std::optional<InputActionAsset> loadInputActionsText(std::string_view text, std::string* error = nullptr);
// What a new asset starts with: a Player map with Move, Look, Jump, Sprint and Fire bound
// to WASD / arrows / mouse and a gamepad
InputActionAsset defaultInputActions();

// One action's state for one PlayerInput, updated once per frame
class InputActionState
{
public:
    glm::vec2 value{0.0f};
    float magnitude = 0.0f;
    bool down = false;
    bool pressed = false;   // went down this frame
    bool released = false;  // went up this frame

    // Button and Axis actions: the value; Vector2: its x
    float readFloat() const { return value.x; }
    glm::vec2 readVector2() const { return value; }
    // Button: held; other types: not at rest (magnitude past pressPoint)
    bool isPressed() const { return down; }
    bool wasPressedThisFrame() const { return pressed; }
    bool wasReleasedThisFrame() const { return released; }
};

// Evaluates action for this frame into state, keeping last frame's down for the edges
void evaluateAction(const InputAction& action, const Input& input, int gamepad, bool keyboardMouse,
                    InputActionState& state);

// The loaded .inputactions assets, by ref ("assets/Input/Player.inputactions"). The editor
// replaces an asset here as it's edited, so PlayerInputs follow live.
class InputActionLibrary
{
private:
    std::unordered_map<std::string, std::shared_ptr<const InputActionAsset>> m_assets;
    std::uint64_t m_version = 1;

public:
    // Loaded on first use; nullptr if it can't be read
    std::shared_ptr<const InputActionAsset> get(const std::string& ref);
    void set(const std::string& ref, std::shared_ptr<const InputActionAsset> asset);
    // Read again from disk at the next get
    void forget(const std::string& ref);
    // Bumped by set and forget
    std::uint64_t version() const { return m_version; }
};
InputActionLibrary& inputActionLibrary();

enum class PlayerGamepad : std::uint8_t
{
    Any,     // every connected gamepad
    First,   // the first connected one, ...
    Second,
    Third,
    Fourth,
    None,
};

// Reads an Input Actions asset for one player. Only its current map's actions update; the
// others read zero. Several PlayerInputs with different gamepads give local multiplayer.
struct PlayerInput
{
    std::string actions;     // .inputactions ref
    std::string defaultMap;  // the map it starts on; empty: the first
    PlayerGamepad gamepad = PlayerGamepad::Any;
    bool keyboardMouse = true;

    // "Jump" in the current map, or "Map/Jump" in any. A missing action reads zero.
    const InputActionState& action(std::string_view name) const;
    bool hasAction(std::string_view name) const;
    // False if the asset has no such map
    bool switchCurrentMap(std::string_view map);
    std::string_view currentMap() const;

    // --- Runtime, never saved ---
    std::shared_ptr<const InputActionAsset> asset;
    std::string resolvedRef;
    std::string resolvedMap;  // defaultMap when resolved
    std::uint64_t version = 0;  // InputActionLibrary::version() when resolved
    int map = -1;
    std::vector<std::vector<InputActionState>> states;  // per map, per action
};

// Once per frame, after Input::update: every enabled PlayerInput's current map
void updatePlayerInputs(entt::registry& registry, const Input& input);
// The PlayerInput a script on e reads: on e or its nearest ancestor that has one, else the
// scene's first; nullptr if the scene has none
PlayerInput* findPlayerInput(Scene& scene, entt::entity e);
// A missing action (or PlayerInput) reads as this
const InputActionState& noInputAction();
