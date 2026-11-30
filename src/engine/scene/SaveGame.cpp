#include "SaveGame.h"

#include "engine/core/EventBus.h"
#include "engine/core/Paths.h"
#include "engine/physics/Physics.h"
#include "engine/scene/Scene.h"
#include "engine/scene/SceneSerializer.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <system_error>

using json = nlohmann::ordered_json;

static constexpr int SaveVersion = 1;
static constexpr std::string_view SaveExtension = ".save";

namespace
{
bool badSlot(std::string_view slot, std::string* error)
{
    if (SaveGames::validSlotName(slot))
        return false;
    if (error)
        *error = "bad slot name \"" + std::string(slot) + "\" (1-64 letters, digits, '-' or '_')";
    return true;
}

// The parsed file, or a discarded json with the reason in error
json readSave(std::string_view slot, std::string* error)
{
    std::string text;
    if (!readFile(SaveGames::pathOf(slot), text)) {
        if (error)
            *error = "no save in slot \"" + std::string(slot) + "\"";
        return json(json::value_t::discarded);
    }
    json file = json::parse(text, nullptr, false);
    if (!file.is_object() || !file.contains("state") || !file["state"].is_object()) {
        if (error)
            *error = "save in slot \"" + std::string(slot) + "\" is broken";
        return json(json::value_t::discarded);
    }
    if (file.value("version", 0) > SaveVersion) {
        if (error)
            *error = "save in slot \"" + std::string(slot) + "\" is from a newer version";
        return json(json::value_t::discarded);
    }
    return file;
}

SaveInfo infoOf(std::string_view slot, const json& file)
{
    SaveInfo info;
    info.slot = std::string(slot);
    info.scene = file.value("scene", std::string());
    info.time = file.value("time", std::int64_t{0});
    if (const auto it = file.find("meta"); it != file.end() && it->is_object()) {
        for (const auto& [key, value] : it->items()) {
            if (value.is_string())
                info.meta.emplace(key, value.get<std::string>());
        }
    }
    return info;
}
}  // namespace

bool SaveGames::validSlotName(std::string_view slot)
{
    if (slot.empty() || slot.size() > 64)
        return false;
    return std::all_of(slot.begin(), slot.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    });
}

std::string SaveGames::directory()
{
    return userDataDir() + "saves/";
}

std::string SaveGames::pathOf(std::string_view slot)
{
    return directory() + std::string(slot) + std::string(SaveExtension);
}

bool SaveGames::save(std::string_view slot, const SaveMeta& meta, std::string* error)
{
    if (badSlot(slot, error))
        return false;
    json state = json::parse(saveScene(m_scene, m_components), nullptr, false);
    if (!state.is_object()) {
        if (error)
            *error = "couldn't serialize the scene";
        return false;
    }
    json file = json::object();
    file["version"] = SaveVersion;
    file["time"] = static_cast<std::int64_t>(std::time(nullptr));
    file["scene"] = m_scene.path();
    json metaJson = json::object();
    for (const auto& [key, value] : meta)
        metaJson[key] = value;
    file["meta"] = std::move(metaJson);
    file["state"] = std::move(state);
    return writeFileAtomic(pathOf(slot), file.dump(1) + "\n", error);
}

bool SaveGames::load(std::string_view slot, std::string* error)
{
    if (badSlot(slot, error))
        return false;
    const json file = readSave(slot, error);
    if (file.is_discarded())
        return false;
    m_pendingState = file["state"].dump();
    m_pendingSlot = std::string(slot);
    return true;
}

bool SaveGames::exists(std::string_view slot) const
{
    std::error_code ec;
    return validSlotName(slot) && std::filesystem::is_regular_file(pathOf(slot), ec);
}

bool SaveGames::remove(std::string_view slot)
{
    if (!validSlotName(slot))
        return false;
    std::error_code ec;
    return std::filesystem::remove(pathOf(slot), ec);
}

std::optional<SaveInfo> SaveGames::info(std::string_view slot) const
{
    if (!validSlotName(slot))
        return std::nullopt;
    const json file = readSave(slot, nullptr);
    if (file.is_discarded())
        return std::nullopt;
    return infoOf(slot, file);
}

std::vector<SaveInfo> SaveGames::list() const
{
    namespace fs = std::filesystem;
    std::vector<SaveInfo> out;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(directory(), ec)) {
        const fs::path& path = entry.path();
        if (!entry.is_regular_file(ec) || path.extension() != SaveExtension)
            continue;
        const std::string slot = path.stem().string();
        if (std::optional<SaveInfo> slotInfo = info(slot))
            out.push_back(std::move(*slotInfo));
    }
    std::sort(out.begin(), out.end(), [](const SaveInfo& a, const SaveInfo& b) {
        return a.time != b.time ? a.time > b.time : a.slot < b.slot;
    });
    return out;
}

void SaveGames::cancelPendingLoad()
{
    m_pendingState.clear();
    m_pendingSlot.clear();
}

bool SaveGames::applyPendingLoad(std::string* error)
{
    if (m_pendingSlot.empty())
        return false;
    const std::string state = std::move(m_pendingState);
    const std::string slot = std::move(m_pendingSlot);
    cancelPendingLoad();

    std::string loadError;
    if (!loadScene(m_scene, m_components, state, &loadError)) {
        if (error)
            *error = "loading slot \"" + slot + "\": " + loadError;
        return false;
    }
    entt::registry& registry = m_scene.registry();
    if (EventBus* bus = registry.ctx().find<EventBus>())
        bus->clearQueue();
    if (PhysicsWorld* physics = registry.ctx().find<PhysicsWorld>())
        physics->reset();
    return true;
}
