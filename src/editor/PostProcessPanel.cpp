#include "PostProcessPanel.h"

#include "engine/render/Renderer.h"

#include <imgui.h>

void PostProcessPanel::draw(Renderer& renderer)
{
    if (!m_open)
        return;

    ImGui::SetNextWindowSize(ImVec2(320.0f, 160.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(WindowName, &m_open)) {
        Renderer::PostProcessSettings& post = renderer.postProcess();

        if (ImGui::CollapsingHeader("Tonemapping", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat("Exposure", &post.exposure, 0.05f, 16.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
            int tonemapper = static_cast<int>(post.tonemapper);
            if (ImGui::Combo("Tonemapper", &tonemapper, "ACES\0Reinhard\0None\0"))
                post.tonemapper = static_cast<Renderer::Tonemapper>(tonemapper);
        }

        if (ImGui::CollapsingHeader("Anti-aliasing", ImGuiTreeNodeFlags_DefaultOpen))
            ImGui::Checkbox("FXAA", &post.fxaa);

        ImGui::Separator();
        if (ImGui::Button("Reset to defaults"))
            post = Renderer::PostProcessSettings{};
    }
    ImGui::End();
}
