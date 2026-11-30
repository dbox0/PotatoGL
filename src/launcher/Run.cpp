// Compiled into each game executable by potato_add_game(), with its project folder and
// whether it opens the editor
#include <Potato/Game.h>

#include "engine/app/App.h"

#ifdef POTATO_WITH_EDITOR
#include "editor/Editor.h"
#include "engine/core/LogCapture.h"
#endif

#include <cstdlib>

int potato::run(const ProjectConfig& project, std::unique_ptr<Game> game)
{
#ifdef POTATO_WITH_EDITOR
    logcapture::start();
    struct StopCapture
    {
        ~StopCapture() { logcapture::stop(); }
    } stopCapture;
#endif
    ProjectConfig config = project;
#ifdef POTATO_PROJECT_DIR
    if (config.projectDir.empty())
        config.projectDir = POTATO_PROJECT_DIR;
#endif
    App app;
    app.setGame(std::move(game));
#ifdef POTATO_WITH_EDITOR
    app.setOverlay(std::make_unique<Editor>());
#endif
    if (!app.init(config))
        return EXIT_FAILURE;
    app.run();
    return EXIT_SUCCESS;
}
