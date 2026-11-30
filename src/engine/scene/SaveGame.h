#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class ComponentRegistry;
class Scene;

// A slot's own values, for a load menu: "level" -> "Caves", "playtime" -> "01:12:40"
using SaveMeta = std::map<std::string, std::string, std::less<>>;

struct SaveInfo
{
    std::string slot;
    std::string scene;      // the scene's path when saved; empty if it had none
    std::int64_t time = 0;  // when saved, seconds since 1970 (UTC)
    SaveMeta meta;
};

// Save slots: the whole scene as the scene serializer writes it, plus the game's SaveMeta.
// App puts one in the scene registry's context; scripts reach it through ctx.saves():
//
//   ctx.saves().save("slot1", {{"level", "Caves"}});
//   if (ctx.saves().exists("slot1"))
//       ctx.saves().load("slot1");  // replaces the scene at the end of this frame
//
// Files are userDataDir()/saves/<slot>.save, JSON:
//   { "version": 1, "time": 1764500000, "scene": "...", "meta": { ... }, "state": { <scene> } }
//
// What a save keeps: every saved component field (the ones the inspector shows, script
// fields included) and the object uuids, so entity references survive. What it doesn't:
// anything else, like private script members, Rigidbody velocities, animation times and
// queued events. Loading rebuilds the scene from the save: scripts get onDestroy, then
// onCreate and onStart again with their saved fields. scene.path() is left as it is.
//
// Slot names are 1-64 letters, digits, '-' or '_'; anything else fails.
class SaveGames
{
private:
    Scene& m_scene;
    const ComponentRegistry& m_components;
    std::string m_pendingState;  // the scene text of a requested load
    std::string m_pendingSlot;

public:
    SaveGames(Scene& scene, const ComponentRegistry& components) : m_scene(scene), m_components(components) {}

    // Writes the scene now
    bool save(std::string_view slot, const SaveMeta& meta = {}, std::string* error = nullptr);
    // Reads and checks the slot now and queues it; App replaces the scene at the end of the
    // frame, after LateUpdate and the event flush, since scripts are mid-hook. False (and
    // nothing queued) if the slot is missing or broken. A later load replaces a queued one.
    bool load(std::string_view slot, std::string* error = nullptr);

    bool exists(std::string_view slot) const;
    bool remove(std::string_view slot);
    std::optional<SaveInfo> info(std::string_view slot) const;
    // Every readable slot, newest first
    std::vector<SaveInfo> list() const;

    bool hasPendingLoad() const { return !m_pendingSlot.empty(); }
    const std::string& pendingSlot() const { return m_pendingSlot; }
    void cancelPendingLoad();
    // Called by App. Replaces the scene with the queued save, clears the EventBus queue and
    // resets PhysicsWorld. False if nothing was queued or the load failed.
    bool applyPendingLoad(std::string* error = nullptr);

    static bool validSlotName(std::string_view slot);
    // userDataDir()/saves/
    static std::string directory();
    static std::string pathOf(std::string_view slot);
};
