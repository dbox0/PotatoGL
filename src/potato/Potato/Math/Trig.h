#pragma once

#include "Potato/Math/Types.h"

#include <algorithm>
#include <cmath>

// Angles are in radians unless the name ends in Deg. Every function also takes glm vectors
// (Vec2/Vec3/Vec4), applied per component.
namespace potato::Math
{

inline float sin(float radians) { return std::sin(radians); }
inline float cos(float radians) { return std::cos(radians); }
inline float tan(float radians) { return std::tan(radians); }
// Out-of-range inputs are clamped to [-1, 1] instead of returning NaN
inline float asin(float v) { return std::asin(std::clamp(v, -1.0f, 1.0f)); }
inline float acos(float v) { return std::acos(std::clamp(v, -1.0f, 1.0f)); }
inline float atan(float v) { return std::atan(v); }
// Angle of the point (x, y), in (-Pi, Pi]
inline float atan2(float y, float x) { return std::atan2(y, x); }
// Angle of a direction in the XY plane: atan2(v.y, v.x)
inline float atan2(const Vec2& v) { return std::atan2(v.y, v.x); }

// Both at once: auto [s, c] = sinCos(angle);
struct SinCos
{
    float sin;
    float cos;
};
inline SinCos sinCos(float radians) { return {std::sin(radians), std::cos(radians)}; }

constexpr float radians(float degrees) { return degrees * DegToRad; }
constexpr float degrees(float radians) { return radians * RadToDeg; }

inline float sinDeg(float degrees) { return std::sin(degrees * DegToRad); }
inline float cosDeg(float degrees) { return std::cos(degrees * DegToRad); }
inline float tanDeg(float degrees) { return std::tan(degrees * DegToRad); }

// Wraps an angle into (-Pi, Pi]
inline float wrapAngle(float radians)
{
    const float a = std::remainder(radians, TwoPi);
    return a <= -Pi ? a + TwoPi : a;
}

// The unit vector at this angle in the XY plane: (cos, sin)
inline Vec2 direction(float radians) { return Vec2(std::cos(radians), std::sin(radians)); }

// Approximations, max error about 0.001: for things like wobbles and waves where looks
// matter more than accuracy. Exact at 0, +-Pi/2 and +-Pi. Any angle works.
inline float fastSin(float radians)
{
    // Parabola through the zeros and the peak, then one refinement step
    constexpr float B = 4.0f / Pi;
    constexpr float C = -4.0f / (Pi * Pi);
    constexpr float P = 0.225f;
    const float x = radians - TwoPi * std::floor((radians + Pi) / TwoPi);  // [-Pi, Pi)
    const float y = B * x + C * x * std::abs(x);
    return P * (y * std::abs(y) - y) + y;
}
inline float fastCos(float radians) { return fastSin(radians + HalfPi); }

// Per-component versions for glm vectors
template <glm::length_t L> glm::vec<L, float> sin(const glm::vec<L, float>& v) { return glm::sin(v); }
template <glm::length_t L> glm::vec<L, float> cos(const glm::vec<L, float>& v) { return glm::cos(v); }
template <glm::length_t L> glm::vec<L, float> tan(const glm::vec<L, float>& v) { return glm::tan(v); }
template <glm::length_t L> glm::vec<L, float> radians(const glm::vec<L, float>& v) { return v * DegToRad; }
template <glm::length_t L> glm::vec<L, float> degrees(const glm::vec<L, float>& v) { return v * RadToDeg; }

} // namespace potato::Math
