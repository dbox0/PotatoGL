// Headless checks of Input Actions: the asset format, control paths and PlayerInput lookups.
// No devices are read: a default Input reports nothing pressed.
#include "engine/core/Input.h"
#include "engine/input/InputActions.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"

#include <cstdio>

static int failures = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            ++failures;                                                    \
            std::printf("FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);   \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
        }                                                                  \
    } while (0)

static void format()
{
    const InputActionAsset asset = defaultInputActions();
    const std::string text = saveInputActionsText(asset);
    std::string error;
    const std::optional<InputActionAsset> loaded = loadInputActionsText(text, &error);
    CHECK(loaded.has_value(), "loads what it saves: %s", error.c_str());
    CHECK(loaded && saveInputActionsText(*loaded) == text, "round trip");
    CHECK(loaded && loaded->maps.size() == 1 && loaded->maps[0].actions.size() == 5, "default maps and actions");
    CHECK(!loadInputActionsText("[1, 2]").has_value(), "not an object");
    CHECK(!loadInputActionsText(R"({"version": 99})").has_value(), "newer version");
    CHECK(loadInputActionsText(R"({"maps": [{"name": "M", "actions": [{"name": "A", "bindings": [{"path": "Nope/X"}]}]}]})")
              .has_value(),
          "unknown controls load as none");
}

static void controls()
{
    for (const InputControl& c : allControls()) {
        const std::string path = controlPath(c);
        const std::optional<InputControl> back = parseControlPath(path);
        CHECK(back && *back == c, "%s round trips", path.c_str());
        CHECK(controlLabel(c) != "None" && !controlLabel(c).empty(), "%s has a label", path.c_str());
    }
    CHECK(parseControlPath("Keyboard/#300") == (InputControl{InputDevice::Keyboard, 300}), "numeric fallback");
    CHECK(!parseControlPath("Keyboard/NoSuchKey").has_value(), "unknown key");
    CHECK(!parseControlPath("Joystick/A").has_value(), "unknown device");
    CHECK(parseControlPath("") == InputControl{}, "empty is none");
    CHECK(controlKind(*parseControlPath("Gamepad/LeftStick")) == ControlKind::Vector2, "stick is a vector");
    CHECK(controlKind(*parseControlPath("Gamepad/RightTrigger")) == ControlKind::Axis, "trigger is an axis");
    CHECK(controlKind(*parseControlPath("Gamepad/LeftStickUp")) == ControlKind::Axis, "stick direction is an axis");
    CHECK(controlKind(*parseControlPath("Mouse/Delta")) == ControlKind::Vector2, "mouse delta is a vector");
    CHECK(controlKind(*parseControlPath("Keyboard/Space")) == ControlKind::Button, "key is a button");
}

static void playerInput()
{
    InputActionAsset asset = defaultInputActions();
    InputActionMap ui;
    ui.name = "UI";
    ui.actions.push_back({"Submit", InputActionType::Button, {}});
    asset.maps.push_back(ui);
    inputActionLibrary().set("test.inputactions", std::make_shared<const InputActionAsset>(asset));

    Scene scene;
    Input input;
    entt::entity player = scene.createGameObject("Player");
    entt::entity child = scene.createGameObject("Hand", player);
    PlayerInput& pi = scene.registry().emplace<PlayerInput>(player);
    pi.actions = "test.inputactions";
    updatePlayerInputs(scene.registry(), input);

    CHECK(pi.currentMap() == "Player", "starts on the first map");
    CHECK(pi.hasAction("Jump") && pi.hasAction("UI/Submit") && !pi.hasAction("Submit"), "lookups");
    CHECK(!pi.action("Jump").isPressed() && pi.action("Move").readVector2() == glm::vec2(0.0f), "nothing pressed");
    CHECK(&pi.action("Nope") == &noInputAction(), "missing action reads zero");
    CHECK(findPlayerInput(scene, child) == &pi, "found from a child");
    CHECK(!pi.switchCurrentMap("Nope") && pi.switchCurrentMap("UI") && pi.currentMap() == "UI", "switch maps");
    updatePlayerInputs(scene.registry(), input);
    CHECK(pi.currentMap() == "UI", "switch survives an update");

    pi.defaultMap = "Player";
    updatePlayerInputs(scene.registry(), input);
    CHECK(pi.currentMap() == "Player", "a new default map applies");

    // Edited in the editor: the map is kept
    pi.switchCurrentMap("UI");
    inputActionLibrary().set("test.inputactions", std::make_shared<const InputActionAsset>(asset));
    updatePlayerInputs(scene.registry(), input);
    CHECK(pi.currentMap() == "UI", "live edits keep the current map");

    InputActionState state;
    evaluateAction(asset.maps[0].actions[0], input, -1, true, state);
    CHECK(!state.down && !state.pressed && state.value == glm::vec2(0.0f), "evaluates to rest");
}

int main()
{
    format();
    controls();
    playerInput();
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
