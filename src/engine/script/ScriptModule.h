#pragma once

#include "engine/script/ScriptRegistry.h"

#include <string>
#include <utility>
#include <vector>

struct SDL_SharedObject;

// The editor's scripts, built as a shared library (potato_add_game with hot reload) so they
// can be swapped while the editor runs. Loading runs the library's REGISTER_SCRIPT
// registrars, which append to scriptRegistrations(); the module moves those entries into
// registrations(), so two versions can be loaded at once while one replaces the other.
//
// Each load opens a fresh copy of the file (<path>.<n>.so next to it): the build can write
// the original while a copy is in use, and the loader never hands back a cached old image.
class ScriptModule
{
private:
    std::string m_path;      // what the build writes
    std::string m_copy;      // what's loaded
    SDL_SharedObject* m_handle = nullptr;
    const void* m_base = nullptr;  // where it's mapped
    std::vector<ScriptRegistration> m_registrations;
    unsigned m_number = 0;  // the copy's number

public:
    // number: picks the copy's name, distinct for every load in this session
    ScriptModule(std::string path, unsigned number) : m_path(std::move(path)), m_number(number) {}
    // Doesn't unload: at exit the scene's script components may still need the code
    ~ScriptModule() = default;
    ScriptModule(const ScriptModule&) = delete;
    ScriptModule& operator=(const ScriptModule&) = delete;

    const std::string& path() const { return m_path; }
    bool loaded() const { return m_handle != nullptr; }
    // address is in the library's code or data (e.g. the vtable of an object it built)
    bool owns(const void* address) const;
    // Its REGISTER_SCRIPT types, for ScriptRunner::registerAll()
    const std::vector<ScriptRegistration>& registrations() const { return m_registrations; }

    // Nothing may still use the old code: no ScriptRunner entries, no ComponentInfos, no
    // components of its types in any registry
    void unload();
    // Loads the file at path(). false (with error) leaves nothing loaded.
    bool load(std::string* error);
};
