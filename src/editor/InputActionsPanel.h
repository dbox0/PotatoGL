#pragma once

#include "engine/input/InputActions.h"

#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_mouse.h>

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Unity-style Input Actions window for one .inputactions asset: action maps on the left,
// the selected map's actions and their bindings in the middle, the selected action or
// binding on the right. Right click a map or an action for its menu; Del deletes the
// selection, Ctrl+Z / Ctrl+Y undo in the window's own history.
//
// A binding's control is picked from a list (keyboard, mouse, gamepad) or with Listen:
// press the key, mouse button or gamepad control to bind (Esc cancels).
//
// Every change goes to the InputActionLibrary at once, so PlayerInputs follow live; the
// file is written when the edit is let go.
class InputActionsPanel
{
public:
    struct Requests
    {
        std::string ping;  // show this asset in the Project view
        std::vector<std::string> errors;
    };

private:
    std::string m_ref;  // the open asset; empty: none
    InputActionAsset m_asset;
    std::string m_committedText;  // as the file has it
    std::string m_appliedText;    // as last handed to the library
    bool m_pendingCommit = false;
    std::vector<std::string> m_undo;  // committed texts
    std::vector<std::string> m_redo;

    bool m_open = false;
    bool m_focusRequested = false;
    bool m_focused = false;

    int m_map = 0;
    int m_action = -1;
    int m_binding = -1;  // -1: the action itself is selected

    enum class Renaming
    {
        None,
        Map,
        Action,
    };
    Renaming m_renaming = Renaming::None;
    int m_renameIndex = -1;
    char m_renameBuffer[128] = {};
    bool m_renameFocus = false;

    char m_controlFilter[64] = {};

    // Listen: the binding part waiting for a control, and what was already held when it started
    int m_listenPart = -1;
    bool m_listenArmed = false;
    bool m_openListenPopup = false;
    std::vector<bool> m_keysHeld;
    SDL_MouseButtonFlags m_mouseHeld = 0;
    struct PadHeld
    {
        SDL_JoystickID id = 0;
        std::array<bool, 32> buttons{};
        std::array<float, 8> axes{};
    };
    std::vector<PadHeld> m_padsHeld;
    glm::vec2 m_cancelMin{0.0f};  // the listen popup's Cancel button, last frame
    glm::vec2 m_cancelMax{0.0f};

    Requests m_requests;

    InputActionMap* map();
    InputAction* action();
    InputBinding* binding();
    void clampSelection();
    void endFrame();
    void apply();
    void writeFile();
    void restore(const std::string& text);
    void undo();
    void redo();

    void drawToolbar();
    void drawMaps();
    void drawActions();
    void drawProperties();
    void drawActionProperties(InputAction& action);
    void drawBindingProperties(InputAction& action, InputBinding& binding);
    void drawActionMenu(int index);
    // A button showing the control; opens the picker. True if it changed.
    bool controlPicker(const char* id, InputControl& control);
    void addBinding(BindingKind kind);
    void deleteSelection();
    void beginRename(Renaming what, int index, const std::string& current);
    bool drawRenameField();  // true while it's showing

    void startListening(int part);
    void pollListening();
    // What a stick or trigger pushed while listening binds as, for the selected binding
    InputControl listenedAxis(GamepadControl stickX, GamepadControl stickY, GamepadControl up, GamepadControl down,
                              GamepadControl left, GamepadControl right, GamepadControl stick, float x, float y) const;
    void finishListening(InputControl control);
    void drawListenPopup();

    void handleShortcuts();

public:
    // Loads ref and shows the window; false (with error) if it can't be read
    bool open(const std::string& ref, std::string* error = nullptr);
    void close();
    const std::string& ref() const { return m_ref; }
    bool& visible() { return m_open; }
    void focus() { m_open = m_focusRequested = true; }
    bool focused() const { return m_focused; }

    void draw();
    Requests takeRequests() { return std::exchange(m_requests, {}); }

    // Assets moved or deleted in the Project view
    void onAssetMoved(const std::string& from, const std::string& to);
    void onAssetDeleted(const std::string& ref);

    // A new asset with the default actions in dir; returns its ref
    static std::optional<std::string> createAsset(const std::string& dirRef, std::string* error);

    static constexpr const char* WindowName = "Input Actions";
};
