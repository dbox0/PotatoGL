#pragma once

#include <string>

struct ProjectConfig
{
    std::string name = "Potato";  // window title
    int width = 1280;
    int height = 720;
    // Folder holding the project's assets/. Empty: the one potato_add_game() points at
    // in Debug and editor builds, else next to the executable.
    std::string projectDir;
    std::string startupScene = "assets/Scenes/Main.scene";
    // Editor builds with hot reload: the shared library holding the project's scripts
    // (set by potato_add_game). Empty: the scripts are linked into the executable.
    std::string scriptLibrary;
};
