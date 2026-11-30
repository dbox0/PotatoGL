// Headless checks of ScriptHotReload: swaps script libraries built from
// tests/hotreload/Mover.cpp under a live scene, the way the editor does in Edit mode.
// Build with -DPOTATO_BUILD_TESTS=ON (Linux), run with ctest (or the HotReloadTests executable).
#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/ComponentReflection.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"
#include "engine/script/Scheduler.h"
#include "engine/script/ScriptHotReload.h"
#include "engine/script/ScriptRunner.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <variant>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            ++failures;                                                    \
            std::printf("FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);   \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
        }                                                                  \
    } while (0)

// What the build would write; each step copies one version over it
static const fs::path Library = fs::path(HOTRELOAD_DIR) / "libHotReloadScripts.so";

static void build(const char* version)
{
    std::error_code ec;
    fs::copy_file(version, Library, fs::copy_options::overwrite_existing, ec);
    CHECK(!ec, "copy %s: %s", version, ec.message().c_str());
}

static const FieldInfo* findField(const ComponentInfo& info, const std::string& key)
{
    for (const FieldInfo& field : info.fields) {
        if (field.key == key)
            return &field;
    }
    return nullptr;
}

static float floatField(ComponentRegistry& components, Scene& scene, entt::entity e, const std::string& key)
{
    const ComponentInfo* info = components.find("Mover");
    if (!info || !info->has(scene.registry(), e))
        return -1.0f;
    const FieldInfo* field = findField(*info, key);
    if (!field)
        return -2.0f;
    const FieldValue value = field->get(info->get(scene.registry(), e));
    if (const float* f = std::get_if<float>(&value))
        return *f;
    if (const int* i = std::get_if<int>(&value))
        return static_cast<float>(*i);
    return -3.0f;
}

int main()
{
    Scene scene;
    ComponentRegistry components;
    registerSceneComponents(components);
    scene.registry().ctx().emplace<Scheduler>(scene);
    ScriptRunner scripts(scene, components);
    ScriptHotReload reload(scene, components, scripts, Library.string());

    // Version 1 at startup
    build(MOVER_V1);
    std::string error;
    CHECK(reload.loadInitial(&error), "initial load: %s", error.c_str());
    const ComponentInfo* mover = components.find("Mover");
    CHECK(mover && mover->isScript, "Mover registered");
    if (!mover)
        return 1;

    const entt::entity e = scene.createGameObject("Thing");
    mover->add(scene.registry(), e);
    const FieldInfo* speed = findField(*mover, "speed");
    CHECK(speed, "speed field");
    speed->set(mover->get(scene.registry(), e), FieldValue(5.0f));
    scripts.update(0.1f);
    CHECK(floatField(components, scene, e, "ticks") == 1.0f, "v1 ran: %f", floatField(components, scene, e, "ticks"));
    CHECK(scene.registry().get<Transform>(e).getPos().x == 5.0f, "moved by speed");

    // Version 2: same values, a new field at its default, the new code runs
    build(MOVER_V2);
    ScriptHotReload::Result result = reload.reload();
    CHECK(result.ok, "reload v2: %s", result.error.c_str());
    CHECK(result.restored == 1, "restored %d", result.restored);
    CHECK(floatField(components, scene, e, "speed") == 5.0f, "speed kept: %f", floatField(components, scene, e, "speed"));
    CHECK(floatField(components, scene, e, "extra") == 7.0f, "extra default: %f", floatField(components, scene, e, "extra"));
    CHECK(floatField(components, scene, e, "ticks") == 1.0f, "ticks kept");
    scripts.update(0.1f);
    CHECK(floatField(components, scene, e, "ticks") == 3.0f, "v2 ran: %f", floatField(components, scene, e, "ticks"));
    CHECK(scene.registry().get<Transform>(e).getPos().x == 10.0f, "transform untouched by the reload");

    // A library without Mover: the component goes, its values are kept aside
    build(MOVER_V0);
    result = reload.reload();
    CHECK(result.ok, "reload v0: %s", result.error.c_str());
    CHECK(!components.find("Mover"), "Mover gone");
    CHECK(result.missing.size() == 1 && result.missing[0] == "Mover", "Mover reported missing");
    scripts.update(0.1f);

    // Back again: restored from what was kept
    build(MOVER_V2);
    result = reload.reload();
    CHECK(result.ok, "reload v2 again: %s", result.error.c_str());
    CHECK(floatField(components, scene, e, "speed") == 5.0f, "speed back: %f", floatField(components, scene, e, "speed"));

    // A broken library: nothing changes
    {
        std::error_code ec;
        fs::remove(Library, ec);
        FILE* junk = std::fopen(Library.string().c_str(), "wb");
        if (junk) {
            std::fputs("not a library", junk);
            std::fclose(junk);
        }
    }
    result = reload.reload();
    CHECK(!result.ok && !result.error.empty(), "broken library refused");
    CHECK(floatField(components, scene, e, "speed") == 5.0f, "old code still there");
    scripts.update(0.1f);
    CHECK(floatField(components, scene, e, "ticks") == 5.0f, "old code still runs: %f",
          floatField(components, scene, e, "ticks"));

    if (failures == 0)
        std::printf("HotReloadTests: all passed\n");
    return failures == 0 ? 0 : 1;
}
