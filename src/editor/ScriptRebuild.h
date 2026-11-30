#pragma once

#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>

// Keeps the editor's scripts in step with their files (.cpp/.h under assets/).
//
// Hot reload (the scripts are a shared library, see ScriptHotReload): a change starts a
// build of the library's CMake target in the background; once it's built, the Editor
// reloads it in Edit mode (or when Play stops). Errors show in the Script Build window.
//
// Without it (scripts linked into the executable, e.g. on Windows): the menu bar offers
// Rebuild & Restart, which builds the game target and restarts the editor.
class ScriptRebuild
{
public:
    struct BuildInfo
    {
        std::string cmake;      // the cmake executable
        std::string binaryDir;  // the build folder
        std::string config;     // Debug, Release, ...; for multi-config generators
        std::string target;     // the script library's target, or the game's (this executable)
        std::string output;     // what the target writes, compared with the scripts' times
        bool hotReload = false; // target is the script library
        bool valid() const { return !cmake.empty() && !binaryDir.empty() && !target.empty(); }
    };

    enum class Action
    {
        None,
        Reload,   // hot reload: a new library is built
        Restart,  // no hot reload: the executable is rebuilt
    };

private:
    using Snapshot = std::map<std::filesystem::path, std::filesystem::file_time_type>;

    BuildInfo m_info;
    Snapshot m_baseline;   // the script files the loaded code was built from (or is being built from)
    Snapshot m_lastScan;
    bool m_scanned = false;
    bool m_stale = false;  // the files differ from m_baseline
    double m_nextScan = 0.0;
    double m_changedAt = 0.0;  // when the last change was seen; builds wait for a quiet moment

    std::thread m_worker;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_ran{false};
    std::atomic<int> m_exitCode{0};
    bool m_finishSeen = false;     // the finished build was acted on
    bool m_reloadPending = false;  // hot reload: built, waiting for Edit mode
    bool m_logOpen = false;
    bool m_scrollToEnd = false;
    std::mutex m_logMutex;
    std::string m_log;
    std::string m_reloadError;  // the last reload's failure, shown in the log window

    Snapshot scan() const;
    void start(Snapshot files);
    void run();

public:
    static constexpr const char* WindowName = "Script Build";

    ScriptRebuild() = default;
    ~ScriptRebuild();
    ScriptRebuild(const ScriptRebuild&) = delete;
    ScriptRebuild& operator=(const ScriptRebuild&) = delete;

    void setBuildInfo(BuildInfo info) { m_info = std::move(info); }
    bool available() const { return m_info.valid(); }
    bool hotReload() const { return m_info.hotReload; }

    // Once per frame. Rescans the script files now and then; with hot reload, starts a build
    // when they changed. Returns Action::Reload when the Editor should reload now; editing:
    // whether it can (Edit mode), else the reload waits.
    Action poll(double now, bool editing);
    // The reload the Editor did after Action::Reload; error empty when it worked
    void reloaded(const std::string& error);

    // The menu bar status/button; Action::Restart when clicked in Restart mode
    Action drawMenuBarButton(bool editing);
    // File menu items
    void drawMenuItems(bool editing);
    void drawLogWindow();
};
