#include "AssetCache.h"

#include "engine/assets/Environment.h"
#include "engine/assets/Image.h"
#include "engine/assets/Model.h"
#include "engine/assets/Primitives.h"
#include "engine/core/Paths.h"
#include "engine/ui/Font.h"

#include "engine/anim/AnimAsset.h"
#include "engine/anim/AnimGraph.h"
#include "engine/anim/AnimGraphPlayer.h"
#include "engine/assets/AssetTypes.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <vector>

bool pathIsUnder(const std::string& path, const std::string& folder)
{
    return path.starts_with(folder) &&
           (path.size() == folder.size() || path[folder.size()] == '/' || path[folder.size()] == '#');
}

std::string clipModelPath(const std::string& ref)
{
    return ref.substr(0, ref.find('#'));
}

std::string rebasePath(const std::string& path, const std::string& from, const std::string& to)
{
    return to + path.substr(from.size());
}

template<typename Map>
static void renameKeys(Map& map, const std::string& from, const std::string& to)
{
    std::vector<typename Map::node_type> moved;
    for (auto it = map.begin(); it != map.end();) {
        if (pathIsUnder(it->first, from))
            moved.push_back(map.extract(it++));
        else
            ++it;
    }
    for (auto& node : moved) {
        node.key() = rebasePath(node.key(), from, to);
        map.insert_or_assign(node.key(), std::move(node.mapped()));
    }
}

static float srgbToLinear(float c)
{
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

static glm::vec3 srgbToLinear(const glm::vec3& c)
{
    return {srgbToLinear(c.r), srgbToLinear(c.g), srgbToLinear(c.b)};
}

ModelId AssetCache::model(const std::string& path)
{
    if (const auto it = m_models.find(path); it != m_models.end())
        return it->second;

    ModelId id = InvalidModel;
    if (m_renderer) {
        const bool builtin = path.starts_with(BuiltinMeshPrefix);
        std::optional<ModelData> data =
            builtin ? makePrimitive(std::string_view(path).substr(BuiltinMeshPrefix.size()))
                    : loadModel(resourcePath(path));
        if (data && !data->meshes.empty())
            id = m_renderer->addModel(*data);
        if (data && (id != InvalidModel || data->meshes.empty())) {
            ModelInfo& info = m_modelInfo[path];
            info = ModelInfo{};
            for (const MeshData& mesh : data->meshes)
                info.meshes.push_back({mesh.name, mesh.vertices.size(), mesh.indices.size() / 3, mesh.material,
                                       mesh.skinned() && data->skeleton.has_value()});
            info.materials = data->materials;
            info.textures = data->textureSources;
            info.textures.resize(data->textures.size());
            for (const ClipData& clip : data->clips)
                info.clips.push_back({clip.name, clip.duration, clip.frameCount});
            info.joints = data->skeleton ? data->skeleton->jointCount() : 0;
        }
        // Animation-only files have no ModelId, but their clips play on skeletons with the same joint names
        const bool animated = id != InvalidModel ? m_renderer->modelSkinned(id) : data && data->meshes.empty();
        if (data && data->skeleton && animated) {
            Animation& animation = m_animations[path];
            animation.skeleton = std::make_shared<const SkeletonData>(std::move(*data->skeleton));
            for (ClipData& clip : data->clips)
                animation.clips.push_back(std::make_shared<const ClipData>(std::move(clip)));
        }
    }
    if (id == InvalidModel && !m_animations.contains(path))
        std::fprintf(stderr, "Failed to load model '%s'\n", path.c_str());
    m_models.emplace(path, id);
    if (id != InvalidModel && !path.starts_with(BuiltinMeshPrefix)) {
        m_modelMetas[path] = loadModelMeta(resourcePath(path));
        applyModelMeta(path);
    }
    return id;
}

const AssetCache::ModelInfo* AssetCache::modelInfo(const std::string& path)
{
    model(path);
    const auto it = m_modelInfo.find(path);
    return it == m_modelInfo.end() ? nullptr : &it->second;
}

const ModelMeta& AssetCache::modelMeta(const std::string& path)
{
    model(path);
    return m_modelMetas[path];
}

void AssetCache::applyModelMeta(const std::string& path)
{
    const auto model = m_models.find(path);
    const auto info = m_modelInfo.find(path);
    if (!m_renderer || model == m_models.end() || model->second == InvalidModel || info == m_modelInfo.end())
        return;
    const ModelMeta& meta = m_modelMetas[path];
    std::vector<MaterialId> materials(info->second.materials.size(), InvalidMaterial);
    for (std::size_t i = 0; i < materials.size(); ++i) {
        const std::string& ref = meta.materialFor(i, info->second.materials[i].name);
        if (!ref.empty())
            materials[i] = material(ref);
    }
    m_renderer->setModelMaterials(model->second, materials);
}

bool AssetCache::setModelMeta(const std::string& path, const ModelMeta& meta, bool save)
{
    model(path);
    m_modelMetas[path] = meta;
    applyModelMeta(path);
    return !save || saveModelMeta(resourcePath(path), meta);
}

std::shared_ptr<const SkeletonData> AssetCache::skeleton(const std::string& modelPath)
{
    model(modelPath);
    const auto it = m_animations.find(modelPath);
    return it == m_animations.end() ? nullptr : it->second.skeleton;
}

std::shared_ptr<const ClipData> AssetCache::clip(const std::string& ref)
{
    const std::size_t hash = ref.find('#');
    if (hash == std::string::npos) {
        if (assetKindOf(ref) != AssetKind::Animation)
            return nullptr;
        if (const auto it = m_animFiles.find(ref); it != m_animFiles.end())
            return it->second;
        std::shared_ptr<const ClipData> loaded;
        std::ifstream file(resourcePath(ref), std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        ClipData baked;
        std::string error;
        if (file && loadAnimText(text.str(), nullptr, &baked, std::filesystem::path(ref).stem().string(), &error))
            loaded = std::make_shared<const ClipData>(std::move(baked));
        else
            std::fprintf(stderr, "Failed to load clip '%s': %s\n", ref.c_str(), error.empty() ? "can't read it" : error.c_str());
        m_animFiles.emplace(ref, loaded);
        return loaded;
    }
    const std::string path = ref.substr(0, hash);
    model(path);
    const auto it = m_animations.find(path);
    if (it == m_animations.end())
        return nullptr;
    const std::string_view name = std::string_view(ref).substr(hash + 1);
    for (const auto& clip : it->second.clips) {
        if (clip->name == name)
            return clip;
    }
    return nullptr;
}

void AssetCache::setClip(const std::string& path, std::shared_ptr<const ClipData> clip)
{
    if (clip)
        m_animFiles[path] = std::move(clip);
    else
        m_animFiles.erase(path);
    animChanged();
}

void AssetCache::animChanged()
{
    ++m_clipVersion;
    m_compiled.clear();
    m_bindings.clear();
}

std::shared_ptr<const ClipBinding> AssetCache::clipBinding(const std::shared_ptr<const ClipData>& clip,
                                                           const std::shared_ptr<const SkeletonData>& skeleton)
{
    if (!clip || !skeleton)
        return nullptr;
    const auto key = std::make_pair(static_cast<const void*>(clip.get()), static_cast<const void*>(skeleton.get()));
    if (const auto it = m_bindings.find(key); it != m_bindings.end())
        return it->second;
    // Holds the clip and skeleton, so neither address is reused while the entry exists
    struct Held : ClipBinding
    {
        std::shared_ptr<const ClipData> clip;
        std::shared_ptr<const SkeletonData> skeleton;
    };
    auto held = std::make_shared<Held>();
    static_cast<ClipBinding&>(*held) = makeClipBinding(*clip, *skeleton);
    held->clip = clip;
    held->skeleton = skeleton;
    std::shared_ptr<const ClipBinding> binding = std::move(held);
    m_bindings.emplace(key, binding);
    return binding;
}

std::shared_ptr<const AnimGraph> AssetCache::animGraph(const std::string& path)
{
    if (const auto it = m_graphs.find(path); it != m_graphs.end())
        return it->second;
    std::shared_ptr<const AnimGraph> loaded;
    std::ifstream file(resourcePath(path), std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    std::string error;
    std::optional<AnimGraph> graph = file ? loadAnimGraphText(text.str(), &error) : std::nullopt;
    if (graph)
        loaded = std::make_shared<const AnimGraph>(std::move(*graph));
    else
        std::fprintf(stderr, "Failed to load animator controller '%s': %s\n", path.c_str(),
                     error.empty() ? "can't read it" : error.c_str());
    m_graphs.emplace(path, loaded);
    return loaded;
}

std::shared_ptr<const CompiledAnimGraph> AssetCache::compiledAnimGraph(const std::string& path,
                                                                       const std::shared_ptr<const SkeletonData>& skeleton)
{
    std::shared_ptr<const AnimGraph> graph = animGraph(path);
    if (!graph || !skeleton)
        return nullptr;
    const auto key = std::make_pair(static_cast<const void*>(graph.get()), static_cast<const void*>(skeleton.get()));
    if (const auto it = m_compiled.find(key); it != m_compiled.end())
        return it->second;
    std::shared_ptr<const CompiledAnimGraph> compiled = compileAnimGraph(
        graph, skeleton, [this](const std::string& ref) { return clip(ref); },
        [this, &skeleton](const std::shared_ptr<const ClipData>& c) { return clipBinding(c, skeleton); });
    m_compiled.emplace(key, compiled);
    return compiled;
}

void AssetCache::setAnimGraph(const std::string& path, std::shared_ptr<const AnimGraph> graph)
{
    if (graph)
        m_graphs[path] = std::move(graph);
    else
        m_graphs.erase(path);
    animChanged();
}

std::vector<std::string> AssetCache::clipRefs(const std::string& modelPath)
{
    std::vector<std::string> refs;
    model(modelPath);
    if (const auto it = m_animations.find(modelPath); it != m_animations.end()) {
        for (const auto& clip : it->second.clips)
            refs.push_back(modelPath + "#" + clip->name);
    }
    return refs;
}

GLuint AssetCache::texture(const std::string& path)
{
    if (const auto it = m_textures.find(path); it != m_textures.end())
        return it->second;
    GLuint layer = 0;
    if (m_renderer) {
        if (const std::optional<ImageData> image = loadImage(resourcePath(path)))
            layer = m_renderer->addTexture(*image);
    }
    m_textures.emplace(path, layer);
    return layer;
}

Material AssetCache::toRenderer(const MaterialAsset& asset)
{
    Material m;
    m.baseColor = glm::vec4(srgbToLinear(glm::vec3(asset.baseColor)), asset.baseColor.a);
    m.emission = srgbToLinear(asset.emission) * asset.emissionIntensity;
    m.tiling = asset.tiling;
    m.offset = asset.offset;
    m.metallic = asset.metallic;
    m.smoothness = asset.smoothness;
    m.textureLayer = asset.baseMap.empty() ? 0 : texture(asset.baseMap);
    m.transparent = asset.surface == SurfaceType::Transparent;
    m.preserveSpecular = asset.preserveSpecular;
    return m;
}

const MaterialAsset* AssetCache::materialAsset(const std::string& path)
{
    if (const auto it = m_materials.find(path); it != m_materials.end())
        return it->second.id == InvalidMaterial ? nullptr : &it->second.asset;

    MaterialEntry entry;
    std::string error;
    if (std::optional<MaterialAsset> asset = loadMaterialFile(resourcePath(path), &error); asset && m_renderer) {
        entry.asset = std::move(*asset);
        entry.id = m_renderer->addMaterial(toRenderer(entry.asset));
    } else {
        std::fprintf(stderr, "Failed to load material '%s': %s\n", path.c_str(), error.c_str());
    }
    const auto it = m_materials.emplace(path, std::move(entry)).first;
    return it->second.id == InvalidMaterial ? nullptr : &it->second.asset;
}

MaterialId AssetCache::material(const std::string& path)
{
    if (const auto it = m_materials.find(path); it != m_materials.end())
        return it->second.id;
    materialAsset(path);
    return m_materials.at(path).id;
}

void AssetCache::setMaterialAsset(const std::string& path, const MaterialAsset& asset)
{
    if (!m_renderer)
        return;
    MaterialEntry& entry = m_materials[path];
    entry.asset = asset;
    if (entry.id == InvalidMaterial)
        entry.id = m_renderer->addMaterial(toRenderer(asset));
    else
        m_renderer->setMaterial(entry.id, toRenderer(asset));
}

static std::filesystem::file_time_type fileTime(const std::string& file)
{
    std::error_code ec;
    return std::filesystem::last_write_time(file, ec);
}

static void applyFilter(TextureId id, SpriteFilter filter)
{
    glBindTexture(GL_TEXTURE_2D, id);
    const bool point = filter == SpriteFilter::Point;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, point ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, point ? GL_NEAREST : GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
}

bool AssetCache::loadTexture2D(const std::string& path, Texture2D& entry)
{
    const std::string file = resourcePath(path);
    entry.imageTime = fileTime(file);
    entry.metaTime = fileTime(spriteMetaPath(file));
    const std::optional<ImageData> image = loadImage(file);
    if (!image)
        return false;
    if (entry.id == InvalidTexture)
        glGenTextures(1, &entry.id);
    glBindTexture(GL_TEXTURE_2D, entry.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, image->width, image->height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 image->rgba.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    entry.info.width = image->width;
    entry.info.height = image->height;
    entry.info.meta = loadSpriteMeta(file);
    applyFilter(entry.id, entry.info.meta.filter);
    return true;
}

bool AssetCache::loadEnvironment(const std::string& path, EnvironmentEntry& entry)
{
    const std::string file = resourcePath(path);
    entry.imageTime = fileTime(file);
    const std::optional<HdrImageData> image = loadImageHdr(file);
    if (!image)
        return false;
    const CubemapData cube = isCubemapStrip(image->width, image->height) ? cubemapFromStrip(*image)
                                                                         : cubemapFromPanorama(*image);
    if (cube.size == 0)
        return false;
    Environment& env = entry.environment;
    if (env.cubemap == 0)
        glGenTextures(1, &env.cubemap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, env.cubemap);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (int face = 0; face < 6; ++face)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGB16F, cube.size, cube.size, 0, GL_RGB, GL_FLOAT,
                     cube.faces[static_cast<std::size_t>(face)].data());
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (const GLenum wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
        glTexParameteri(GL_TEXTURE_CUBE_MAP, wrap, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    env.skyAmbient = cube.skyAverage;
    env.groundAmbient = cube.groundAverage;
    env.version = ++m_environmentVersion;
    return true;
}

void AssetCache::reloadEnvironment(const std::string& path)
{
    if (const auto it = m_environments.find(path); it != m_environments.end())
        loadEnvironment(path, it->second);
}

const AssetCache::Environment& AssetCache::environment(const std::string& path)
{
    if (const auto it = m_environments.find(path); it != m_environments.end())
        return it->second.environment;
    EnvironmentEntry& entry = m_environments[path];
    loadEnvironment(path, entry);
    return entry.environment;
}

TextureId AssetCache::texture2D(const std::string& path)
{
    if (const auto it = m_textures2D.find(path); it != m_textures2D.end())
        return it->second.id;
    Texture2D& entry = m_textures2D[path];
    if (loadTexture2D(path, entry))
        m_spriteInfo[entry.id] = &entry.info;
    return entry.id;
}

const AssetCache::SpriteInfo* AssetCache::spriteInfo(TextureId id) const
{
    const auto it = m_spriteInfo.find(id);
    return it == m_spriteInfo.end() ? nullptr : it->second;
}

SpriteMeta AssetCache::spriteMeta(const std::string& path)
{
    const SpriteInfo* info = spriteInfo(texture2D(path));
    return info ? info->meta : loadSpriteMeta(resourcePath(path));
}

void AssetCache::setSpriteMeta(const std::string& path, const SpriteMeta& meta, bool save)
{
    const std::string file = resourcePath(path);
    if (save)
        saveSpriteMeta(file, meta);
    const auto it = m_textures2D.find(path);
    if (it == m_textures2D.end() || it->second.id == InvalidTexture)
        return;
    it->second.info.meta = meta;
    it->second.metaTime = fileTime(spriteMetaPath(file));
    applyFilter(it->second.id, meta.filter);
}

void AssetCache::pollTextureChanges()
{
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastTexturePoll < std::chrono::milliseconds(500))
        return;
    m_lastTexturePoll = now;
    for (auto& [path, entry] : m_textures2D) {
        const std::string file = resourcePath(path);
        if (fileTime(file) == entry.imageTime && fileTime(spriteMetaPath(file)) == entry.metaTime)
            continue;
        const TextureId before = entry.id;
        if (loadTexture2D(path, entry) && before == InvalidTexture)
            m_spriteInfo[entry.id] = &entry.info;
    }
    for (auto& [path, entry] : m_environments) {
        if (fileTime(resourcePath(path)) != entry.imageTime)
            loadEnvironment(path, entry);
    }
}

AssetCache::AssetCache() = default;
AssetCache::~AssetCache() = default;

Font* AssetCache::font(const std::string& path)
{
    const std::string& ref = path.empty() ? std::string(DefaultFont) : path;
    if (const auto it = m_fonts.find(ref); it != m_fonts.end())
        return it->second.get();
    std::unique_ptr<Font> font = Font::load(resourcePath(ref));
    if (!font)
        std::fprintf(stderr, "Can't load font %s\n", ref.c_str());
    return (m_fonts[ref] = std::move(font)).get();
}

void AssetCache::releaseTextures()
{
    m_fonts.clear();
    for (auto& [path, entry] : m_textures2D)
        glDeleteTextures(1, &entry.id);
    m_textures2D.clear();
    m_spriteInfo.clear();
    for (auto& [path, entry] : m_environments)
        glDeleteTextures(1, &entry.environment.cubemap);
    m_environments.clear();
}

void AssetCache::rename(const std::string& from, const std::string& to)
{
    renameKeys(m_textures2D, from, to);  // moves the values, so the info pointers follow
    m_spriteInfo.clear();
    for (const auto& [path, entry] : m_textures2D) {
        if (entry.id != InvalidTexture)
            m_spriteInfo[entry.id] = &entry.info;
    }
    renameKeys(m_environments, from, to);
    renameKeys(m_models, from, to);
    renameKeys(m_modelInfo, from, to);
    renameKeys(m_modelMetas, from, to);
    for (auto& [path, meta] : m_modelMetas) {
        for (ModelMeta::Remap& remap : meta.materials) {
            if (pathIsUnder(remap.material, from))
                remap.material = rebasePath(remap.material, from, to);
        }
    }
    renameKeys(m_animations, from, to);
    renameKeys(m_animFiles, from, to);
    // Graphs name their clips: reloaded from their files, whose references the editor rewrites
    m_graphs.clear();
    animChanged();
    renameKeys(m_textures, from, to);
    renameKeys(m_materials, from, to);
    for (auto& [path, entry] : m_materials) {
        if (pathIsUnder(entry.asset.baseMap, from))
            entry.asset.baseMap = rebasePath(entry.asset.baseMap, from, to);
    }
}

bool AssetCache::modelBounds(ModelId model, glm::vec3& min, glm::vec3& max) const
{
    if (!m_renderer || model == InvalidModel)
        return false;
    const Renderer::Bounds bounds = m_renderer->modelBounds(model);
    min = bounds.min;
    max = bounds.max;
    return glm::any(glm::greaterThan(max, min));
}
