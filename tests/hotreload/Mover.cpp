// A script built into the HotReloadTests libraries in three versions (MOVER_VERSION):
// 0 doesn't register it, 2 adds a field. See tests/HotReloadTests.cpp.
#include <Potato/Script.h>

// Storage only the library's code knows: the reload must drop it before unloading
struct MoverTrail
{
    int steps = 0;
};

struct Mover
{
    float speed = 1.0f;
#if MOVER_VERSION >= 2
    float extra = 7.0f;
#endif
    int created = 0;
    int ticks = 0;

    void onCreate(ScriptContext& ctx)
    {
        ++created;
        ctx.registry().emplace_or_replace<MoverTrail>(ctx.self);
    }
    void onUpdate(ScriptContext& ctx)
    {
        ticks += MOVER_VERSION;  // which code ran
        ctx.transform().translate(Math::Vec3(speed, 0.0f, 0.0f));
    }

    static void fields(ComponentInfo& info)
    {
        info.field<&Mover::speed>("speed");
#if MOVER_VERSION >= 2
        info.field<&Mover::extra>("extra");
#endif
        info.field<&Mover::ticks>("ticks");
    }
};

#if MOVER_VERSION > 0
REGISTER_SCRIPT(Mover);
#endif
