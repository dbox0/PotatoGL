#pragma once

#include <algorithm>
#include <cstdint>

namespace potato
{

namespace detail
{
// Written by the engine once per frame and around each fixed step; read through Time
struct TimeState
{
    float deltaTime = 0.0f;
    float unscaledDeltaTime = 0.0f;
    float fixedDeltaTime = 1.0f / 60.0f;
    float maximumDeltaTime = 0.25f;
    float timeScale = 1.0f;
    double time = 0.0;
    double unscaledTime = 0.0;
    double fixedTime = 0.0;
    double realtimeSinceStartup = 0.0;
    std::uint64_t frameCount = 0;
    bool inFixedTimeStep = false;
};

inline TimeState& timeState()
{
    static TimeState state;
    return state;
}
}  // namespace detail

// Frame timing, readable from anywhere: Time::deltaTime(), Time::time(), ...
// Times are in seconds. In the editor, time() and unscaledTime() count from pressing Play
// and stand still in Edit mode and while paused.
class Time
{
public:
    // Since the last frame, scaled by timeScale(). Inside onFixedUpdate it's fixedDeltaTime().
    // 0 in Edit mode and while paused. Never more than maximumDeltaTime() * timeScale().
    static float deltaTime()
    {
        const detail::TimeState& s = detail::timeState();
        return s.inFixedTimeStep ? s.fixedDeltaTime : s.deltaTime;
    }
    // Like deltaTime() but ignores timeScale(): for pause menus and UI animations
    static float unscaledDeltaTime() { return detail::timeState().unscaledDeltaTime; }

    // Scaled time since Play started. Inside onFixedUpdate it's the time of that step.
    static float time()
    {
        const detail::TimeState& s = detail::timeState();
        return static_cast<float>(s.inFixedTimeStep ? s.fixedTime : s.time);
    }
    static float unscaledTime() { return static_cast<float>(detail::timeState().unscaledTime); }
    // Real time since the program started, even in Edit mode
    static double realtimeSinceStartup() { return detail::timeState().realtimeSinceStartup; }

    // 1 = normal speed, 0.5 = slow motion, 0 = frozen (onUpdate still runs, with deltaTime() 0).
    // Reset to 1 when Play starts.
    static float timeScale() { return detail::timeState().timeScale; }
    static void setTimeScale(float scale) { detail::timeState().timeScale = std::max(scale, 0.0f); }

    // The step onFixedUpdate runs at, 1/60 by default
    static float fixedDeltaTime() { return detail::timeState().fixedDeltaTime; }
    static void setFixedDeltaTime(float step) { detail::timeState().fixedDeltaTime = std::max(step, 0.0001f); }

    // Longest a single frame may advance time, so a stall doesn't make things jump
    static float maximumDeltaTime() { return detail::timeState().maximumDeltaTime; }
    static void setMaximumDeltaTime(float max) { detail::timeState().maximumDeltaTime = std::max(max, 0.0001f); }

    // Frames since the program started
    static std::uint64_t frameCount() { return detail::timeState().frameCount; }
    // True while onFixedUpdate runs
    static bool inFixedTimeStep() { return detail::timeState().inFixedTimeStep; }
};

}  // namespace potato
