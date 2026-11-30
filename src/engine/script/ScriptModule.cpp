#include "ScriptModule.h"

#include "engine/script/ScriptRegistry.h"

#include <SDL3/SDL.h>

#include <algorithm>
#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#endif
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

void ScriptModule::unload()
{
    if (!m_handle)
        return;
    m_registrations.clear();  // they point into its code and strings

    SDL_UnloadObject(m_handle);
    m_handle = nullptr;
    m_base = nullptr;
    std::error_code ec;
    fs::remove(m_copy, ec);
    m_copy.clear();
}

bool ScriptModule::load(std::string* error)
{
    unload();
    const auto fail = [&](std::string message) {
        if (error)
            *error = std::move(message);
        return false;
    };
    std::error_code ec;
    if (!fs::exists(m_path, ec))
        return fail("Script library " + m_path + " doesn't exist; build the game target first");

    const fs::path original(m_path);
    if (m_number == 1) {
        // Copies a crashed session left behind: <stem>.<n><ext>
        const std::string prefix = original.stem().string() + ".";
        for (const auto& entry : fs::directory_iterator(original.parent_path(), ec)) {
            const std::string stem = entry.path().stem().string();
            if (!stem.starts_with(prefix) || entry.path().extension() != original.extension())
                continue;
            const std::string middle = stem.substr(prefix.size());
            if (!middle.empty() &&
                std::all_of(middle.begin(), middle.end(), [](char c) { return c >= '0' && c <= '9'; })) {
                std::error_code removeError;
                fs::remove(entry.path(), removeError);
            }
        }
        ec.clear();
    }
    // A new name every load: dlopen() returns the already loaded image for a path it knows
    const fs::path copy = original.parent_path() /
                          (original.stem().string() + "." + std::to_string(m_number) + original.extension().string());
    fs::copy_file(original, copy, fs::copy_options::overwrite_existing, ec);
    if (ec)
        return fail("Can't copy " + m_path + ": " + ec.message());

    auto& registrations = scriptRegistrations();
    const std::size_t first = registrations.size();
    m_handle = SDL_LoadObject(copy.string().c_str());
    const auto begin = registrations.begin() + static_cast<std::ptrdiff_t>(first);
    if (m_handle)
        m_registrations.assign(begin, registrations.end());
    registrations.erase(begin, registrations.end());  // also when static init ran partway
    if (!m_handle) {
        fs::remove(copy, ec);
        return fail(std::string("Can't load the scripts: ") + SDL_GetError());
    }
    m_copy = copy.string();
#if defined(__linux__) || defined(__APPLE__)
    // Every script library has this (src/launcher/ScriptLibrary.cpp)
    if (SDL_FunctionPointer marker = SDL_LoadFunction(m_handle, "potatoScriptLibraryVersion")) {
        Dl_info info{};
        if (dladdr(reinterpret_cast<const void*>(marker), &info) != 0)
            m_base = info.dli_fbase;
    }
#endif
    return true;
}

bool ScriptModule::owns(const void* address) const
{
#if defined(__linux__) || defined(__APPLE__)
    Dl_info info{};
    return m_base && address && dladdr(address, &info) != 0 && info.dli_fbase == m_base;
#else
    (void)address;
    return false;
#endif
}
