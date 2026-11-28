#include "Paths.h"

#include <SDL3/SDL_filesystem.h>

#include <filesystem>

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

static std::string& projectRoot()
{
    static std::string root = executableDir();
    return root;
}

void setProjectDir(std::string dir)
{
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
    std::error_code ec;
    if (std::filesystem::exists(path, ec))
        return path;
    std::string builtin = engineDir() + std::string(relative);
    return std::filesystem::exists(builtin, ec) ? builtin : path;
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
