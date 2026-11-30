#include "SceneGizmos.h"

#include "editor/Selection.h"

#include "engine/physics/Physics.h"
#include "engine/scene/Camera.h"
#include "engine/scene/Scene.h"

#include <imgui.h>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace
{
constexpr float MinW = 1e-3f;  // clip w below this is behind the camera
const ImU32 LightWire = IM_COL32(255, 235, 140, 220);
const ImU32 LightWireDim = IM_COL32(255, 235, 140, 110);
const ImU32 CameraWire = IM_COL32(220, 220, 220, 200);
const ImU32 IconBack = IM_COL32(25, 25, 25, 190);
const ImU32 IconEdge = IM_COL32(0, 0, 0, 220);
const ImU32 IconSelected = IM_COL32(255, 110, 20, 255);
const ImU32 CameraColor = IM_COL32(210, 210, 210, 255);
const ImU32 BoneColor = IM_COL32(120, 220, 255, 230);
const ImU32 ColliderWire = IM_COL32(130, 240, 130, 220);
const ImU32 TriggerWire = IM_COL32(130, 240, 130, 120);
const ImU32 ProbeWire = IM_COL32(150, 200, 255, 220);
const ImU32 ProbeWireDim = IM_COL32(150, 200, 255, 90);
const ImU32 ProbeColor = IM_COL32(190, 220, 255, 255);

struct Painter
{
    ImDrawList* drawList;
    const SceneGizmos::View& view;

    ImVec2 toScreen(const glm::vec4& clip) const
    {
        const glm::vec2 ndc = glm::vec2(clip) / clip.w;
        return ImVec2(view.origin.x + (ndc.x * 0.5f + 0.5f) * view.size.x,
                      view.origin.y + (0.5f - ndc.y * 0.5f) * view.size.y);
    }

    // Clipped to the near side, so lines through the camera don't wrap around
    void line(const glm::vec3& a, const glm::vec3& b, ImU32 color, float thickness = 1.5f) const
    {
        glm::vec4 ca = view.viewProj * glm::vec4(a, 1.0f);
        glm::vec4 cb = view.viewProj * glm::vec4(b, 1.0f);
        if (ca.w < MinW && cb.w < MinW)
            return;
        if (ca.w < MinW)
            ca = glm::mix(ca, cb, (MinW - ca.w) / (cb.w - ca.w));
        else if (cb.w < MinW)
            cb = glm::mix(cb, ca, (MinW - cb.w) / (ca.w - cb.w));
        drawList->AddLine(toScreen(ca), toScreen(cb), color, thickness);
    }

    void circle(const glm::vec3& center, const glm::vec3& axisA, const glm::vec3& axisB, float radius,
                ImU32 color) const
    {
        arc(center, axisA, axisB, radius, glm::two_pi<float>(), color);
    }

    // From axisA towards axisB
    void arc(const glm::vec3& center, const glm::vec3& axisA, const glm::vec3& axisB, float radius, float angle,
             ImU32 color) const
    {
        const int segments = std::max(4, static_cast<int>(48.0f * angle / glm::two_pi<float>()));
        glm::vec3 prev = center + axisA * radius;
        for (int i = 1; i <= segments; ++i) {
            const float a = angle * static_cast<float>(i) / static_cast<float>(segments);
            const glm::vec3 next = center + (axisA * std::cos(a) + axisB * std::sin(a)) * radius;
            line(prev, next, color);
            prev = next;
        }
    }
};

struct Frame
{
    glm::vec3 pos;
    glm::vec3 right;
    glm::vec3 up;
    glm::vec3 forward;  // local -Z
};

Frame frameOf(const glm::mat4& world)
{
    return {glm::vec3(world[3]), glm::normalize(glm::vec3(world[0])), glm::normalize(glm::vec3(world[1])),
            -glm::normalize(glm::vec3(world[2]))};
}

void drawDirectional(const Painter& p, const Frame& f)
{
    constexpr float Radius = 0.5f;
    constexpr float Length = 2.0f;
    p.circle(f.pos, f.right, f.up, Radius, LightWire);
    p.line(f.pos, f.pos + f.forward * Length, LightWire);
    for (int i = 0; i < 8; ++i) {
        const float angle = glm::two_pi<float>() * static_cast<float>(i) / 8.0f;
        const glm::vec3 start = f.pos + (f.right * std::cos(angle) + f.up * std::sin(angle)) * Radius;
        p.line(start, start + f.forward * Length, LightWire);
    }
}

void drawPoint(const Painter& p, const Frame& f, const PointLight& light)
{
    const glm::vec3 x(1.0f, 0.0f, 0.0f), y(0.0f, 1.0f, 0.0f), z(0.0f, 0.0f, 1.0f);
    p.circle(f.pos, x, y, light.range, LightWire);
    p.circle(f.pos, x, z, light.range, LightWire);
    p.circle(f.pos, y, z, light.range, LightWire);
}

// The cone's slant length is the range, like Unity's
void drawSpot(const Painter& p, const Frame& f, const SpotLight& light)
{
    auto cone = [&](float angleDeg, ImU32 color, bool edges) {
        const float angle = glm::radians(std::clamp(angleDeg, 0.0f, 89.0f));
        const glm::vec3 center = f.pos + f.forward * (light.range * std::cos(angle));
        const float radius = light.range * std::sin(angle);
        p.circle(center, f.right, f.up, radius, color);
        if (!edges)
            return;
        for (const glm::vec3& dir : {f.right, -f.right, f.up, -f.up})
            p.line(f.pos, center + dir * radius, color);
    };
    cone(light.innerDeg, LightWireDim, false);
    cone(light.outerDeg, LightWire, true);
}

void drawFrustum(const Painter& p, const glm::mat4& world, const CameraComponent& camera, float aspect)
{
    const glm::mat4 invViewProj = glm::inverse(camera.projection(aspect) * viewFromWorld(world));
    glm::vec3 corners[8];
    for (int i = 0; i < 8; ++i) {
        const glm::vec4 ndc((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f, 1.0f);
        const glm::vec4 w = invViewProj * ndc;
        corners[i] = glm::vec3(w) / w.w;
    }
    // Corners that differ in one bit share an edge
    for (int i = 0; i < 8; ++i) {
        for (const int bit : {1, 2, 4}) {
            if (!(i & bit))
                p.line(corners[i], corners[i | bit], CameraWire);
        }
    }
}

void drawAabb(const Painter& p, const glm::vec3& min, const glm::vec3& max, ImU32 color)
{
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 a((i & 1) ? max.x : min.x, (i & 2) ? max.y : min.y, (i & 4) ? max.z : min.z);
        for (const int bit : {1, 2, 4}) {
            if (i & bit)
                continue;
            const int j = i | bit;
            p.line(a, glm::vec3((j & 1) ? max.x : min.x, (j & 2) ? max.y : min.y, (j & 4) ? max.z : min.z), color);
        }
    }
}

// The influence box, and inside it where the blend reaches full weight
void drawProbe(const Painter& p, const glm::mat4& world, const ReflectionProbe& probe)
{
    const glm::vec3 center = glm::vec3(world[3]) + probe.boxOffset;
    const glm::vec3 half = glm::abs(probe.boxSize) * 0.5f;
    drawAabb(p, center - half, center + half, ProbeWire);
    const glm::vec3 inner = glm::max(half - glm::vec3(std::max(probe.blendDistance, 0.0f)), glm::vec3(0.0f));
    if (probe.blendDistance > 0.0f && inner != glm::vec3(0.0f))
        drawAabb(p, center - inner, center + inner, ProbeWireDim);
}

// A line from every joint to its parent; roots have none
void drawShape(const Painter& p, const physics::WorldShape& s, bool isTrigger)
{
    const ImU32 color = isTrigger ? TriggerWire : ColliderWire;
    const glm::vec3 x = s.axes[0], y = s.axes[1], z = s.axes[2];
    switch (s.kind) {
    case physics::ShapeKind::Box: {
        const glm::vec3 hx = x * s.halfExtents.x, hy = y * s.halfExtents.y, hz = z * s.halfExtents.z;
        for (const float sy : {-1.0f, 1.0f}) {
            for (const float sz : {-1.0f, 1.0f}) {
                p.line(s.center - hx + hy * sy + hz * sz, s.center + hx + hy * sy + hz * sz, color);
                p.line(s.center + hx * sy - hy + hz * sz, s.center + hx * sy + hy + hz * sz, color);
                p.line(s.center + hx * sy + hy * sz - hz, s.center + hx * sy + hy * sz + hz, color);
            }
        }
        break;
    }
    case physics::ShapeKind::Sphere:
        p.circle(s.center, x, y, s.radius, color);
        p.circle(s.center, y, z, s.radius, color);
        p.circle(s.center, z, x, s.radius, color);
        break;
    case physics::ShapeKind::Capsule: {
        const glm::vec3 top = s.center + y * s.halfHeight, bottom = s.center - y * s.halfHeight;
        p.circle(top, x, z, s.radius, color);
        p.circle(bottom, x, z, s.radius, color);
        for (const glm::vec3& side : {x, -x, z, -z})
            p.line(bottom + side * s.radius, top + side * s.radius, color);
        p.arc(top, x, y, s.radius, glm::pi<float>(), color);
        p.arc(top, z, y, s.radius, glm::pi<float>(), color);
        p.arc(bottom, x, -y, s.radius, glm::pi<float>(), color);
        p.arc(bottom, z, -y, s.radius, glm::pi<float>(), color);
        break;
    }
    }
}

void drawSkeleton(const Painter& p, const glm::mat4& world, const SkinnedMeshRenderer& skinned)
{
    if (!skinned.skeleton || skinned.jointModel.size() != skinned.skeleton->jointCount())
        return;
    const std::vector<std::int16_t>& parents = skinned.skeleton->parents;
    for (std::size_t j = 0; j < parents.size(); ++j) {
        if (parents[j] < 0 || parents[static_cast<std::size_t>(parents[j])] < 0)
            continue;  // the line from a root would run to the scene's origin
        const glm::vec3 a(world * glm::vec4(skinned.jointModel[static_cast<std::size_t>(parents[j])].translation(), 1.0f));
        const glm::vec3 b(world * glm::vec4(skinned.jointModel[j].translation(), 1.0f));
        p.line(a, b, BoneColor);
    }
}

ImU32 iconColor(const glm::vec3& color)
{
    const float peak = std::max({color.r, color.g, color.b});
    const glm::vec3 c = peak > 1e-4f ? color / peak : glm::vec3(0.5f);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, 1.0f));
}

enum class IconKind
{
    Directional,
    Point,
    Spot,
    Camera,
    Probe,
};

void drawIcon(ImDrawList* drawList, ImVec2 c, float r, IconKind kind, ImU32 color, bool selected)
{
    drawList->AddCircleFilled(c, r, IconBack);
    switch (kind) {
    case IconKind::Directional:
        drawList->AddCircleFilled(c, r * 0.35f, color);
        for (int i = 0; i < 8; ++i) {
            const float angle = glm::two_pi<float>() * static_cast<float>(i) / 8.0f;
            const ImVec2 dir(std::cos(angle), std::sin(angle));
            drawList->AddLine(ImVec2(c.x + dir.x * r * 0.5f, c.y + dir.y * r * 0.5f),
                              ImVec2(c.x + dir.x * r * 0.8f, c.y + dir.y * r * 0.8f), color, 1.5f);
        }
        break;
    case IconKind::Point:
        drawList->AddCircleFilled(ImVec2(c.x, c.y - r * 0.1f), r * 0.45f, color);
        drawList->AddRectFilled(ImVec2(c.x - r * 0.2f, c.y + r * 0.3f), ImVec2(c.x + r * 0.2f, c.y + r * 0.6f),
                                color);
        break;
    case IconKind::Spot:
        drawList->AddTriangleFilled(ImVec2(c.x, c.y - r * 0.6f), ImVec2(c.x + r * 0.55f, c.y + r * 0.5f),
                                    ImVec2(c.x - r * 0.55f, c.y + r * 0.5f), color);
        break;
    case IconKind::Camera:
        drawList->AddRectFilled(ImVec2(c.x - r * 0.6f, c.y - r * 0.35f), ImVec2(c.x + r * 0.2f, c.y + r * 0.35f),
                                color, r * 0.1f);
        drawList->AddTriangleFilled(ImVec2(c.x + r * 0.2f, c.y), ImVec2(c.x + r * 0.65f, c.y - r * 0.35f),
                                    ImVec2(c.x + r * 0.65f, c.y + r * 0.35f), color);
        break;
    case IconKind::Probe:
        // A shiny ball: a highlight up and to the left
        drawList->AddCircleFilled(c, r * 0.55f, IM_COL32(70, 90, 120, 255));
        drawList->AddCircleFilled(ImVec2(c.x - r * 0.18f, c.y - r * 0.18f), r * 0.22f, color);
        break;
    }
    drawList->AddCircle(c, r, selected ? IconSelected : IconEdge, 0, selected ? 2.0f : 1.0f);
}

float iconRadius()
{
    return ImGui::GetFontSize() * 0.7f;
}
}  // namespace

void SceneGizmos::draw(ImDrawList* drawList, const Scene& scene, const Selection& selection, const View& view)
{
    const entt::registry& registry = scene.registry();
    const Painter painter{drawList, view};
    m_icons.clear();

    for (const entt::entity e : selection.items()) {
        if (!registry.valid(e) || !registry.all_of<WorldTransform>(e))
            continue;
        const glm::mat4& world = registry.get<WorldTransform>(e).matrix;
        const Frame frame = frameOf(world);
        if (registry.all_of<DirectionalLight>(e))
            drawDirectional(painter, frame);
        if (const PointLight* light = registry.try_get<PointLight>(e))
            drawPoint(painter, frame, *light);
        if (const SpotLight* light = registry.try_get<SpotLight>(e))
            drawSpot(painter, frame, *light);
        if (const CameraComponent* camera = registry.try_get<CameraComponent>(e))
            drawFrustum(painter, world, *camera, view.gameAspect);
        if (const SkinnedMeshRenderer* skinned = registry.try_get<SkinnedMeshRenderer>(e))
            drawSkeleton(painter, world, *skinned);
        if (const BoxCollider* c = registry.try_get<BoxCollider>(e))
            drawShape(painter, physics::worldShape(*c, world), c->isTrigger);
        if (const SphereCollider* c = registry.try_get<SphereCollider>(e))
            drawShape(painter, physics::worldShape(*c, world), c->isTrigger);
        if (const CapsuleCollider* c = registry.try_get<CapsuleCollider>(e))
            drawShape(painter, physics::worldShape(*c, world), c->isTrigger);
        if (const CharacterController* c = registry.try_get<CharacterController>(e))
            drawShape(painter, physics::worldShape(*c, world), false);
        if (const ReflectionProbe* probe = registry.try_get<ReflectionProbe>(e))
            drawProbe(painter, world, *probe);
        if (const SpriteRenderer* sprite = registry.try_get<SpriteRenderer>(e); sprite && sprite->drawnSize != glm::vec2(0.0f)) {
            const glm::vec3 x = glm::vec3(world[0]) * (sprite->drawnSize.x * 0.5f);
            const glm::vec3 y = glm::vec3(world[1]) * (sprite->drawnSize.y * 0.5f);
            const glm::vec3 c(world[3]);
            const ImU32 color = IM_COL32(120, 200, 255, 220);
            painter.line(c - x - y, c + x - y, color);
            painter.line(c + x - y, c + x + y, color);
            painter.line(c + x + y, c - x + y, color);
            painter.line(c - x + y, c - x - y, color);
        }
    }

    const float radius = iconRadius();
    auto icon = [&](entt::entity e, const WorldTransform& world, IconKind kind, ImU32 color) {
        const glm::vec4 clip = view.viewProj * glm::vec4(glm::vec3(world.matrix[3]), 1.0f);
        if (clip.w < MinW)
            return;
        const ImVec2 screen = painter.toScreen(clip);
        if (screen.x < view.origin.x - radius || screen.y < view.origin.y - radius ||
            screen.x > view.origin.x + view.size.x + radius || screen.y > view.origin.y + view.size.y + radius)
            return;
        drawIcon(drawList, screen, radius, kind, color, selection.contains(e));
        m_icons.push_back({e, glm::vec2(screen.x, screen.y), clip.w});
    };
    for (const auto [e, world, light] : registry.view<WorldTransform, DirectionalLight>().each())
        icon(e, world, IconKind::Directional, iconColor(light.color));
    for (const auto [e, world, light] : registry.view<WorldTransform, PointLight>().each())
        icon(e, world, IconKind::Point, iconColor(light.color));
    for (const auto [e, world, light] : registry.view<WorldTransform, SpotLight>().each())
        icon(e, world, IconKind::Spot, iconColor(light.color));
    for (const auto [e, world, camera] : registry.view<WorldTransform, CameraComponent>().each())
        icon(e, world, IconKind::Camera, CameraColor);
    for (const auto [e, world, probe] : registry.view<WorldTransform, ReflectionProbe>().each())
        icon(e, world, IconKind::Probe, ProbeColor);
}

void SceneGizmos::drawLines(ImDrawList* drawList, const View& view, const std::vector<PhysicsDebugLine>& lines)
{
    const Painter painter{drawList, view};
    for (const PhysicsDebugLine& l : lines)
        painter.line(l.from, l.to, l.color, 1.0f);
}

entt::entity SceneGizmos::pick(const glm::vec2& mouse) const
{
    const float radius = iconRadius();
    entt::entity best = entt::null;
    float bestDepth = 0.0f;
    for (const Icon& icon : m_icons) {
        const glm::vec2 d = mouse - icon.pos;
        if (glm::dot(d, d) <= radius * radius && (best == entt::null || icon.depth < bestDepth)) {
            best = icon.entity;
            bestDepth = icon.depth;
        }
    }
    return best;
}
