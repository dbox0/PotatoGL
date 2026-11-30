#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace childprocess
{
// Runs args[0] with the rest as its arguments and waits for it. stdout and stderr go to
// output as they arrive, on the calling thread. Returns the exit code, -1 if it couldn't start
// (output gets the reason).
int run(const std::vector<std::string>& args, const std::function<void(std::string_view)>& output);

// This executable's absolute path, as it was when the process started: after a rebuild
// replaces the file, the path still names the new one. Empty if the OS won't say.
const std::string& executablePath();

// Replaces this process with a fresh start of executablePath(), with env set. Call it after
// everything is shut down. Only returns if that failed; the reason is printed.
bool relaunch(const std::vector<std::pair<std::string, std::string>>& env);

// Windows can't overwrite a running executable but can rename it: moves it aside so a build
// can write the new one. restoreExecutable() puts it back if the build made none.
// No-ops elsewhere.
bool moveExecutableAside(std::string* error);
void restoreExecutable();
// Deletes the copy moveExecutableAside() left behind by the previous run
void removeOldExecutable();
}  // namespace childprocess
