#include "ScriptRebuild.h"

#include "editor/AssetOps.h"
#include "editor/ChildProcess.h"

#include <imgui.h>

#include <cstdio>
#include <vector>

namespace fs = std::filesystem;

static constexpr double HotScanInterval = 0.5;   // seconds; a directory walk, cheap enough
static constexpr double RestartScanInterval = 2.0;
static constexpr double QuietTime = 0.3;         // after the last change, so a save-all builds once

static const ImVec4 Amber(1.0f, 0.75f, 0.3f, 1.0f);
static const ImVec4 Red(1.0f, 0.4f, 0.4f, 1.0f);
static const ImVec4 Green(0.4f, 0.9f, 0.4f, 1.0f);

static bool isScriptFile(const fs::path& path)
{
    const fs::path ext = path.extension();
    return ext == ".cpp" || ext == ".h" || ext == ".hpp" || ext == ".inl";
}

ScriptRebuild::~ScriptRebuild()
{
    if (m_worker.joinable())
        m_worker.join();  // killing the compiler midway leaves half-written objects
}

ScriptRebuild::Snapshot ScriptRebuild::scan() const
{
    Snapshot files;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(assetops::root(), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec) || !isScriptFile(it->path()))
            continue;
        const fs::file_time_type time = it->last_write_time(ec);
        if (!ec)
            files.emplace(it->path(), time);
        ec.clear();
    }
    return files;
}

ScriptRebuild::Action ScriptRebuild::poll(double now, bool editing)
{
    if (!available())
        return Action::None;

    Action action = Action::None;
    if (m_ran && !m_running && !m_finishSeen) {
        m_finishSeen = true;
        if (m_exitCode != 0)
            std::printf("Script build failed: see File > Script Build Output\n");
        else if (m_info.hotReload)
            m_reloadPending = true;
        else
            action = Action::Restart;
    }
    if (m_reloadPending && editing) {
        m_reloadPending = false;
        action = Action::Reload;
    }

    if (m_running || now < m_nextScan)
        return action;
    m_nextScan = now + (m_info.hotReload ? HotScanInterval : RestartScanInterval);
    Snapshot files = scan();
    if (!m_scanned) {
        m_scanned = true;
        m_lastScan = files;
        m_baseline = files;
        // Edited since the build: the loaded code is older than the files
        std::error_code ec;
        const fs::file_time_type builtAt = fs::last_write_time(m_info.output, ec);
        for (const auto& [path, time] : files)
            m_stale = m_stale || ec || time > builtAt;
    } else {
        if (files != m_lastScan)
            m_changedAt = now;
        m_lastScan = std::move(files);
        m_stale = m_stale || m_lastScan != m_baseline;
    }
    if (m_info.hotReload && m_stale && now - m_changedAt >= QuietTime)
        start(m_lastScan);
    return action;
}

void ScriptRebuild::reloaded(const std::string& error)
{
    m_reloadError = error;
    if (!error.empty()) {
        std::printf("Script reload failed: %s\n", error.c_str());
        m_logOpen = true;
    }
}

void ScriptRebuild::start(Snapshot files)
{
    if (m_running || !available())
        return;
    if (m_worker.joinable())
        m_worker.join();
    {
        std::lock_guard lock(m_logMutex);
        m_log.clear();
    }
    // What this build sees; changes from here on make the next one
    m_baseline = std::move(files);
    m_stale = false;
    m_reloadError.clear();
    m_running = true;
    m_ran = false;
    m_finishSeen = false;
    m_worker = std::thread([this] { run(); });
}

void ScriptRebuild::run()
{
    const auto log = [this](std::string_view text) {
        std::lock_guard lock(m_logMutex);
        m_log.append(text);
        m_scrollToEnd = true;
    };
    std::vector<std::string> args = {m_info.cmake, "--build", m_info.binaryDir, "--target", m_info.target, "--parallel"};
    if (!m_info.config.empty()) {
        args.push_back("--config");
        args.push_back(m_info.config);
    }
    std::string line = ">";
    for (const std::string& arg : args)
        line += " " + arg;
    log(line + "\n");

    std::string error;
    if (!m_info.hotReload && !childprocess::moveExecutableAside(&error)) {
        log(error + "\n");
        m_exitCode = -1;
    } else {
        m_exitCode = childprocess::run(args, log);
        if (m_exitCode != 0 && !m_info.hotReload)
            childprocess::restoreExecutable();
    }
    m_ran = true;
    m_running = false;
}

ScriptRebuild::Action ScriptRebuild::drawMenuBarButton(bool editing)
{
    if (!available())
        return Action::None;
    const bool failed = m_ran && !m_running && m_exitCode != 0;
    Action action = Action::None;

    if (m_running) {
        ImGui::PushStyleColor(ImGuiCol_Text, Amber);
        if (ImGui::SmallButton("Compiling scripts..."))
            m_logOpen = true;
        ImGui::PopStyleColor();
    } else if (failed || !m_reloadError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, Red);
        if (ImGui::SmallButton(failed ? "Script build failed" : "Script reload failed"))
            m_logOpen = true;
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Show the details");
    } else if (m_info.hotReload) {
        if (m_reloadPending)
            ImGui::TextColored(Amber, "Scripts rebuilt: they reload when Play stops");
    } else if (m_ran) {
        // Restart was asked once when the build finished; this retries if that was cancelled
        if (ImGui::SmallButton("Restart to load scripts"))
            action = Action::Restart;
    } else if (m_stale) {
        ImGui::PushStyleColor(ImGuiCol_Text, Amber);
        ImGui::BeginDisabled(!editing);
        if (ImGui::SmallButton("Scripts changed: Rebuild & Restart"))
            start(m_lastScan);
        ImGui::EndDisabled();
        ImGui::PopStyleColor();
        if (!editing)
            ImGui::SetItemTooltip("Stop playing to rebuild");
    }
    return action;
}

void ScriptRebuild::drawMenuItems(bool editing)
{
    if (!available())
        return;
    if (m_info.hotReload) {
        if (ImGui::MenuItem("Recompile Scripts", nullptr, false, !m_running))
            start(scan());
    } else if (ImGui::MenuItem("Rebuild && Restart", nullptr, false, editing && !m_running)) {
        start(scan());
    }
    ImGui::MenuItem("Script Build Output", nullptr, &m_logOpen);
}

void ScriptRebuild::drawLogWindow()
{
    if (!m_logOpen)
        return;
    ImGui::SetNextWindowSize(ImVec2(720, 420), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(WindowName, &m_logOpen)) {
        ImGui::End();
        return;
    }
    ImGui::BeginDisabled(m_running);
    if (ImGui::Button(m_running ? "Building..." : "Rebuild"))
        start(scan());
    ImGui::EndDisabled();
    if (m_ran && !m_running) {
        ImGui::SameLine();
        if (m_exitCode != 0)
            ImGui::TextColored(Red, "Failed (exit code %d)", m_exitCode.load());
        else if (!m_reloadError.empty())
            ImGui::TextColored(Red, "Built, but the reload failed: %s", m_reloadError.c_str());
        else
            ImGui::TextColored(Green, "Done");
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
