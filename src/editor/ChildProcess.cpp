#include "ChildProcess.h"

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <unistd.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace childprocess
{
int run(const std::vector<std::string>& args, const std::function<void(std::string_view)>& output)
{
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args)
        argv.push_back(arg.c_str());
    argv.push_back(nullptr);

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!process) {
        output(std::string("Can't start ") + (args.empty() ? "" : args[0]) + ": " + SDL_GetError() + "\n");
        return -1;
    }
    SDL_IOStream* out = SDL_GetProcessOutput(process);
    char buffer[4096];
    while (out) {
        const std::size_t n = SDL_ReadIO(out, buffer, sizeof(buffer));
        if (n == 0) {
            if (SDL_GetIOStatus(out) == SDL_IO_STATUS_NOT_READY) {
                SDL_Delay(10);
                continue;
            }
            break;  // EOF or error: the process closed its output
        }
        output(std::string_view(buffer, n));
    }
    int exitCode = -1;
    SDL_WaitProcess(process, true, &exitCode);
    SDL_DestroyProcess(process);
    return exitCode;
}

static std::string findExecutablePath()
{
#if defined(_WIN32)
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0)
            return {};
        if (n < path.size()) {
            path.resize(n);
            return fs::path(path).string();
        }
        path.resize(path.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0)
        return {};
    path.resize(std::char_traits<char>::length(path.c_str()));
    std::error_code ec;
    const fs::path canonical = fs::canonical(path, ec);
    return ec ? path : canonical.string();
#else
    std::error_code ec;
    const fs::path path = fs::read_symlink("/proc/self/exe", ec);
    return ec ? std::string() : path.string();
#endif
}

const std::string& executablePath()
{
    // Read once, early: on Linux /proc/self/exe reads "<path> (deleted)" once a build replaces the file
    static const std::string path = findExecutablePath();
    return path;
}

[[maybe_unused]] static fs::path oldExecutablePath()
{
    return fs::path(executablePath() + ".old");
}

bool relaunch(const std::vector<std::pair<std::string, std::string>>& env)
{
    const std::string& exe = executablePath();
    if (exe.empty()) {
        std::printf("Can't restart: unknown executable path\n");
        return false;
    }
    for (const auto& [name, value] : env)
        SDL_setenv_unsafe(name.c_str(), value.c_str(), 1);
    std::fflush(stdout);
    std::fflush(stderr);
#if defined(_WIN32)
    // No exec on Windows: start the new one detached, then this one exits
    const char* argv[] = {exe.c_str(), nullptr};
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!process) {
        std::printf("Can't restart %s: %s\n", exe.c_str(), SDL_GetError());
        return false;
    }
    SDL_DestroyProcess(process);
    std::exit(EXIT_SUCCESS);
#else
    // exec keeps the terminal, the pid and any IDE attached to the output
    char* const argv[] = {const_cast<char*>(exe.c_str()), nullptr};
    execv(exe.c_str(), argv);
    std::printf("Can't restart %s\n", exe.c_str());
    return false;
#endif
}

bool moveExecutableAside(std::string* error)
{
#if defined(_WIN32)
    const std::string& exe = executablePath();
    if (exe.empty())
        return true;
    std::error_code ec;
    fs::remove(oldExecutablePath(), ec);
    if (!MoveFileExW(fs::path(exe).c_str(), oldExecutablePath().c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (error)
            *error = "Can't move " + exe + " aside for the build (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
#else
    (void)error;
#endif
    return true;
}

void restoreExecutable()
{
#if defined(_WIN32)
    const std::string& exe = executablePath();
    std::error_code ec;
    if (!exe.empty() && !fs::exists(exe, ec) && fs::exists(oldExecutablePath(), ec))
        MoveFileExW(oldExecutablePath().c_str(), fs::path(exe).c_str(), 0);
#endif
}

void removeOldExecutable()
{
#if defined(_WIN32)
    if (executablePath().empty())
        return;
    std::error_code ec;
    fs::remove(oldExecutablePath(), ec);
#endif
}
}  // namespace childprocess
