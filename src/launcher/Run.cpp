// Compiled into each game executable by potato_add_game(), with its project folder and
// whether it opens the editor
#include <Potato/Game.h>

#include "engine/app/App.h"

#ifdef POTATO_WITH_EDITOR
#include "editor/ChildProcess.h"
#include "editor/Editor.h"
#include "engine/core/LogCapture.h"
#endif

#include <cstdlib>
#include <string>

#ifdef POTATO_WITH_EDITOR
// Set by the editor for the executable it restarts after Rebuild & Restart
static constexpr const char* RestartSceneVar = "POTATO_EDITOR_SCENE";
#endif

int potato::run(const ProjectConfig& project, std::unique_ptr<Game> game)
{
#ifdef POTATO_WITH_EDITOR
    logcapture::start();
    struct StopCapture
    {
        ~StopCapture() { logcapture::stop(); }
    } stopCapture;
    bool restart = false;
    std::string restartScene;
#endif
    ProjectConfig config = project;
#ifdef POTATO_PROJECT_DIR
    if (config.projectDir.empty())
        config.projectDir = POTATO_PROJECT_DIR;
#endif
#ifdef POTATO_WITH_EDITOR
    if (const char* scene = std::getenv(RestartSceneVar); scene && *scene)
        config.startupScene = scene;
#ifdef POTATO_SCRIPT_LIBRARY
    config.scriptLibrary = POTATO_SCRIPT_LIBRARY;
#endif
#endif
    {
        App app;
        app.setGame(std::move(game));
#ifdef POTATO_WITH_EDITOR
        auto editor = std::make_unique<Editor>();
        Editor* editorPtr = editor.get();  // owned by app from here
#ifdef POTATO_PACKAGE_TARGET
#ifdef POTATO_SCRIPT_LIBRARY
        editor->setBuildInfo({POTATO_CMAKE_COMMAND, POTATO_BINARY_DIR, POTATO_BUILD_CONFIG, POTATO_PACKAGE_TARGET,
                              POTATO_PACKAGE_DIR, POTATO_GAME_TARGET, POTATO_SCRIPT_TARGET, POTATO_SCRIPT_LIBRARY});
#else
        editor->setBuildInfo({POTATO_CMAKE_COMMAND, POTATO_BINARY_DIR, POTATO_BUILD_CONFIG, POTATO_PACKAGE_TARGET,
                              POTATO_PACKAGE_DIR, POTATO_GAME_TARGET, "", ""});
#endif
#endif
        app.setOverlay(std::move(editor));
#endif
        if (!app.init(config))
            return EXIT_FAILURE;
        app.run();
#ifdef POTATO_WITH_EDITOR
        restart = editorPtr->restartRequested();
        restartScene = editorPtr->restartScene();
#endif
    }  // the window and GL context close before the new process opens its own
#ifdef POTATO_WITH_EDITOR
    if (restart) {
        logcapture::stop();  // exec skips destructors
        childprocess::relaunch({{RestartSceneVar, restartScene}});
        return EXIT_FAILURE;  // only reached if the restart failed
    }
#endif
    return EXIT_SUCCESS;
}
