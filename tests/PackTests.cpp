// Headless checks of packaging: the .pak format, reading through a mounted pack, the
// PackBuilder steps and a whole build, plus the settings file format.
// Build with -DPOTATO_BUILD_TESTS=ON, run with ctest (or the PackTests executable).
#include "PackBuilder.h"

#include "engine/app/Settings.h"
#include "engine/assets/Image.h"
#include "engine/core/Pack.h"
#include "engine/core/Paths.h"

#include <cstdio>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            ++failures;                                                    \
            std::printf("FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);   \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
        }                                                                  \
    } while (0)

static void write(const fs::path& path, const std::string& text)
{
    CHECK(writeFileAtomic(path.string(), text), "write %s", path.string().c_str());
}

static void packFormat(const fs::path& dir)
{
    const std::string path = (dir / "test.pak").string();
    PackWriter writer;
    CHECK(writer.open(path), "open for writing");
    writer.add("assets/a.txt", "hello");
    writer.add("assets/empty", "");
    writer.add("shaders/b.vert", std::string("\0binary\0", 8));
    writer.add("assets/a.txt", "replaced");
    CHECK(writer.finish(), "finish");

    PackReader reader;
    std::string error;
    CHECK(reader.open(path, &error), "%s", error.c_str());
    std::string out;
    CHECK(reader.read("assets/a.txt", out) && out == "replaced", "last add wins: %s", out.c_str());
    CHECK(reader.read("assets/empty", out) && out.empty(), "empty file");
    CHECK(reader.read("shaders/b.vert", out) && out == std::string("\0binary\0", 8), "binary data");
    CHECK(!reader.read("nope", out), "missing key");
    CHECK(reader.files().size() == 3, "three files: %zu", reader.files().size());

    write(dir / "junk.pak", "not a pack at all");
    CHECK(!reader.open((dir / "junk.pak").string(), &error), "junk rejected");
}

static void steps()
{
    using namespace packbuild;
    CHECK(excludedReason("assets/Scripts/Bobber.cpp") == "script source", "scripts left out");
    CHECK(excludedReason("assets/Scripts/Bobber.h") == "script source", "headers left out");
    CHECK(!excludedReason("assets/Editor/Icon.png").empty(), "Editor folders left out");
    CHECK(excludedReason("assets/EditorStuff/Icon.png").empty(), "only folders named exactly Editor");
    CHECK(!excludedReason("assets/.git/config").empty(), "hidden folders left out");
    CHECK(excludedReason("assets/Models/Duck.glb").empty(), "models packed");
    CHECK(excludedReason("assets/Models/Duck.glb.meta").empty(), "metas packed (used at runtime)");

    const std::string scene = R"({ "version": 2, "entities": [
        { "uuid": "a", "components": { "Name": { "value": "Keep" } } },
        { "uuid": "b", "components": { "Tag": { "value": "EditorOnly" } } },
        { "uuid": "c", "parent": "b", "components": {} },
        { "uuid": "d", "parent": "c", "components": {} },
        { "uuid": "e", "parent": "a", "components": { "Tag": { "value": "Player" } } } ] })";
    std::size_t removed = 0;
    const std::string stripped = stripScene(scene, &removed);
    CHECK(removed == 3, "EditorOnly object and its descendants: %zu", removed);
    CHECK(stripped.find("\"Keep\"") != std::string::npos && stripped.find("\"Player\"") != std::string::npos,
          "the rest stays: %s", stripped.c_str());
    CHECK(stripped.find('\n') == std::string::npos, "minified");
    CHECK(stripScene("not json") == "not json", "non-scenes untouched");

    const std::map<std::string, std::string> shaders = {
        {"shaders/common/light.glsl", "// lighting\nfloat light() { return 1.0; } /* inline */\n"},
        {"shaders/mesh.frag", "#version 430\n#include \"common/light.glsl\"\nvoid main() {} // end\n"},
    };
    const auto read = [&](const std::string& key, std::string& out) {
        const auto it = shaders.find(key);
        if (it == shaders.end())
            return false;
        out = it->second;
        return true;
    };
    std::string source = shaders.at("shaders/mesh.frag");
    std::string error;
    CHECK(flattenShader("shaders/mesh.frag", source, read, &error), "%s", error.c_str());
    CHECK(source.find("#include") == std::string::npos && source.find("float light()") != std::string::npos,
          "include inlined: %s", source.c_str());
    CHECK(source.find("//") == std::string::npos && source.find("/*") == std::string::npos, "comments gone");
    std::string broken = "#include \"missing.glsl\"\n";
    CHECK(!flattenShader("shaders/x.frag", broken, read, &error), "missing include fails");

    const std::map<std::string, std::string> files = {
        {"assets/Textures/Wood.png", ""}, {"assets/Models/tex/Skin.png", ""}, {"assets/Sounds/a.wav", ""}};
    const auto mat = referencedImages("assets/Materials/Wood.mat", R"({"baseMap": "assets/Textures/Wood.png", "x": "assets/Sounds/a.wav"})", files);
    CHECK(mat.size() == 1 && mat[0] == "assets/Textures/Wood.png", "material texture found");
    const auto gltf = referencedImages("assets/Models/Robot.gltf", R"({"images": [{"uri": "tex/Skin.png"}]})", files);
    CHECK(gltf.size() == 1 && gltf[0] == "assets/Models/tex/Skin.png", "gltf uri resolved");
}

static void wholeBuild(const fs::path& dir)
{
    const fs::path engine = dir / "engine", project = dir / "project", out = dir / "out";
    write(engine / "shaders/common.glsl", "float k() { return 2.0; }\n");
    write(engine / "shaders/mesh.vert", "#version 430\n#include \"common.glsl\"\nvoid main() {}\n");
    write(engine / "assets/Fonts/Built.txt", "engine");
    write(engine / "assets/Override.txt", "engine");
    write(project / "assets/Override.txt", "project");
    write(project / "assets/Scripts/Player.cpp", "int x;");
    write(project / "assets/Scenes/Main.scene",
          R"({"version": 2, "entities": [{"uuid": "1", "components": {"Tag": {"value": "EditorOnly"}}}]})");
    write(project / "assets/Materials/Big.mat", R"({"baseMap": "assets/Textures/Big.png"})");
    ImageData big;
    big.width = 64;
    big.height = 32;
    big.rgba.assign(64 * 32 * 4, 200);
    fs::create_directories(project / "assets/Textures");
    CHECK(savePng((project / "assets/Textures/Big.png").string(), big), "write texture");
    CHECK(savePng((project / "assets/Textures/Sprite.png").string(), big), "write sprite");
    write(project / "assets/Textures/Sprite.png.meta", R"({"pixelsPerUnit": 100})");
    write(project / "assets/Materials/Sprite.mat", R"({"baseMap": "assets/Textures/Sprite.png"})");

    packbuild::Options options;
    options.engineDir = engine.string();
    options.projectDir = project.string();
    options.outDir = out.string();
    options.maxTextureSize = 16;
    packbuild::Report report;
    std::string error;
    CHECK(packbuild::build(options, report, &error), "%s", error.c_str());
    CHECK(report.excluded == 1 && report.strippedObjects == 1 && report.resizedTextures == 1,
          "excluded %zu stripped %zu resized %zu", report.excluded, report.strippedObjects, report.resizedTextures);

    PackReader pack;
    CHECK(pack.open((out / "data.pak").string(), &error), "%s", error.c_str());
    std::string text;
    CHECK(pack.read("assets/Override.txt", text) && text == "project", "project overrides the engine");
    CHECK(pack.read("assets/Fonts/Built.txt", text) && text == "engine", "built-ins packed");
    CHECK(!pack.contains("assets/Scripts/Player.cpp"), "script source left out");
    CHECK(pack.read("shaders/mesh.vert", text) && text.find("float k()") != std::string::npos, "shader flattened");
    if (pack.read("assets/Textures/Big.png", text)) {
        const std::optional<ImageData> image =
            loadImageFromMemory(reinterpret_cast<const unsigned char*>(text.data()), text.size());
        CHECK(image && image->width == 16 && image->height == 8, "material texture halved to fit 16");
    }
    if (pack.read("assets/Textures/Sprite.png", text)) {
        const std::optional<ImageData> image =
            loadImageFromMemory(reinterpret_cast<const unsigned char*>(text.data()), text.size());
        CHECK(image && image->width == 64, "sprites keep their size");
    }

    // Rebuilding wipes the folder; a foreign folder is refused
    CHECK(packbuild::build(options, report, &error), "rebuild: %s", error.c_str());
    write(dir / "foreign/keep.txt", "mine");
    options.outDir = (dir / "foreign").string();
    CHECK(!packbuild::build(options, report, &error), "won't wipe a folder it didn't make");
    CHECK(fs::exists(dir / "foreign/keep.txt"), "foreign file kept");

    // Reading through the mounted pack: keys under the project folder resolve into it
    CHECK(mountPack((out / "data.pak").string(), &error), "%s", error.c_str());
    CHECK(packMounted(), "mounted");
    std::string viaPack;
    CHECK(readFile(projectDir() + "assets/Override.txt", viaPack) && viaPack == "project", "read via the pack");
    CHECK(readFile("assets/Materials/../Override.txt", viaPack) && viaPack == "project", "dot segments resolved");
    CHECK(fileExists(projectDir() + "assets/Scenes/Main.scene"), "exists via the pack");
    CHECK(!fileExists(projectDir() + "assets/Scripts/Player.cpp"), "left-out file isn't there");
}

static void settingsFile()
{
    GameSettings s;
    s.windowMode = WindowMode::Fullscreen;
    s.width = 1920;
    s.height = 1080;
    s.refreshRate = 144.0f;
    s.vsync = VSync::Adaptive;
    s.maxFrameRate = 120;
    s.quality = QualityLevel::High;
    s.renderScale = 0.75f;
    s.musicVolume = 0.5f;
    const std::optional<GameSettings> back = loadGameSettings(saveGameSettings(s));
    CHECK(back && *back == s, "settings round trip");

    const std::optional<GameSettings> bad =
        loadGameSettings(R"({"quality": "Insane", "renderScale": 9, "masterVolume": -1, "width": 800})");
    CHECK(bad && bad->quality == QualityLevel::Medium, "unknown quality keeps the default");
    CHECK(bad && bad->renderScale == 1.0f && bad->masterVolume == 0.0f, "values clamped");
    CHECK(bad && bad->width == 0 && bad->height == 0, "width without height means the default size");
    CHECK(!loadGameSettings("[1, 2]"), "not an object");

    Settings headless;
    GameSettings changed;
    changed.quality = QualityLevel::Low;
    headless.apply(changed);
    CHECK(headless.current().quality == QualityLevel::Low, "headless apply records");
    CHECK(headless.resolutions().empty(), "no window, no resolutions");
}

int main()
{
    const fs::path dir = fs::temp_directory_path() / "PotatoPackTests";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);

    packFormat(dir);
    steps();
    settingsFile();
    wholeBuild(dir);  // last: mounts a pack for the rest of the process

    fs::remove_all(dir, ec);
    if (failures == 0)
        std::printf("PackTests: all passed\n");
    return failures == 0 ? 0 : 1;
}
