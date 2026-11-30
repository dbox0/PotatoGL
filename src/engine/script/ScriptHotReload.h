#pragma once

#include "engine/script/ScriptModule.h"

#include <entt/entt.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class ComponentRegistry;
class Scene;
class ScriptRunner;

// Swaps the script library (ScriptModule) under a running editor, in Edit mode:
//   1. loads the new library next to the old one; if that fails nothing changes
//   2. saves every script component of the scene (its fields, as the scene file has them)
//   3. forgets the script types and discards their storage, in every registry given
//   4. rebuilds any other storage the old library's code created (its vtable would vanish
//      with it): registered components keep their values, other data is dropped
//   5. unloads the old library and registers the new types
//   6. adds the components back from what was saved; onCreate runs, as on a scene load
// Objects, selection, undo history and unsaved changes all stay. Fields that a script
// gained start at their defaults; fields it lost are dropped. A script type that vanished
// keeps its data here, so renaming it back (or fixing its registration) restores it.
class ScriptHotReload
{
public:
    struct Result
    {
        bool ok = false;
        std::string error;
        int scripts = 0;                  // script types now registered
        int restored = 0;                 // components put back
        std::vector<std::string> missing; // script types that had components but no longer exist
    };

private:
    Scene& m_scene;
    ComponentRegistry& m_components;
    ScriptRunner& m_scripts;
    std::string m_path;
    std::unique_ptr<ScriptModule> m_module;
    unsigned m_loads = 0;
    // Saved fields of scripts whose type is gone, by (object uuid, script id)
    std::map<std::pair<std::uint64_t, std::string>, std::string> m_orphans;

    // Creates, with the executable's code, the storage scripts use, so script code never
    // builds it (with LTO the executable's template vtables are private to it)
    void prepareStorage(entt::registry& registry) const;
    // Step 4 for one registry; scene: the registry's Scene, for saving values (or nullptr)
    void rebuildLibraryStorage(entt::registry& registry, Scene* scene, const ScriptModule& library) const;

public:
    // path: the script library the build writes; empty: no hot reload (scripts are linked in)
    ScriptHotReload(Scene& scene, ComponentRegistry& components, ScriptRunner& scripts, std::string path)
        : m_scene(scene), m_components(components), m_scripts(scripts), m_path(std::move(path))
    {
    }

    bool available() const { return !m_path.empty(); }
    const std::string& libraryPath() const { return m_path; }

    // The first load, before ScriptRunner::registerAll(); registers the library's scripts
    bool loadInitial(std::string* error);
    // Edit mode only. others: registries besides the scene's that may hold script
    // components or storage (an editor preview scene); they're emptied of scripts.
    Result reload(const std::vector<entt::registry*>& others = {});
};
