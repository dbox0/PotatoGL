#pragma once

#include <Potato/Core/Time.h>

#include <algorithm>

// The engine's side of potato::Time: what writes it. Scripts only read Time.
namespace engineTime
{
// Entering Play: time starts at 0 and runs at normal speed
inline void resetForPlay()
{
    potato::detail::TimeState& s = potato::detail::timeState();
    s.time = 0.0;
    s.unscaledTime = 0.0;
    s.fixedTime = 0.0;
    s.timeScale = 1.0f;
}

// Once per frame, before anything reads Time. advancing: Play mode, not paused.
inline void beginFrame(float realDt, bool advancing)
{
    potato::detail::TimeState& s = potato::detail::timeState();
    s.realtimeSinceStartup += realDt;
    ++s.frameCount;
    s.inFixedTimeStep = false;
    s.unscaledDeltaTime = advancing ? std::min(realDt, s.maximumDeltaTime) : 0.0f;
    s.deltaTime = s.unscaledDeltaTime * s.timeScale;
    s.unscaledTime += s.unscaledDeltaTime;
    s.time += s.deltaTime;
}

// Around each fixed step: Time::deltaTime() and Time::time() report the step's
struct FixedStepScope
{
    FixedStepScope()
    {
        potato::detail::TimeState& s = potato::detail::timeState();
        s.fixedTime += s.fixedDeltaTime;
        s.inFixedTimeStep = true;
    }
    ~FixedStepScope() { potato::detail::timeState().inFixedTimeStep = false; }
    FixedStepScope(const FixedStepScope&) = delete;
    FixedStepScope& operator=(const FixedStepScope&) = delete;
};
}  // namespace engineTime
