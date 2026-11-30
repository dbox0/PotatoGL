#include "DebugPanel.h"

#include "engine/anim/AnimationSystem.h"

#include "engine/app/CameraController.h"
#include "engine/app/Overlay.h"
#include "engine/physics/Physics.h"
#include "engine/render/Renderer.h"
#include "engine/render/UIRenderer.h"
#include "engine/scene/Camera.h"
#include "engine/scene/Scene.h"

#include <glad/gl.h>
#include <imgui.h>

#include <cstdio>
#include <string>

void DebugPanel::init()
{
    m_glVersion = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    m_glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
}

static void usageRow(const char* label, long long used, long long capacity)
{
    ImGui::TextUnformatted(label);
    ImGui::SameLine(110.0f);
    const float fraction = capacity > 0 ? static_cast<float>(used) / static_cast<float>(capacity) : 0.0f;
    char overlay[64];
    std::snprintf(overlay, sizeof(overlay), "%lld / %lld", used, capacity);
    ImGui::ProgressBar(fraction, ImVec2(-1.0f, 0.0f), overlay);
}

void DebugPanel::draw(const OverlayContext& context)
{
    Renderer& renderer = context.renderer;
    Camera& camera = context.camera;
    CameraController& controller = context.controller;

    if (ImGui::Begin("Debug")) {
        const ImGuiIO& io = ImGui::GetIO();
        ImGui::Text("%.1f FPS  %.2f ms", io.Framerate, 1000.0f / io.Framerate);
        ImGui::TextDisabled("%s", m_glRenderer.c_str());
        ImGui::TextDisabled("GL %s", m_glVersion.c_str());
        if (ImGui::Checkbox("VSync", &m_vsync))
            SDL_GL_SetSwapInterval(m_vsync ? 1 : 0);

        if (ImGui::CollapsingHeader("Editor Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            const glm::vec3 pos = camera.getTransform().getPos();
            ImGui::Text("Position %.2f %.2f %.2f", pos.x, pos.y, pos.z);
            float fov = camera.getFovDeg();
            if (ImGui::SliderFloat("FOV", &fov, 20.0f, 120.0f, "%.0f deg"))
                camera.setFov(fov);
            float speed = controller.getMoveSpeed();
            if (ImGui::SliderFloat("Speed", &speed, 0.5f, 50.0f, "%.1f", ImGuiSliderFlags_Logarithmic))
                controller.setMoveSpeed(speed);
        }

        if (ImGui::CollapsingHeader("Renderer", ImGuiTreeNodeFlags_DefaultOpen)) {
            const Renderer::Stats s = renderer.stats();
            if (s.visibleInstances >= 0)
                ImGui::Text("%zu models, %lld instances, %lld visible", s.models, static_cast<long long>(s.instances),
                            static_cast<long long>(s.visibleInstances));
            else
                ImGui::Text("%zu models, %lld instances (culled on GPU)", s.models, static_cast<long long>(s.instances));
            ImGui::Text("%d MDI calls, %lld commands", s.multiDrawCalls, static_cast<long long>(s.commands));
            ImGui::SetItemTooltip("Opaque meshes: one glMultiDrawElementsIndirect for static meshes, one for skinned.\n"
                                  "One command per mesh with instances (per skinned instance and submesh);\n"
                                  "materials never split them. GPU culling keeps every command, at 0 instances\n"
                                  "when culled.");
            if (s.transparent > 0) {
                ImGui::Text("%zu transparent calls (%zu of %zu visible)", s.transparentCalls, s.visibleTransparent,
                            s.transparent);
                ImGui::SetItemTooltip("One glDrawElementsBaseVertex per visible transparent submesh and face side\n"
                                      "(back faces, then front faces), sorted back to front");
            }
            usageRow("Vertices", s.vertices, s.vertexCapacity);
            usageRow("Indices", s.indices, s.indexCapacity);
            usageRow("Commands", s.commands, s.commandCapacity);
            usageRow("Tex layers", s.textureLayers, s.textureLayerCapacity);
            ImGui::TextDisabled("Layer size %dx%d", s.textureSize, s.textureSize);
            ImGui::Text("%zu lights, %zu cluster refs", s.lights, s.clusterRefs);
            ImGui::Text("%zu reflection probes", s.reflectionProbes);
            usageRow("Refl. layers", s.reflectionLayers, s.reflectionLayerCapacity);
            ImGui::SetItemTooltip("Prefiltered cubemaps (%dx%d per face): the sky in layer 0, then one per\n"
                                  "probe cubemap. Grows by doubling.", s.reflectionSize, s.reflectionSize);

            int culling = static_cast<int>(renderer.culling());
            if (ImGui::Combo("Culling", &culling, "Off\0CPU\0GPU\0"))
                renderer.setCulling(static_cast<Renderer::Culling>(culling));
            float renderScale = renderer.renderScale();
            if (ImGui::SliderFloat("Render scale", &renderScale, 0.25f, 1.0f, "%.2f"))
                renderer.setRenderScale(renderScale);
            bool prepass = renderer.depthPrepass();
            if (ImGui::Checkbox("Depth prepass", &prepass))
                renderer.setDepthPrepass(prepass);
            Renderer::ShadowSettings& shadows = renderer.shadowSettings();
            ImGui::Checkbox("Shadows", &shadows.enabled);
            ImGui::BeginDisabled(!shadows.enabled);
            static constexpr const char* QualityNames[] = {"Low", "Medium", "High", "Ultra"};
            if (ImGui::BeginCombo("Shadow preset", "Apply...")) {
                for (int q = 0; q < 4; ++q) {
                    if (ImGui::Selectable(QualityNames[q])) {
                        const bool showCascades = shadows.showCascades;
                        shadows = Renderer::ShadowSettings::preset(static_cast<Renderer::ShadowQuality>(q));
                        shadows.showCascades = showCascades;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Low: 2 x 1024, 3x3, 30 m\n"
                                  "Medium: 3 x 1024, 3x3, 50 m (Intel HD 4600)\n"
                                  "High: 4 x 2048, 5x5, 80 m, blended\n"
                                  "Ultra: 4 x 4096, 7x7, 150 m, blended");
            static constexpr int ShadowSizes[] = {512, 1024, 2048, 4096};
            if (ImGui::BeginCombo("Shadow map", std::to_string(shadows.size).c_str())) {
                for (const int size : ShadowSizes) {
                    if (ImGui::Selectable(std::to_string(size).c_str(), size == shadows.size))
                        shadows.size = size;
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Per cascade");
            ImGui::SliderInt("Cascades", &shadows.cascades, 1, Renderer::MaxCascades);
            ImGui::SliderFloat("Shadow distance", &shadows.distance, 5.0f, 300.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("Split lambda", &shadows.splitLambda, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("0: equal slices; 1: logarithmic, most resolution close to the camera");
            ImGui::SliderFloat("Cascade blend", &shadows.cascadeBlend, 0.0f, 0.5f, "%.2f");
            ImGui::SetItemTooltip("Fraction of each cascade faded into the next; 0 = hard switch.\n"
                                  "Pixels in the band sample two cascades");
            int filter = static_cast<int>(shadows.filter);
            if (ImGui::Combo("Shadow filter", &filter, "3x3 (4 taps)\0" "5x5 (9 taps)\0" "7x7 (16 taps)\0"))
                shadows.filter = static_cast<Renderer::ShadowFilter>(filter);
            ImGui::Checkbox("Show cascades", &shadows.showCascades);
            ImGui::EndDisabled();
        }

        if (ImGui::CollapsingHeader("Animation", ImGuiTreeNodeFlags_DefaultOpen)) {
            const AnimationStats& stats = animationStats();
            ImGui::Text("Animators %d   posed %d", stats.animators, stats.evaluated);
            ImGui::Text("Culled %d   LOD skipped %d", stats.culled, stats.skipped);
            ImGui::SetItemTooltip("Play mode: out of the game camera's view, and far ones updating every 2nd / 4th frame");
            AnimationSettings& settings = animationSettings();
            ImGui::Checkbox("Level of Detail", &settings.lod);
            ImGui::BeginDisabled(!settings.lod);
            ImGui::DragFloat("Half Rate Below", &settings.halfRateBelow, 0.001f, 0.0f, 1.0f, "%.3f");
            ImGui::SetItemTooltip("Size on screen (radius over half the view height) under which an Animator updates every 2nd frame");
            ImGui::DragFloat("Quarter Rate Below", &settings.quarterRateBelow, 0.001f, 0.0f, 1.0f, "%.3f");
            ImGui::EndDisabled();
        }
        if (const PhysicsWorld* physics = context.scene.registry().ctx().find<PhysicsWorld>();
            physics && ImGui::CollapsingHeader("Physics", ImGuiTreeNodeFlags_DefaultOpen)) {
            const PhysicsStats stats = physics->stats();
            ImGui::Text("Bodies %zu   awake %zu   touching pairs %zu", stats.bodies, stats.activeBodies,
                        stats.contactPairs);
            ImGui::Text("Last step %.2f ms", stats.stepMs);
            ImGui::SetItemTooltip("Sync, Jolt update, write back and events of the last fixed step (Play mode)");
        }
        if (ImGui::CollapsingHeader("UI", ImGuiTreeNodeFlags_DefaultOpen)) {
            const UIRenderer::Stats ui = context.ui.frameStats();
            ImGui::Text("%zu vertices, %zu batches", ui.vertices, ui.batches);
            ImGui::TextDisabled("Every UI view of the last frame");
        }

        if (ImGui::CollapsingHeader("Shaders", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool autoReload = renderer.shaderAutoReload();
            if (ImGui::Checkbox("Auto reload", &autoReload))
                renderer.setShaderAutoReload(autoReload);
            ImGui::SameLine();
            if (ImGui::Button("Reload now"))
                renderer.reloadShaders();
            if (!renderer.shaderError().empty())
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", renderer.shaderError().c_str());
        }

        ImGui::Checkbox("ImGui demo", &m_showDemo);
    }
    ImGui::End();

    if (m_showDemo)
        ImGui::ShowDemoWindow(&m_showDemo);
}
