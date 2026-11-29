#include "TriggerLogger.h"

#include <algorithm>
#include <cstdio>

REGISTER_SCRIPT(TriggerLogger);

void TriggerLogger::onTriggerEnter(ScriptContext& ctx, GameObject other)
{
    ++inside;
    std::printf("[%s] %s entered (%d inside)\n", ctx.gameObject().name().c_str(), other.name().c_str(), inside);
}

void TriggerLogger::onTriggerExit(ScriptContext& ctx, GameObject other)
{
    inside = std::max(0, inside - 1);
    std::printf("[%s] %s left (%d inside)\n", ctx.gameObject().name().c_str(),
                other ? other.name().c_str() : "(destroyed)", inside);
}
