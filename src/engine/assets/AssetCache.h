#pragma once

#include "engine/assets/Material.h"
#include "engine/assets/Model.h"
#include "engine/assets/ModelMeta.h"
#include "engine/assets/SpriteMeta.h"
#include "engine/render/Renderer.h"

#include <chrono>
#include <functional>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Loads each asset path once and hands out its renderer handle. Failures are cached too,
// so a bad path costs one attempt, not one per frame. Paths are resource-relative.
class Font;
struct AnimGraph;
struct ClipBinding;
struct CompiledAnimGraph;

class AssetCache
{
public:
    struct SpriteInfo
    {
        int width = 0;
        int height = 0;
        SpriteMeta meta;
    };

    // What a model file holds, kept after its data went to the renderer
    struct ModelInfo
    {
        struct Mesh
        {
            std::string name;
            std::size_t vertices = 0;
            std::size_t triangles = 0;
            int material = -1;  // index into materials; -1 = the renderer's default
            bool skinned = false;
        };
        struct Clip
        {
            std::string name;
            float duration = 0.0f;
            std::uint32_t frames = 0;
        };
        std::vector<Mesh> meshes;  // empty for an animation-only file
        std::vector<MaterialData> materials;
        std::vector<TextureSource> textures;  // MaterialData::texture indexes these
        std::vector<Clip> clips;
        std::size_t joints = 0;
    };

    // A skybox cubemap and the hemisphere ambient that matches it
    struct Environment
    {
        GLuint cubemap = 0;  // GL_TEXTURE_CUBE_MAP, RGB16F, mipmapped; 0 if it can't be loaded
        glm::vec3 skyAmbient{0.0f};
        glm::vec3 groundAmbient{0.0f};
        std::uint64_t version = 0;  // goes up whenever the cubemap's contents are reloaded
    };

private:
    struct Texture2D
    {
        TextureId id = InvalidTexture;  // InvalidTexture: failed to load
        std::filesystem::file_time_type imageTime;
        std::filesystem::file_time_type metaTime;
        SpriteInfo info;
    };

    struct EnvironmentEntry
    {
        Environment environment;
        std::filesystem::file_time_type imageTime;
    };

    struct MaterialEntry
    {
        MaterialId id = InvalidMaterial;
        MaterialAsset asset;
    };

    struct Animation
    {
        std::shared_ptr<const SkeletonData> skeleton;
        std::vector<std::shared_ptr<const ClipData>> clips;
    };

    Renderer* m_renderer = nullptr;
    std::unordered_map<std::string, ModelId> m_models;
    std::unordered_map<std::string, ModelInfo> m_modelInfo;  // models that loaded
    std::unordered_map<std::string, ModelMeta> m_modelMetas;
    void applyModelMeta(const std::string& path);
    std::unordered_map<std::string, Animation> m_animations;  // by model path; skinned models only
    std::unordered_map<std::string, std::shared_ptr<const ClipData>> m_animFiles;  // .anim; nullptr = failed
    std::uint64_t m_clipVersion = 1;
    std::uint64_t m_environmentVersion = 0;
    std::unordered_map<std::string, std::shared_ptr<const AnimGraph>> m_graphs;  // .animgraph; nullptr = failed
    // Per (graph, skeleton) and (clip, skeleton). The keys' objects are held by the values,
    // so their addresses can't be reused while an entry lives; cleared whenever clips or
    // graphs change.
    struct PairHash
    {
        std::size_t operator()(const std::pair<const void*, const void*>& p) const
        {
            return std::hash<const void*>()(p.first) * 31u ^ std::hash<const void*>()(p.second);
        }
    };
    std::unordered_map<std::pair<const void*, const void*>, std::shared_ptr<const CompiledAnimGraph>, PairHash> m_compiled;
    std::unordered_map<std::pair<const void*, const void*>, std::shared_ptr<const ClipBinding>, PairHash> m_bindings;
    void animChanged();
    std::unordered_map<std::string, GLuint> m_textures;
    std::unordered_map<std::string, MaterialEntry> m_materials;
    std::unordered_map<std::string, Texture2D> m_textures2D;
    std::unordered_map<TextureId, const SpriteInfo*> m_spriteInfo;  // into m_textures2D's nodes, which don't move
    std::chrono::steady_clock::time_point m_lastTexturePoll;
    std::unordered_map<std::string, std::unique_ptr<Font>> m_fonts;  // nullptr = failed
    std::unordered_map<std::string, EnvironmentEntry> m_environments;

    bool loadTexture2D(const std::string& path, Texture2D& entry);
    bool loadEnvironment(const std::string& path, EnvironmentEntry& entry);

    Material toRenderer(const MaterialAsset& asset);

public:
    void setRenderer(Renderer* renderer) { m_renderer = renderer; }

    // path is relative to the resource dir, or "builtin:<name>" (Primitives.h); InvalidModel if it can't be loaded
    ModelId model(const std::string& path);
    // The model's meshes, materials and clips, loading it first; nullptr if it can't be loaded.
    // An animation-only file (a skeleton and clips, no meshes) has info but no ModelId.
    const ModelInfo* modelInfo(const std::string& path);
    // Its .meta: which imported materials are replaced by .mat assets
    const ModelMeta& modelMeta(const std::string& path);
    // Applies right away to everything drawing the model; save also writes the .meta
    bool setModelMeta(const std::string& path, const ModelMeta& meta, bool save);

    // A loaded model's bounds in its own space; false if it isn't loaded or is empty
    bool modelBounds(ModelId model, glm::vec3& min, glm::vec3& max) const;
    // A skinned model's skeleton, loading the model first; nullptr if it has none
    std::shared_ptr<const SkeletonData> skeleton(const std::string& modelPath);
    // "model#clip" for a clip embedded in a model, or an .anim file's baked clip; nullptr if
    // there's no such clip
    std::shared_ptr<const ClipData> clip(const std::string& ref);
    // An .anim was written (or deleted: nullptr), so the next clip() returns this
    void setClip(const std::string& path, std::shared_ptr<const ClipData> clip);
    // Changes whenever setClip(), setAnimGraph() or a rename changes what clip() or animGraph()
    // return; Animators re-resolve then
    std::uint64_t animVersion() const { return m_clipVersion; }
    std::uint64_t clipVersion() const { return m_clipVersion; }
    // The clip's tracks bound to the skeleton, shared by everything playing it
    std::shared_ptr<const ClipBinding> clipBinding(const std::shared_ptr<const ClipData>& clip,
                                                   const std::shared_ptr<const SkeletonData>& skeleton);
    // An .animgraph; nullptr if it can't be loaded
    std::shared_ptr<const AnimGraph> animGraph(const std::string& path);
    // The graph compiled for one skeleton, shared by every Animator using both; nullptr if
    // the graph can't be loaded
    std::shared_ptr<const CompiledAnimGraph> compiledAnimGraph(const std::string& path,
                                                               const std::shared_ptr<const SkeletonData>& skeleton);
    // An .animgraph was edited (or deleted: nullptr), so the next animGraph() returns this
    void setAnimGraph(const std::string& path, std::shared_ptr<const AnimGraph> graph);
    // References to every clip embedded in the model
    std::vector<std::string> clipRefs(const std::string& modelPath);

    // Texture array layer; 0 (white) if it can't be loaded
    GLuint texture(const std::string& path);
    // A standalone GL_TEXTURE_2D: sRGB8_ALPHA8, mipmapped, clamped, filtered per its .meta.
    // InvalidTexture if it can't be loaded. Reloaded in place when the image or .meta changes.
    TextureId texture2D(const std::string& path);
    const SpriteInfo* spriteInfo(TextureId id) const;
    // Loads the texture first; the defaults if it can't be loaded
    SpriteMeta spriteMeta(const std::string& path);
    // Applies right away; save also writes the .meta
    void setSpriteMeta(const std::string& path, const SpriteMeta& meta, bool save);
    // An equirectangular panorama (.hdr, or an 8-bit image, linearized) converted to a cubemap,
    // or a 6:1 cubemap strip (baked reflection probes, engine/assets/Environment.h).
    // Reloaded in place when the image changes.
    const Environment& environment(const std::string& path);
    // Loads it again now, if it was loaded before (a file just written)
    void reloadEnvironment(const std::string& path);
    // .ttf / .otf; empty = DefaultFont. nullptr if it can't be loaded.
    Font* font(const std::string& path);
    static constexpr const char* DefaultFont = "assets/Fonts/NotoSans-Regular.ttf";

    void pollTextureChanges();  // cheap to call every frame, checks file times twice a second
    void releaseTextures();     // and fonts and environments; before the GL context is destroyed

    AssetCache();
    ~AssetCache();
    AssetCache(const AssetCache&) = delete;
    AssetCache& operator=(const AssetCache&) = delete;

    // A .mat file; InvalidMaterial if it can't be loaded
    MaterialId material(const std::string& path);

    // The material's current values, loading it first; nullptr if it can't be loaded
    const MaterialAsset* materialAsset(const std::string& path);
    // Applies new values to the renderer right away; saving the file is up to the caller
    void setMaterialAsset(const std::string& path, const MaterialAsset& asset);

    // A file or folder moved: what was loaded from (or under) from now lives at to, and
    // loaded materials' texture references follow it
    void rename(const std::string& from, const std::string& to);
};

// "assets/A" covers "assets/A" itself, "assets/A/b.png" and the clip "assets/A#Run", not "assets/AB"
bool pathIsUnder(const std::string& path, const std::string& folder);
// path with the leading from replaced by to; pathIsUnder(path, from) must hold
std::string rebasePath(const std::string& path, const std::string& from, const std::string& to);

// Clip references are "model#clip"; the model part of a ref without '#' is the ref itself
std::string clipModelPath(const std::string& ref);
