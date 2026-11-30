#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

// File > Build Game: runs the game's <target>_package CMake target in the background and
// shows its output. The package goes to <build>/package/<target>/ (see docs/Building.md).
class BuildGamePanel
{
public:
    // Where the game was configured; filled in by potato_add_game through the launcher
    struct BuildInfo
    {
        std::string cmake;       // the cmake executable
        std::string binaryDir;   // the build folder
        std::string config;      // Debug, Release, ...; for multi-config generators
        std::string target;      // <game>_package
        std::string packageDir;  // the release folder it writes
        std::string gameTarget;  // <game>: this executable, rebuilt by Rebuild & Restart
        std::string scriptTarget;   // <game>_scripts with hot reload, else empty
        std::string scriptLibrary;  // the file it writes
        bool valid() const { return !cmake.empty() && !binaryDir.empty() && !target.empty(); }
    };

private:
    bool m_open = false;
    BuildInfo m_info;
    std::thread m_worker;
    std::atomic<bool> m_running{false};
    std::atomic<int> m_exitCode{0};
    bool m_ran = false;
    bool m_scrollToEnd = false;
    std::mutex m_logMutex;
    std::string m_log;

    void start();
    void run();

public:
    static constexpr const char* WindowName = "Build Game";

    BuildGamePanel() = default;
    ~BuildGamePanel();
    BuildGamePanel(const BuildGamePanel&) = delete;
    BuildGamePanel& operator=(const BuildGamePanel&) = delete;

    void setBuildInfo(BuildInfo info) { m_info = std::move(info); }
    bool& open() { return m_open; }
    bool running() const { return m_running; }
    // sceneDirty: shows that unsaved changes won't be in the package
    void draw(bool sceneDirty);
};
