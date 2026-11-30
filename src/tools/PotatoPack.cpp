// Packages a game: copies the player executable and writes data.pak next to it.
//   PotatoPack --engine <dir> --project <dir> --out <dir> [--exe <file>] [--name <name>]
//              [--max-texture-size <px>] [--verbose]
// potato_add_game() runs it for the <game>_package target; see docs/Building.md.
#include "PackBuilder.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static void usage()
{
    std::fprintf(stderr,
                 "usage: PotatoPack --engine <dir> --project <dir> --out <dir> [--exe <file>] [--name <name>]\n"
                 "                  [--max-texture-size <px>] [--verbose]\n");
}

int main(int argc, char** argv)
{
    packbuild::Options options;
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const bool hasValue = i + 1 < argc;
        if (arg == "--engine" && hasValue)
            options.engineDir = argv[++i];
        else if (arg == "--project" && hasValue)
            options.projectDir = argv[++i];
        else if (arg == "--out" && hasValue)
            options.outDir = argv[++i];
        else if (arg == "--exe" && hasValue)
            options.executable = argv[++i];
        else if (arg == "--name" && hasValue)
            options.name = argv[++i];
        else if (arg == "--max-texture-size" && hasValue)
            options.maxTextureSize = std::atoi(argv[++i]);
        else if (arg == "--verbose")
            verbose = true;
        else {
            usage();
            return EXIT_FAILURE;
        }
    }
    if (options.engineDir.empty() || options.projectDir.empty() || options.outDir.empty()) {
        usage();
        return EXIT_FAILURE;
    }
    options.log = [verbose](const std::string& line) {
        if (verbose || line.find("skip ") == std::string::npos)
            std::printf("%s\n", line.c_str());
    };

    std::printf("Packaging into %s\n", options.outDir.c_str());
    packbuild::Report report;
    std::string error;
    if (!packbuild::build(options, report, &error)) {
        std::fprintf(stderr, "PotatoPack: %s\n", error.c_str());
        return EXIT_FAILURE;
    }
    std::printf("Packed %zu files (%.1f MB); left out %zu editor-only files and %zu EditorOnly objects; "
                "resized %zu textures\n",
                report.files, static_cast<double>(report.bytes) / (1024.0 * 1024.0), report.excluded,
                report.strippedObjects, report.resizedTextures);
    return EXIT_SUCCESS;
}
