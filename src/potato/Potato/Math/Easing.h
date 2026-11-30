#pragma once

#include "Potato/Math/Types.h"

#include <algorithm>
#include <cmath>

namespace potato::Math
{

// Easing curves (easings.net). In: slow start, Out: slow end, InOut: both.
// Back overshoots, Elastic springs, Bounce bounces.
enum class Ease
{
    Linear,
    InQuad, OutQuad, InOutQuad,
    InCubic, OutCubic, InOutCubic,
    InQuart, OutQuart, InOutQuart,
    InSine, OutSine, InOutSine,
    InExpo, OutExpo, InOutExpo,
    InCirc, OutCirc, InOutCirc,
    InBack, OutBack, InOutBack,
    InElastic, OutElastic, InOutElastic,
    InBounce, OutBounce, InOutBounce,
};

namespace detail
{
inline float outBounce(float t)
{
    constexpr float n = 7.5625f, d = 2.75f;
    if (t < 1.0f / d)
        return n * t * t;
    if (t < 2.0f / d) {
        t -= 1.5f / d;
        return n * t * t + 0.75f;
    }
    if (t < 2.5f / d) {
        t -= 2.25f / d;
        return n * t * t + 0.9375f;
    }
    t -= 2.625f / d;
    return n * t * t + 0.984375f;
}
}  // namespace detail

// t in [0, 1] (clamped) -> eased value; 0 and 1 map to 0 and 1. Back and Elastic leave
// [0, 1] in between.
inline float ease(Ease curve, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    constexpr float c1 = 1.70158f, c2 = c1 * 1.525f, c3 = c1 + 1.0f;
    constexpr float c4 = TwoPi / 3.0f, c5 = TwoPi / 4.5f;
    switch (curve) {
    case Ease::Linear: return t;
    case Ease::InQuad: return t * t;
    case Ease::OutQuad: return 1.0f - (1.0f - t) * (1.0f - t);
    case Ease::InOutQuad: return t < 0.5f ? 2.0f * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 2.0f) / 2.0f;
    case Ease::InCubic: return t * t * t;
    case Ease::OutCubic: return 1.0f - std::pow(1.0f - t, 3.0f);
    case Ease::InOutCubic: return t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) / 2.0f;
    case Ease::InQuart: return t * t * t * t;
    case Ease::OutQuart: return 1.0f - std::pow(1.0f - t, 4.0f);
    case Ease::InOutQuart: return t < 0.5f ? 8.0f * t * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 4.0f) / 2.0f;
    case Ease::InSine: return 1.0f - std::cos(t * HalfPi);
    case Ease::OutSine: return std::sin(t * HalfPi);
    case Ease::InOutSine: return -(std::cos(Pi * t) - 1.0f) / 2.0f;
    case Ease::InExpo: return t <= 0.0f ? 0.0f : std::pow(2.0f, 10.0f * t - 10.0f);
    case Ease::OutExpo: return t >= 1.0f ? 1.0f : 1.0f - std::pow(2.0f, -10.0f * t);
    case Ease::InOutExpo:
        if (t <= 0.0f || t >= 1.0f)
            return t;
        return t < 0.5f ? std::pow(2.0f, 20.0f * t - 10.0f) / 2.0f : (2.0f - std::pow(2.0f, -20.0f * t + 10.0f)) / 2.0f;
    case Ease::InCirc: return 1.0f - std::sqrt(1.0f - t * t);
    case Ease::OutCirc: return std::sqrt(1.0f - (t - 1.0f) * (t - 1.0f));
    case Ease::InOutCirc:
        return t < 0.5f ? (1.0f - std::sqrt(1.0f - 4.0f * t * t)) / 2.0f
                        : (std::sqrt(1.0f - std::pow(-2.0f * t + 2.0f, 2.0f)) + 1.0f) / 2.0f;
    case Ease::InBack: return c3 * t * t * t - c1 * t * t;
    case Ease::OutBack: return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
    case Ease::InOutBack:
        return t < 0.5f ? (std::pow(2.0f * t, 2.0f) * ((c2 + 1.0f) * 2.0f * t - c2)) / 2.0f
                        : (std::pow(2.0f * t - 2.0f, 2.0f) * ((c2 + 1.0f) * (t * 2.0f - 2.0f) + c2) + 2.0f) / 2.0f;
    case Ease::InElastic:
        if (t <= 0.0f || t >= 1.0f)
            return t;
        return -std::pow(2.0f, 10.0f * t - 10.0f) * std::sin((t * 10.0f - 10.75f) * c4);
    case Ease::OutElastic:
        if (t <= 0.0f || t >= 1.0f)
            return t;
        return std::pow(2.0f, -10.0f * t) * std::sin((t * 10.0f - 0.75f) * c4) + 1.0f;
    case Ease::InOutElastic:
        if (t <= 0.0f || t >= 1.0f)
            return t;
        return t < 0.5f ? -(std::pow(2.0f, 20.0f * t - 10.0f) * std::sin((20.0f * t - 11.125f) * c5)) / 2.0f
                        : (std::pow(2.0f, -20.0f * t + 10.0f) * std::sin((20.0f * t - 11.125f) * c5)) / 2.0f + 1.0f;
    case Ease::InBounce: return 1.0f - detail::outBounce(1.0f - t);
    case Ease::OutBounce: return detail::outBounce(t);
    case Ease::InOutBounce:
        return t < 0.5f ? (1.0f - detail::outBounce(1.0f - 2.0f * t)) / 2.0f
                        : (1.0f + detail::outBounce(2.0f * t - 1.0f)) / 2.0f;
    }
    return t;
}

}  // namespace potato::Math
