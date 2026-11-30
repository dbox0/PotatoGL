#include "ShadowsPanel.h"

#include "engine/render/Renderer.h"

#include <imgui.h>

#include <string>

void ShadowsPanel::draw(Renderer& renderer)
{
    if (!m_open)
        return;

    ImGui::SetNextWindowSize(ImVec2(340.0f, 300.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(WindowName, &m_open)) {
        Renderer::ShadowSettings& shadows = renderer.shadowSettings();
        ImGui::Checkbox("Enabled", &shadows.enabled);
        ImGui::BeginDisabled(!shadows.enabled);

        static constexpr const char* QualityNames[] = {"Low", "Medium", "High", "Ultra"};
        if (ImGui::BeginCombo("Preset", "Apply...")) {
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

        if (ImGui::CollapsingHeader("Cascades", ImGuiTreeNodeFlags_DefaultOpen)) {
            static constexpr int Sizes[] = {512, 1024, 2048, 4096};
            if (ImGui::BeginCombo("Map size", std::to_string(shadows.size).c_str())) {
                for (const int size : Sizes) {
                    if (ImGui::Selectable(std::to_string(size).c_str(), size == shadows.size))
                        shadows.size = size;
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Per cascade");
            ImGui::SliderInt("Count", &shadows.cascades, 1, Renderer::MaxCascades);
            ImGui::SetItemTooltip("Each cascade is another depth pass over the casters in its box");
            ImGui::SliderFloat("Distance", &shadows.distance, 5.0f, 300.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
            ImGui::SliderFloat("Split lambda", &shadows.splitLambda, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("0: equal slices; 1: logarithmic, most resolution close to the camera");
            ImGui::SliderFloat("Blend", &shadows.cascadeBlend, 0.0f, 0.5f, "%.2f");
            ImGui::SetItemTooltip("Fraction of each cascade faded into the next; 0 = hard switch.\n"
                                  "Pixels in the band sample two cascades");
        }

        if (ImGui::CollapsingHeader("Filtering", ImGuiTreeNodeFlags_DefaultOpen)) {
            int filter = static_cast<int>(shadows.filter);
            if (ImGui::Combo("Filter", &filter, "3x3 (4 taps)\0" "5x5 (9 taps)\0" "7x7 (16 taps)\0"))
                shadows.filter = static_cast<Renderer::ShadowFilter>(filter);
            ImGui::SetItemTooltip("Wider is softer and costs more per pixel");
        }

        if (ImGui::CollapsingHeader("Debug", ImGuiTreeNodeFlags_DefaultOpen))
            ImGui::Checkbox("Show cascades", &shadows.showCascades);
        ImGui::EndDisabled();

        ImGui::Separator();
        if (ImGui::Button("Reset to defaults"))
            shadows = Renderer::ShadowSettings{};
    }
    ImGui::End();
}
