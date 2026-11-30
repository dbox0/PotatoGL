// Headless checks of Prefs and SaveGames against a temporary user data folder.
// Build with -DPOTATO_BUILD_TESTS=ON, run with ctest (or the SaveGameTests executable).
#include "engine/core/EventBus.h"
#include "engine/core/Paths.h"
#include "engine/core/Prefs.h"
#include "engine/physics/Physics.h"
#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/ComponentReflection.h"
#include "engine/scene/SaveGame.h"
#include "engine/scene/Scene.h"
#include "engine/scene/Transform.h"
#include "engine/script/ScriptRunner.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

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

static int starts = 0;
static int destroys = 0;

struct Counter
{
    int count = 0;
    int unsaved = 0;  // not a field: a load resets it

    void onStart(ScriptContext&) { ++starts; }
    void onDestroy(ScriptContext&) { ++destroys; }
    static void fields(ComponentInfo& info) { info.field<&Counter::count>("count"); }
};

static void prefs()
{
    Prefs::reload();
    Prefs::deleteAll();
    CHECK(Prefs::getInt("missing", 7) == 7, "fallback");
    Prefs::setInt("score", 42);
    Prefs::setFloat("volume", 0.8f);
    Prefs::setBool("fullscreen", true);
    Prefs::setString("name", "Potato");
    CHECK(Prefs::getInt("score") == 42, "int");
    CHECK(Prefs::getFloat("score") == 42.0f, "int reads as float");
    CHECK(Prefs::getInt("volume") == 0, "float reads as int");
    CHECK(Prefs::getString("score", "x") == "x", "wrong kind gives the fallback");
    CHECK(Prefs::hasKey("name") && !Prefs::hasKey("Name"), "case sensitive");

    std::string error;
    CHECK(Prefs::save(&error), "%s", error.c_str());
    Prefs::setInt("score", 1);  // unsaved, dropped by reload
    Prefs::reload();
    CHECK(Prefs::getInt("score") == 42, "saved int survives a reload");
    CHECK(std::abs(Prefs::getFloat("volume") - 0.8f) < 1e-6f, "float");
    CHECK(Prefs::getBool("fullscreen"), "bool");
    CHECK(Prefs::getString("name") == "Potato", "string");

    std::string text;
    CHECK(readFile(Prefs::path(), text) && text.find("0.8,") != std::string::npos, "float written short: %s",
          text.c_str());

    Prefs::deleteKey("name");
    CHECK(!Prefs::hasKey("name"), "deleted");
    CHECK(Prefs::save(), "save after delete");
    Prefs::reload();
    CHECK(!Prefs::hasKey("name") && Prefs::hasKey("score"), "delete persisted");
}

static void slots()
{
    Scene scene;
    ComponentRegistry components;
    registerSceneComponents(components);
    scene.registry().ctx().emplace<EventBus>();
    scene.registry().ctx().emplace<PhysicsWorld>();
    ScriptRunner scripts(scene, components);
    scripts.add<Counter>("Counter");
    SaveGames& saves = scene.registry().ctx().emplace<SaveGames>(scene, components);
    for (const SaveInfo& info : saves.list())
        saves.remove(info.slot);

    const entt::entity player = scene.createGameObject("Player");
    scene.registry().get<Transform>(player).setPos({1.0f, 2.0f, 3.0f});
    scene.registry().emplace<Counter>(player).count = 5;
    const entt::entity child = scene.createGameObject("Sword", player);
    const std::uint64_t playerUuid = scene.uuidOf(player);
    const std::uint64_t childUuid = scene.uuidOf(child);
    scripts.update(0.0f);
    CHECK(starts == 1, "started once: %d", starts);

    std::string error;
    CHECK(!saves.save("../escape", {}, &error), "path in slot name rejected");
    CHECK(!saves.save("", {}, &error), "empty slot name rejected");
    CHECK(saves.save("slot1", {{"level", "Caves"}}, &error), "%s", error.c_str());
    CHECK(saves.exists("slot1") && !saves.exists("slot2"), "exists");

    // Play on, then load the save back
    scene.registry().get<Transform>(player).setPos({9.0f, 9.0f, 9.0f});
    scene.registry().get<Counter>(player).count = 99;
    scene.registry().get<Counter>(player).unsaved = 3;
    scene.createGameObject("Extra");

    CHECK(!saves.load("slot2", &error), "missing slot fails");
    CHECK(!saves.hasPendingLoad(), "failed load queues nothing");
    CHECK(saves.load("slot1", &error), "%s", error.c_str());
    CHECK(saves.hasPendingLoad() && saves.pendingSlot() == "slot1", "queued");
    CHECK(scene.registry().get<Counter>(player).count == 99, "load waits for applyPendingLoad");
    CHECK(saves.applyPendingLoad(&error), "%s", error.c_str());
    CHECK(!saves.hasPendingLoad(), "applied once");
    CHECK(destroys == 1, "old script destroyed: %d", destroys);

    const entt::entity loaded = scene.findByUuid(playerUuid);
    CHECK(loaded != entt::null, "uuid kept");
    if (loaded != entt::null) {
        const glm::vec3 pos = scene.registry().get<Transform>(loaded).getPos();
        CHECK(pos == glm::vec3(1.0f, 2.0f, 3.0f), "position restored");
        const Counter* counter = scene.registry().try_get<Counter>(loaded);
        CHECK(counter && counter->count == 5 && counter->unsaved == 0, "script field restored");
        const entt::entity sword = scene.findByUuid(childUuid);
        CHECK(sword != entt::null && scene.parentOf(sword) == loaded, "hierarchy restored");
    }
    bool extra = false;
    for (auto [e, n] : scene.registry().view<Name>().each())
        extra = extra || n.value == "Extra";
    CHECK(!extra, "objects made after the save are gone");
    scripts.update(0.0f);
    CHECK(starts == 2, "loaded script starts again: %d", starts);

    // Slot listing
    CHECK(saves.save("slot2"), "second slot");
    const std::vector<SaveInfo> list = saves.list();
    CHECK(list.size() == 2, "two slots: %zu", list.size());
    const std::optional<SaveInfo> info = saves.info("slot1");
    CHECK(info && info->meta.at("level") == "Caves" && info->time > 0, "meta and time");

    // Broken files
    CHECK(writeFileAtomic(SaveGames::pathOf("broken"), "{ nope"), "write broken");
    CHECK(!saves.load("broken", &error), "broken slot fails");
    CHECK(!saves.info("broken"), "broken slot has no info");
    CHECK(saves.list().size() == 2, "broken slot not listed");

    CHECK(saves.remove("slot1") && !saves.exists("slot1"), "removed");
    CHECK(!saves.remove("slot1"), "remove twice");
    saves.load("slot2");
    saves.cancelPendingLoad();
    CHECK(!saves.applyPendingLoad(), "cancelled");
}

int main()
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "PotatoSaveGameTests";
    std::error_code ec;
    fs::remove_all(dir, ec);
    setUserDataDir(dir.string());

    prefs();
    slots();

    fs::remove_all(dir, ec);
    if (failures == 0)
        std::printf("SaveGameTests: all passed\n");
    return failures == 0 ? 0 : 1;
}
