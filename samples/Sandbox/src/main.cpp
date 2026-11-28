#include "Gameplay.h"

#include <Potato/Game.h>

int main(int, char**)
{
    potato::ProjectConfig project;
    project.name = "Sandbox";
    return potato::run(project, std::make_unique<Gameplay>());
}
