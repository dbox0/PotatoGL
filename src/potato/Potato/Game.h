#pragma once

// A game's entry point and its systems side, in one include:
//
//   #include <Potato/Game.h>
//
//   int main(int, char**)
//   {
//       potato::ProjectConfig project;
//       project.name = "My Game";
//       return potato::run(project, std::make_unique<MyGame>());  // or no Game: scripts only
//   }

#include "engine/app/Game.h"
#include "engine/app/ProjectConfig.h"
#include "engine/core/EventBus.h"
#include "engine/core/Input.h"
#include "engine/physics/Physics.h"
#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"

#include <Potato/Core.h>
#include <Potato/Math.h>

#include <entt/entt.hpp>

#include <memory>

namespace potato
{
using ::Game;
using ::GameContext;
using ::ProjectConfig;

// Opens the window, runs until it closes and returns the exit code. In builds with the
// editor (POTATO_BUILD_EDITOR) it opens the editor on the project instead.
int run(const ProjectConfig& project, std::unique_ptr<Game> game = nullptr);
}  // namespace potato
