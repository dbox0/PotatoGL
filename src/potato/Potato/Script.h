#pragma once

// Everything a script needs, in one include:
//
//   #include <Potato/Script.h>
//
//   struct Spinner
//   {
//       float speed = 90.0f;  // degrees per second
//
//       void onUpdate(ScriptContext& ctx)
//       {
//           ctx.transform().rotate(speed * Math::DegToRad * Time::deltaTime(), Math::Vec3(0, 1, 0));
//       }
//       static void fields(ComponentInfo& info) { info.field<&Spinner::speed>("speed"); }
//   };
//   REGISTER_SCRIPT(Spinner);  // in the .cpp

#include "engine/anim/AnimationSystem.h"
#include "engine/app/Settings.h"
#include "engine/core/Input.h"
#include "engine/core/Prefs.h"
#include "engine/physics/Physics.h"
#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/Components.h"
#include "engine/scene/SaveGame.h"
#include "engine/scene/Transform.h"
#include "engine/script/GameObject.h"
#include "engine/script/ScriptContext.h"
#include "engine/script/ScriptRegistry.h"
#include "engine/script/ScriptRunner.h"

#include <Potato/Core.h>
#include <Potato/Math.h>

using potato::Time;
namespace Math = potato::Math;
using potato::Math::Ease;
