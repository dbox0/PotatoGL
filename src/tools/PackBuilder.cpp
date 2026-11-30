#include "PackBuilder.h"

#include "engine/assets/Image.h"
#include "engine/core/Pack.h"
#include "engine/core/Paths.h"

#include <nlohmann/json.hpp>
#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <set>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

namespace packbuild
{

namespace
{
constexpr const char* Marker = ".potato-package";  // marks a folder this tool may wipe

std::string lower(std::string_view s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string extensionOf(std::string_view key)
{
    const std::size_t slash = key.find_last_of('/');
    const std::size_t dot = key.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
        return {};
    return lower(key.substr(dot));
}

std::string folderOf(std::string_view key)
{
    const std::size_t slash = key.find_last_of('/');
    return slash == std::string_view::npos ? std::string() : std::string(key.substr(0, slash + 1));
}

bool isShader(const std::string& ext)
{
    return ext == ".vert" || ext == ".frag" || ext == ".comp" || ext == ".geom" || ext == ".glsl" ||
           ext == ".tesc" || ext == ".tese";
}

bool isImage(const std::string& ext)
{
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
}

bool isJsonAsset(const std::string& ext)
{
    return ext == ".json" || ext == ".mat" || ext == ".anim" || ext == ".animgraph" || ext == ".inputactions" ||
           ext == ".meta" || ext == ".gltf";
}

bool fail(std::string* error, std::string message)
{
    if (error)
        *error = std::move(message);
    return false;
}

// Every file under root/sub, keyed "sub/relative/path"
void gather(const std::string& root, const std::string& sub, std::map<std::string, std::string>& files)
{
    std::error_code ec;
    const fs::path base = fs::path(root) / sub;
    if (!fs::is_directory(base, ec))
        return;
    for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        const std::string key = sub + "/" + fs::relative(it->path(), base, ec).generic_string();
        files[key] = it->path().string();
    }
}

std::string uncommented(std::string_view source)
{
    std::string out;
    out.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '/' && i + 1 < source.size() && source[i + 1] == '/') {
            while (i < source.size() && source[i] != '\n')
                ++i;
            if (i < source.size())
                out += '\n';
        } else if (source[i] == '/' && i + 1 < source.size() && source[i + 1] == '*') {
            const std::size_t end = source.find("*/", i + 2);
            const std::string_view block = source.substr(i, end == std::string_view::npos ? std::string_view::npos : end + 2 - i);
            out.append(static_cast<std::size_t>(std::count(block.begin(), block.end(), '\n')), '\n');  // keeps line numbers
            if (end == std::string_view::npos)
                break;
            i = end + 1;
        } else {
            out += source[i];
        }
    }
    // Trailing spaces go; empty lines stay, so error line numbers still match the source
    std::string trimmed;
    trimmed.reserve(out.size());
    std::istringstream in(out);
    std::string line;
    while (std::getline(in, line)) {
        line.erase(line.find_last_not_of(" \t\r") + 1);
        trimmed += line;
        trimmed += '\n';
    }
    return trimmed;
}

bool expand(const std::string& key, std::string& source,
            const std::function<bool(const std::string&, std::string&)>& readKey, std::string* error, int depth)
{
    std::string out;
    std::istringstream in(source);
    std::string line;
    int number = 0;
    while (std::getline(in, line)) {
        ++number;
        const std::size_t hash = line.find_first_not_of(" \t");
        if (hash == std::string::npos || line.compare(hash, 8, "#include") != 0) {
            out += line;
            out += '\n';
            continue;
        }
        const std::size_t open = line.find('"', hash);
        const std::size_t close = open == std::string::npos ? open : line.find('"', open + 1);
        if (close == std::string::npos || depth > 8)
            return fail(error, key + ": bad #include: " + line);
        const std::string included =
            fs::path(folderOf(key) + line.substr(open + 1, close - open - 1)).lexically_normal().generic_string();
        std::string text;
        if (!readKey(included, text))
            return fail(error, key + ": can't find included " + included);
        if (!expand(included, text, readKey, error, depth + 1))
            return false;
        out += "#line 1\n" + text + "\n#line " + std::to_string(number + 1) + "\n";
    }
    source = std::move(out);
    return true;
}

// Halves until both sides fit; false if the image is small enough or can't be decoded.
// out is re-encoded in the source's format (JPEG for .jpg/.jpeg, else PNG).
bool shrinkImage(const std::string& bytes, const std::string& ext, int maxSize, std::string& out)
{
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                                  static_cast<int>(bytes.size()), &w, &h, &channels, 4);
    if (!pixels)
        return false;
    if (w <= maxSize && h <= maxSize) {
        stbi_image_free(pixels);
        return false;
    }
    std::vector<unsigned char> image(pixels, pixels + static_cast<std::size_t>(w) * h * 4);
    stbi_image_free(pixels);
    while (w > maxSize || h > maxSize) {
        const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        std::vector<unsigned char> half(static_cast<std::size_t>(nw) * nh * 4);
        for (int y = 0; y < nh; ++y) {
            for (int x = 0; x < nw; ++x) {
                const int x0 = std::min(x * 2, w - 1), x1 = std::min(x * 2 + 1, w - 1);
                const int y0 = std::min(y * 2, h - 1), y1 = std::min(y * 2 + 1, h - 1);
                for (int c = 0; c < 4; ++c) {
                    const auto at = [&](int px, int py) { return image[(static_cast<std::size_t>(py) * w + px) * 4 + c]; };
                    half[(static_cast<std::size_t>(y) * nw + x) * 4 + c] =
                        static_cast<unsigned char>((at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1) + 2) / 4);
                }
            }
        }
        image = std::move(half);
        w = nw;
        h = nh;
    }
    out.clear();
    const auto append = [](void* context, void* data, int size) {
        static_cast<std::string*>(context)->append(static_cast<const char*>(data), static_cast<std::size_t>(size));
    };
    const bool jpeg = ext == ".jpg" || ext == ".jpeg";
    const int ok = jpeg ? stbi_write_jpg_to_func(append, &out, w, h, 4, image.data(), 90)
                        : stbi_write_png_to_func(append, &out, w, h, 4, image.data(), w * 4);
    return ok != 0;
}

void collectStrings(const json& j, std::vector<std::string>& out)
{
    if (j.is_string())
        out.push_back(j.get<std::string>());
    else if (j.is_structured())
        for (const json& child : j)
            collectStrings(child, out);
}
}  // namespace

std::string excludedReason(std::string_view key)
{
    const std::string ext = extensionOf(key);
    if (ext == ".cpp" || ext == ".cc" || ext == ".c" || ext == ".h" || ext == ".hpp" || ext == ".inl")
        return "script source";
    if (ext == ".tmp" || ext == ".bak" || ext == ".blend" || ext == ".blend1" || ext == ".psd" || ext == ".kra" ||
        ext == ".xcf")
        return "editor or work file";
    std::size_t start = 0;
    while (start <= key.size()) {
        const std::size_t slash = key.find('/', start);
        const std::string_view part = key.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (part.starts_with('.'))
            return "hidden file";
        if (slash != std::string_view::npos && part == "Editor")
            return "Editor folder";
        if (slash == std::string_view::npos) {
            if (part == "imgui.ini" || part == "Thumbs.db" || part == "desktop.ini")
                return "editor or OS file";
            break;
        }
        start = slash + 1;
    }
    return {};
}

std::string stripScene(std::string_view text, std::size_t* removed)
{
    if (removed)
        *removed = 0;
    json doc = json::parse(text, nullptr, false);
    if (!doc.is_object() || !doc.contains("entities") || !doc["entities"].is_array())
        return std::string(text);
    const auto idOf = [](const json& e) -> std::string {
        for (const char* key : {"uuid", "id"}) {
            if (const auto it = e.find(key); it != e.end())
                return it->dump();
        }
        return {};
    };
    // Parents come first in the file, so one pass catches every descendant
    std::unordered_set<std::string> dropped;
    json kept = json::array();
    for (json& e : doc["entities"]) {
        bool drop = false;
        if (const auto parent = e.find("parent"); parent != e.end())
            drop = dropped.contains(parent->dump());
        if (!drop) {
            const json* tag = nullptr;
            if (const auto components = e.find("components"); components != e.end() && components->is_object())
                if (const auto t = components->find("Tag"); t != components->end() && t->is_object())
                    if (const auto v = t->find("value"); v != t->end())
                        tag = &*v;
            drop = tag && tag->is_string() && tag->get<std::string>() == "EditorOnly";
        }
        if (drop) {
            dropped.insert(idOf(e));
            if (removed)
                ++*removed;
        } else {
            kept.push_back(std::move(e));
        }
    }
    doc["entities"] = std::move(kept);
    return doc.dump();
}

std::string minifyJson(std::string_view text)
{
    const json doc = json::parse(text, nullptr, false);
    return doc.is_discarded() ? std::string(text) : doc.dump();
}

bool flattenShader(std::string_view key, std::string& source,
                   const std::function<bool(const std::string& key, std::string& out)>& readKey, std::string* error)
{
    if (!expand(std::string(key), source, readKey, error, 0))
        return false;
    source = uncommented(source);
    return true;
}

std::vector<std::string> referencedImages(std::string_view key, std::string_view text,
                                          const std::map<std::string, std::string>& files)
{
    std::vector<std::string> out;
    const json doc = json::parse(text, nullptr, false);
    if (doc.is_discarded())
        return out;
    std::vector<std::string> strings;
    if (extensionOf(key) == ".gltf") {
        // Image uris are relative to the .gltf
        if (const auto images = doc.find("images"); images != doc.end() && images->is_array())
            for (const json& image : *images)
                if (const auto uri = image.find("uri"); uri != image.end() && uri->is_string())
                    strings.push_back(fs::path(folderOf(key) + uri->get<std::string>()).lexically_normal().generic_string());
    } else {
        collectStrings(doc, strings);  // materials name project paths: "assets/Textures/Wood.png"
    }
    for (const std::string& s : strings)
        if (isImage(extensionOf(s)) && files.contains(s))
            out.push_back(s);
    return out;
}

bool build(const Options& options, Report& report, std::string* error)
{
    report = {};
    const auto log = [&](const std::string& line) {
        if (options.log)
            options.log(line);
    };
    std::error_code ec;
    if (options.outDir.empty())
        return fail(error, "no output folder");

    // Engine first, so the project's files of the same name replace the built-ins
    std::map<std::string, std::string> all;
    gather(options.engineDir, "shaders", all);
    gather(options.engineDir, "assets", all);
    gather(options.projectDir, "assets", all);
    if (all.empty())
        return fail(error, "found no shaders/ or assets/ under " + options.engineDir + " and " + options.projectDir);

    std::map<std::string, std::string> files;
    for (const auto& [key, path] : all) {
        if (const std::string reason = excludedReason(key); !reason.empty()) {
            ++report.excluded;
            log("  skip " + key + " (" + reason + ")");
        } else {
            files.emplace(key, path);
        }
    }
    const auto readKey = [&](const std::string& key, std::string& out) {
        const auto it = files.find(key);
        return it != files.end() && readFile(it->second, out);
    };

    // Textures that materials and models use; sprites (they have a .meta) keep their size
    std::set<std::string> materialTextures;
    if (options.maxTextureSize > 0) {
        for (const auto& [key, path] : files) {
            const std::string ext = extensionOf(key);
            if (ext != ".mat" && ext != ".gltf")
                continue;
            std::string text;
            if (readFile(path, text))
                for (std::string& image : referencedImages(key, text, files))
                    if (!files.contains(image + ".meta"))
                        materialTextures.insert(std::move(image));
        }
    }

    // The folder: wiped only if this tool made it, or it's empty
    const fs::path out(options.outDir);
    if (fs::exists(out, ec)) {
        const bool ours = fs::exists(out / Marker, ec);
        if (!ours && !fs::is_empty(out, ec))
            return fail(error, options.outDir + " isn't empty and wasn't made by PotatoPack; pick another folder");
        fs::remove_all(out, ec);
    }
    fs::create_directories(out, ec);
    if (ec)
        return fail(error, "can't create " + options.outDir + ": " + ec.message());
    writeFileAtomic((out / Marker).string(), "Made by PotatoPack; rebuilding the package deletes this folder.\n");

    PackWriter pack;
    const std::string packPath = (out / "data.pak").string();
    if (!pack.open(packPath, error))
        return false;
    for (const auto& [key, path] : files) {
        std::string data;
        if (!readFile(path, data))
            return fail(error, "can't read " + path);
        const std::string ext = extensionOf(key);
        if (ext == ".scene" || ext == ".prefab") {
            std::size_t removed = 0;
            data = stripScene(data, &removed);
            report.strippedObjects += removed;
            if (removed > 0)
                log("  " + key + ": left out " + std::to_string(removed) + " EditorOnly objects");
        } else if (isJsonAsset(ext)) {
            data = minifyJson(data);
        } else if (isShader(ext)) {
            if (!flattenShader(key, data, readKey, error))
                return false;
        } else if (materialTextures.contains(key)) {
            std::string smaller;
            if (shrinkImage(data, ext, options.maxTextureSize, smaller)) {
                data = std::move(smaller);
                ++report.resizedTextures;
                log("  " + key + ": resized to fit " + std::to_string(options.maxTextureSize));
            }
        }
        if (!pack.add(key, data))
            return fail(error, "can't write " + packPath);
        ++report.files;
    }
    if (!pack.finish(error))
        return false;
    report.bytes = fs::file_size(packPath, ec);

    if (!options.executable.empty()) {
        const fs::path exe(options.executable);
        if (!fs::is_regular_file(exe, ec))
            return fail(error, "no executable at " + options.executable);
        const std::string name = options.name.empty() ? exe.stem().string() : options.name;
        const fs::path target = out / (name + exe.extension().string());
        fs::copy_file(exe, target, fs::copy_options::overwrite_existing, ec);
        if (ec)
            return fail(error, "can't copy " + options.executable + ": " + ec.message());
        log("  executable: " + target.filename().string());
    }
    return true;
}

}  // namespace packbuild
