#include "BuildGamePanel.h"

#include "editor/ChildProcess.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <vector>

BuildGamePanel::~BuildGamePanel()
{
    if (m_worker.joinable())
        m_worker.join();  // a running build finishes first; killing cmake midway leaves a broken folder
}

void BuildGamePanel::start()
{
    if (m_running || !m_info.valid())
        return;
    if (m_worker.joinable())
        m_worker.join();
    {
        std::lock_guard lock(m_logMutex);
        m_log.clear();
    }
    m_running = true;
    m_ran = true;
    m_worker = std::thread([this] { run(); });
}

void BuildGamePanel::run()
{
    std::vector<std::string> args = {m_info.cmake, "--build", m_info.binaryDir, "--target", m_info.target};
    if (!m_info.config.empty()) {
        args.push_back("--config");
        args.push_back(m_info.config);
    }
    {
        std::lock_guard lock(m_logMutex);
        for (std::size_t i = 0; i < args.size(); ++i)
            m_log += std::string(i ? " " : "> ") + args[i];
        m_log += "\n";
    }
    m_exitCode = childprocess::run(args, [this](std::string_view text) {
        std::lock_guard lock(m_logMutex);
        m_log.append(text);
        m_scrollToEnd = true;
    });
    m_running = false;
}

void BuildGamePanel::draw(bool sceneDirty)
{
    if (!m_open)
        return;
    ImGui::SetNextWindowSize(ImVec2(640, 420), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(WindowName, &m_open)) {
        ImGui::End();
        return;
    }
    if (!m_info.valid()) {
        ImGui::TextWrapped("This executable wasn't built by potato_add_game(), so it can't package itself. "
                           "Build the <game>_package target with CMake instead (see docs/Building.md).");
        ImGui::End();
        return;
    }

    ImGui::TextWrapped("Builds the game without the editor and packs its shaders and assets into data.pak.");
    ImGui::TextDisabled("Output: %s", m_info.packageDir.c_str());
    if (sceneDirty) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
        ImGui::TextWrapped("The open scene has unsaved changes; the package uses the files on disk.");
        ImGui::PopStyleColor();
    }

    ImGui::BeginDisabled(m_running);
    if (ImGui::Button(m_running ? "Building..." : "Build"))
        start();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_running || !m_ran || m_exitCode != 0);
    if (ImGui::Button("Open Folder"))
        SDL_OpenURL(("file://" + m_info.packageDir).c_str());
    ImGui::EndDisabled();
    if (m_ran && !m_running) {
        ImGui::SameLine();
        if (m_exitCode == 0)
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "Done");
        else
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Failed (exit code %d)", m_exitCode.load());
    }

    ImGui::Separator();
    if (ImGui::BeginChild("##log", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        std::lock_guard lock(m_logMutex);
        ImGui::TextUnformatted(m_log.data(), m_log.data() + m_log.size());
        if (m_scrollToEnd) {
            ImGui::SetScrollHereY(1.0f);
            m_scrollToEnd = false;
        }
    }
    ImGui::EndChild();
    ImGui::End();
}
