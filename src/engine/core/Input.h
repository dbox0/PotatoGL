#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

// Keyboard, mouse and gamepad state for gameplay, refreshed once per frame by App.
// Reports no keys and no gamepad while the editor has keyboard focus. Mouse buttons are
// reported while the pointer is over the game view, and a button pressed there keeps
// reporting until released. For actions bound to any device, see engine/input/InputActions.h.
class Input
{
public:
    static constexpr int ButtonCount = SDL_GAMEPAD_BUTTON_COUNT;
    static constexpr int AxisCount = SDL_GAMEPAD_AXIS_COUNT;

private:
    struct Gamepad
    {
        SDL_JoystickID id = 0;
        SDL_Gamepad* handle = nullptr;
        std::array<bool, ButtonCount> buttons{};
        std::array<float, AxisCount> axes{};  // -1..1; triggers 0..1
    };

    const bool* m_keys = nullptr;
    int m_keyCount = 0;
    bool m_enabled = true;

    glm::vec2 m_mouse{0.0f};
    SDL_MouseButtonFlags m_down = 0;
    SDL_MouseButtonFlags m_pressed = 0;
    SDL_MouseButtonFlags m_released = 0;
    SDL_MouseButtonFlags m_captured = 0;  // pressed over the game view, not yet released
    SDL_MouseButtonFlags m_pressEdges = 0;
    SDL_MouseButtonFlags m_releaseEdges = 0;
    glm::vec2 m_wheel{0.0f};
    glm::vec2 m_wheelEdges{0.0f};
    glm::vec2 m_delta{0.0f};
    glm::vec2 m_deltaEdges{0.0f};

    std::vector<Gamepad> m_gamepads;  // in connection order

public:
    bool pointerOverUi = false;  // written by uiInputSystem; gameplay ignores clicks while set

    // App passes every SDL event, between frames
    void handleEvent(const SDL_Event& event)
    {
        switch (event.type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            m_pressEdges |= SDL_BUTTON_MASK(event.button.button);
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            m_releaseEdges |= SDL_BUTTON_MASK(event.button.button);
            break;
        case SDL_EVENT_MOUSE_WHEEL: {
            const float flip = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
            m_wheelEdges += glm::vec2(event.wheel.x, event.wheel.y) * flip;
            break;
        }
        case SDL_EVENT_MOUSE_MOTION:
            m_deltaEdges += glm::vec2(event.motion.xrel, event.motion.yrel);
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (SDL_Gamepad* pad = SDL_OpenGamepad(event.gdevice.which)) {
                const bool known = std::any_of(m_gamepads.begin(), m_gamepads.end(),
                                               [&](const Gamepad& g) { return g.id == event.gdevice.which; });
                if (!known)
                    m_gamepads.push_back({event.gdevice.which, pad, {}, {}});
            }
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            for (auto it = m_gamepads.begin(); it != m_gamepads.end(); ++it) {
                if (it->id == event.gdevice.which) {
                    SDL_CloseGamepad(it->handle);
                    m_gamepads.erase(it);
                    break;
                }
            }
            break;
        default:
            break;
        }
    }

    // keyboard: the game has keyboard (and gamepad) focus. mouse: the pointer is over the
    // game view; mousePos is in game pixels, top-left origin
    void update(bool keyboard, bool mouse, glm::vec2 mousePos)
    {
        m_keys = SDL_GetKeyboardState(&m_keyCount);
        m_enabled = keyboard;

        const SDL_MouseButtonFlags held = SDL_GetMouseState(nullptr, nullptr);
        const bool tracking = mouse || m_captured;
        if (tracking)
            m_mouse = mousePos;
        m_delta = tracking ? m_deltaEdges : glm::vec2(0.0f);
        m_pressed = mouse ? m_pressEdges : 0;
        m_captured |= m_pressed;
        m_released = m_releaseEdges & m_captured;
        m_down = held & m_captured;
        m_captured &= held;
        m_wheel = mouse ? m_wheelEdges : glm::vec2(0.0f);
        m_pressEdges = 0;
        m_releaseEdges = 0;
        m_wheelEdges = glm::vec2(0.0f);
        m_deltaEdges = glm::vec2(0.0f);

        for (Gamepad& pad : m_gamepads) {
            for (int b = 0; b < ButtonCount; ++b)
                pad.buttons[static_cast<std::size_t>(b)] =
                    keyboard && SDL_GetGamepadButton(pad.handle, static_cast<SDL_GamepadButton>(b));
            for (int a = 0; a < AxisCount; ++a) {
                const float raw = keyboard ? SDL_GetGamepadAxis(pad.handle, static_cast<SDL_GamepadAxis>(a)) : 0;
                pad.axes[static_cast<std::size_t>(a)] = std::clamp(raw / 32767.0f, -1.0f, 1.0f);
            }
        }
    }

    bool isKeyDown(SDL_Scancode key) const
    {
        return m_enabled && m_keys && key >= 0 && key < m_keyCount && m_keys[key];
    }

    // button: SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, ...
    glm::vec2 mousePosition() const        { return m_mouse; }
    bool isMouseDown(int button) const    { return (m_down & SDL_BUTTON_MASK(button)) != 0; }
    bool mousePressed(int button) const   { return (m_pressed & SDL_BUTTON_MASK(button)) != 0; }
    bool mouseReleased(int button) const  { return (m_released & SDL_BUTTON_MASK(button)) != 0; }
    float mouseWheel() const              { return m_wheel.y; }
    glm::vec2 mouseWheel2D() const        { return m_wheel; }  // x: horizontal scrolling
    // Movement this frame in screen points, +Y down, while the pointer is over the game
    // view or a button pressed there is held
    glm::vec2 mouseDelta() const          { return m_delta; }

    // Gamepads in the order they were connected; index 0 is the first one still connected
    int gamepadCount() const { return static_cast<int>(m_gamepads.size()); }
    bool gamepadButton(int pad, SDL_GamepadButton button) const
    {
        return pad >= 0 && pad < gamepadCount() && button >= 0 && button < ButtonCount &&
               m_gamepads[static_cast<std::size_t>(pad)].buttons[static_cast<std::size_t>(button)];
    }
    // Sticks -1..1 (+Y down, as SDL reports them), triggers 0..1
    float gamepadAxis(int pad, SDL_GamepadAxis axis) const
    {
        return pad >= 0 && pad < gamepadCount() && axis >= 0 && axis < AxisCount
                   ? m_gamepads[static_cast<std::size_t>(pad)].axes[static_cast<std::size_t>(axis)]
                   : 0.0f;
    }
    // "Xbox Series X Controller", ...; nullptr if there's no such pad
    const char* gamepadName(int pad) const
    {
        return pad >= 0 && pad < gamepadCount() ? SDL_GetGamepadName(m_gamepads[static_cast<std::size_t>(pad)].handle)
                                                : nullptr;
    }
};
