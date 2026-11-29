#pragma once

#include <Potato/Script.h>

// Example script: on an object with a trigger collider (or one that walks into one),
// logs who comes and goes
struct TriggerLogger
{
    int inside = 0;

    void onTriggerEnter(ScriptContext& ctx, GameObject other);
    void onTriggerExit(ScriptContext& ctx, GameObject other);
};
