#include "Paths.h"

#include "engine/core/Pack.h"

#include <SDL3/SDL_filesystem.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

static std::string withSlash(std::string dir)
{
    if (!dir.empty() && dir.back() != '/' && dir.back() != '\\')
        dir += '/';
    return dir;
}

static const std::string& executableDir()
{
    static const std::string dir = [] {
        const char* path = SDL_GetBasePath();
        return path ? std::string(path) : std::string();
    }();
    return dir;
}

static PackReader& pack()
{
    static PackReader reader;
    return reader;
}

static std::string normalized(std::string path)
{
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}

// The pack key of a path under one of the roots, or of a relative path; empty otherwise
static std::string packKey(const std::string& path);

static std::string& projectRoot()
{
    static std::string root = executableDir();
    return root;
}

void setProjectDir(std::string dir)
{
    if (packMounted()) {
        projectRoot() = executableDir();
        return;
    }
    std::error_code ec;
    projectRoot() = !dir.empty() && std::filesystem::is_directory(dir, ec) ? withSlash(std::move(dir)) : executableDir();
}

const std::string& projectDir()
{
    return projectRoot();
}

const std::string& engineDir()
{
    static const std::string root = [] {
        if (packMounted())
            return executableDir();
#ifdef POTATO_ENGINE_DIR
        std::error_code ec;
        if (std::filesystem::is_directory(POTATO_ENGINE_DIR, ec))
            return withSlash(POTATO_ENGINE_DIR);
#endif
        return executableDir();
    }();
    return root;
}

std::string resourcePath(std::string_view relative)
{
    std::string path = projectRoot() + std::string(relative);
    if (engineDir() == projectRoot())
        return path;
    if (fileExists(path))
        return path;
    std::string builtin = engineDir() + std::string(relative);
    return fileExists(builtin) ? builtin : path;
}

std::string enginePath(std::string_view relative)
{
    return engineDir() + std::string(relative);
}

std::string directoryOf(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

static std::string& userDataRoot()
{
    static std::string root;
    return root;
}

void setUserDataDir(std::string dir)
{
    userDataRoot() = withSlash(std::move(dir));
}

const std::string& userDataDir()
{
    std::string& root = userDataRoot();
    if (root.empty()) {
        if (char* pref = SDL_GetPrefPath("Potato", "Potato")) {
            root = withSlash(pref);
            SDL_free(pref);
        } else {
            root = executableDir() + "userdata/";
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    return root;
}

bool writeFileAtomic(const std::string& path, std::string_view text, std::string* error)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target(path);
    if (target.has_parent_path())
        fs::create_directories(target.parent_path(), ec);
    const std::string temp = path + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error)
                *error = "can't write " + temp;
            return false;
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            if (error)
                *error = "can't write " + temp;
            fs::remove(temp, ec);
            return false;
        }
    }
    fs::rename(temp, target, ec);
    if (ec) {
        if (error)
            *error = "can't replace " + path + ": " + ec.message();
        fs::remove(temp, ec);
        return false;
    }
    return true;
}

bool mountPack(const std::string& path, std::string* error)
{
    return pack().open(path, error);
}

bool mountPackNextToExecutable(std::string* error)
{
    const std::string path = executableDir() + "data.pak";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        if (error)
            *error = "no " + path;
        return false;
    }
    return mountPack(path, error);
}

bool packMounted()
{
    return pack().isOpen();
}

static std::string packKey(const std::string& path)
{
    // "models/../textures/a.png" -> "textures/a.png", as the pack stores it
    std::string p = std::filesystem::path(normalized(path)).lexically_normal().generic_string();
    for (const std::string& root : {normalized(projectRoot()), normalized(engineDir())}) {
        if (!root.empty() && p.starts_with(root))
            return p.substr(root.size());
    }
    const bool absolute = p.starts_with('/') || (p.size() > 1 && p[1] == ':');
    if (absolute)
        return {};
    while (p.starts_with("./"))
        p.erase(0, 2);
    return p;
}

bool fileExists(const std::string& path)
{
    if (packMounted()) {
        if (const std::string key = packKey(path); !key.empty() && pack().contains(key))
            return true;
    }
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

bool readFile(const std::string& path, std::string& out)
{
    if (packMounted()) {
        if (const std::string key = packKey(path); !key.empty() && pack().read(key, out))
            return true;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}
