#pragma once

#include "engine/assets/AssetTypes.h"
#include "engine/assets/Environment.h"
#include "engine/assets/Model.h"
#include "engine/gfx/DrawData.h"
#include "engine/gfx/GeometryBuffer.h"
#include "engine/gfx/GpuProfiler.h"
#include "engine/gfx/IndirectBuffer.h"
#include "engine/gfx/LightData.h"
#include "engine/gfx/MaterialData.h"
#include "engine/gfx/OutlineMask.h"
#include "engine/gfx/PickBuffer.h"
#include "engine/gfx/RenderTarget.h"
#include "engine/gfx/Shader.h"
#include "engine/gfx/ShadowMap.h"
#include "engine/gfx/SkinnedGeometry.h"
#include "engine/gfx/TextureArray.h"
#include "engine/render/LightClusters.h"
#include "engine/scene/Camera.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

using ModelId = std::uint32_t;
inline constexpr ModelId InvalidModel = UINT32_MAX;
// One skinned instance's joint palette and skinned vertices. The low 20 bits index the slot,
// the rest is its generation, so a stale id never reaches a slot that was reused.
using SkinId = std::uint32_t;
inline constexpr SkinId InvalidSkin = UINT32_MAX;

// Every mesh lives in one GeometryBuffer and every texture in one TextureArray,
// so the whole opaque scene is a single glMultiDrawElementsIndirect call with one
// instanced command per submesh. Skinned meshes are a second one: beginFrame() skins them
// all in one compute dispatch, and every pass draws the result.
// Submeshes with a transparent material are a separate bucket: drawn one by one after the
// opaque scene, back to front, blended, without writing depth or casting shadows.
class Renderer
{
public:
    // Starting capacities; all of them grow on demand except textureSize
    struct Config
    {
        GLsizeiptr vertices = 1 << 16;
        GLsizeiptr indices = 1 << 18;
        GLsizeiptr draws = 1024;
        GLsizei textureLayers = 8;
        GLsizei textureSize = 1024;
        int reflectionSize = 128;  // face size of the sky's and every probe's prefiltered cubemap
    };

    struct Stats
    {
        GLsizeiptr vertices, vertexCapacity;
        GLsizeiptr indices, indexCapacity;
        GLsizeiptr instances;
        GLsizeiptr visibleInstances;  // after frustum culling, last view rendered; -1: counted on the GPU
        // Last view rendered, lit pass. Commands: one per mesh with instances (all of them when
        // culled on the GPU), executed by at most two glMultiDrawElementsIndirect calls
        // (static, skinned). Transparent calls: one glDrawElementsBaseVertex per face side.
        GLsizeiptr commands, commandCapacity;
        int multiDrawCalls;
        std::size_t transparentCalls;
        GLsizei textureLayers, textureLayerCapacity, textureSize;
        std::size_t models;
        std::size_t materials;
        std::size_t lights;
        std::size_t clusterRefs;  // light references across all clusters, last view rendered
        std::size_t skins;
        std::size_t transparent;         // transparent submesh draws submitted
        std::size_t visibleTransparent;  // of them, in the last view rendered
        GLsizeiptr skinnedVertices;    // output vertices allocated to skins
        GLsizeiptr skinnedThisFrame;   // vertices the last beginFrame skinned
        std::size_t reflectionProbes;  // submitted, with a cubemap
        int reflectionLayers, reflectionLayerCapacity;  // cubemap array layers: the sky + one per probe cubemap
        int reflectionSize;
    };

    // Directional light only. The map covers a sphere around the first `distance` metres of the view.
    struct Bounds
    {
        glm::vec3 min{0.0f};
        glm::vec3 max{0.0f};
    };

    // Always exists: white, untextured; used by meshes imported without a material
    static constexpr MaterialId DefaultMaterial = 0;

    // A quad in the local XY plane of world, facing +Z
    struct SpriteDraw
    {
        TextureId texture = InvalidTexture;
        glm::mat4 world{1.0f};
        glm::vec2 size{1.0f};
        glm::vec4 uv{0.0f, 0.0f, 1.0f, 1.0f};  // at the top-left corner (xy) and the bottom-right (zw)
        glm::vec4 color{1.0f};                 // sRGB
        int sortOrder = 0;
        bool lit = false;
        bool receiveShadows = true;
        std::uint32_t entityId = PickBuffer::NoId;
    };

    enum class Culling
    {
        Off,
        Cpu,  // per-pass loop over instances, uploads compacted commands
        Gpu,  // cull.comp fills the commands' instance counts; no readback
    };

    // Sun shadows: cascaded shadow maps. Each cascade covers a slice of the view's first
    // `distance` metres with its own size x size map; near slices are short, so close-up
    // shadows get most of the texels.
    enum class ShadowFilter
    {
        Pcf3x3,  // 4 hardware-PCF taps
        Pcf5x5,  // 9 taps
        Pcf7x7,  // 16 taps
    };

    enum class ShadowQuality
    {
        Low,     // 2 cascades of 1024, 3x3 filter, 30 m
        Medium,  // 3 cascades of 1024, 3x3 filter, 50 m: the minimum target hardware (Intel HD 4600)
        High,    // 4 cascades of 2048, 5x5 filter, 80 m, blended
        Ultra,   // 4 cascades of 4096, 7x7 filter, 150 m, blended
    };

    static constexpr int MaxCascades = 4;

    struct ShadowSettings
    {
        bool enabled = true;
        int size = 1024;  // per cascade
        float distance = 50.0f;
        int cascades = 3;  // [1, MaxCascades]
        // Split distances: 0 = uniform, 1 = logarithmic (more resolution close to the camera)
        float splitLambda = 0.8f;
        // Fraction of each cascade's depth range, at its far end, faded into the next one; 0 = hard switch
        float cascadeBlend = 0.0f;
        ShadowFilter filter = ShadowFilter::Pcf3x3;
        bool showCascades = false;  // tints each cascade's pixels

        static ShadowSettings preset(ShadowQuality quality);
    };

    enum class Tonemapper
    {
        Aces,
        Reinhard,
        None,  // clamp only
    };

    // Applied by the final fullscreen pass
    struct PostProcessSettings
    {
        float exposure = 1.0f;
        Tonemapper tonemapper = Tonemapper::Aces;
        bool fxaa = true;
    };

    enum class SkyType
    {
        Procedural,  // shaders/skybox/procedural.frag
        Cubemap,     // shaders/skybox/cubemap.frag sampling cubemap
        Custom,      // shader
        Color,       // no sky drawn: cleared to color
    };

    // The background, drawn after the opaque scene wherever it left the far plane. Colors are
    // linear. Procedural, a missing cubemap or a custom shader that doesn't compile fall back
    // to the procedural sky.
    struct Skybox
    {
        SkyType type = SkyType::Color;
        GLuint cubemap = 0;  // GL_TEXTURE_CUBE_MAP, uSkybox at unit 0 for Cubemap and Custom
        std::string shader;  // Custom: fragment shader file (absolute); the contract is in procedural.frag
        glm::vec3 zenith{0.20f, 0.30f, 0.48f};
        glm::vec3 horizon{0.55f, 0.60f, 0.66f};
        glm::vec3 ground{0.10f, 0.09f, 0.08f};
        glm::vec3 color{0.01f, 0.01f, 0.014f};  // Color: the clear color
        glm::vec3 tint{1.0f};
        float intensity = 1.0f;
        float rotationDeg = 0.0f;  // about +Y
        float sunSize = 1.0f;      // procedural sun disk; 0 = none
        float time = 0.0f;         // seconds, for animated custom skies
        std::uint64_t cubemapVersion = 0;  // change it when the cubemap's contents change
        float reflectionIntensity = 1.0f;  // scales the sky's reflection on every surface
    };

    // A cubemap that stands in for the sky's reflection inside an axis-aligned world box,
    // fading out over blendDistance towards its faces. Where boxes overlap, higher importance
    // wins, then the smaller box.
    struct ReflectionProbe
    {
        GLuint cubemap = 0;         // GL_TEXTURE_CUBE_MAP, mipmapped, any size; 0 = ignored
        std::uint64_t version = 0;  // change it when the cubemap's contents change
        glm::vec3 position{0.0f};   // where it was captured: box projection's origin
        glm::vec3 boxMin{-5.0f};
        glm::vec3 boxMax{5.0f};
        float blendDistance = 1.0f;
        float intensity = 1.0f;
        int importance = 1;
        bool boxProjection = false;  // reflections line up with the box's walls (rooms)
    };

private:
    struct Submesh
    {
        MeshRange range;
        MaterialId material;
        int materialSlot = -1;  // the model's imported material it uses; -1 = DefaultMaterial
        bool bindPose = false;  // static copy of a skinned submesh, drawn by plain instances only
    };

    // World-space AABB of one instance
    struct WorldBox
    {
        glm::vec3 center;
        glm::vec3 extent;
    };

    // Matches the std430 struct in cull.comp
    struct CullItem
    {
        glm::vec3 center;
        GLuint command;  // static: index among non-empty groups; skinned: its own command
        glm::vec3 extent;
        GLuint flags;    // 1 = highlighted, 2 = skinned
    };
    static_assert(sizeof(CullItem) == 32);

    // One submesh of an instance with a transparent material
    struct TransparentDraw
    {
        MeshRange range;
        WorldBox box;
        DrawData draw;
        GLuint slot = 0;  // in m_draws, after the static and skinned slots; set by uploadDraws
        bool skinned = false;
    };

    // Matches ReflectionProbe in shaders/common/reflections.glsl
    struct GpuReflectionProbe
    {
        glm::vec4 boxMin;    // w: array layer
        glm::vec4 boxMax;    // w: blend distance
        glm::vec4 position;  // w: 1 = box projection
        glm::vec4 params;    // x: intensity
    };
    static_assert(sizeof(GpuReflectionProbe) == 64);

    // A probe cubemap's layer in the reflection array
    struct ProbeLayer
    {
        GLuint cubemap = 0;
        std::uint64_t version = 0;
        int layer = 0;
        bool filtered = false;  // the layer holds this version
        bool used = false;      // by a probe submitted for this frame
    };

    struct SkinnedSubmesh
    {
        GLuint firstIndex;
        GLuint indexCount;
        GLuint vertexOffset;  // into the model's skinned vertices
        MaterialId material;
        int materialSlot = -1;
    };

    struct Skin
    {
        ModelId model = InvalidModel;  // InvalidModel: free slot
        GLuint generation = 0;
        GLuint output = 0;     // first vertex of its output region
        GLuint jointBase = 0;  // first joint of its palette slice
        bool used = false;     // acquired since the last beginFrame
        bool dirty = false;    // palette written, needs skinning
    };

    GpuProfiler m_profiler;
    GeometryBuffer m_geometry;
    SkinnedGeometry m_skinned;
    IndirectBuffer m_indirect;
    IndirectBuffer m_highlightIndirect;  // highlighted instances only; they come first in each group
    IndirectBuffer m_skinnedIndirect;    // one command per skinned instance and submesh
    IndirectBuffer m_skinnedHighlightIndirect;
    TextureArray m_textures;
    Shader m_shader;
    Shader m_pickShader;
    Shader m_maskShader;
    Shader m_dilateShader;
    Shader m_outlineShader;
    Shader m_tonemapShader;
    Shader m_gridShader;
    Shader m_depthShader;
    Shader m_skinShader;
    Shader m_cullShader;
    Shader m_spriteShader;
    Shader m_spritePickShader;
    Shader m_skyProceduralShader;
    Shader m_skyCubemapShader;
    Shader m_prefilterShader;
    // Custom skybox shaders by file; kept when they fail to compile, so hot reload can fix them
    std::unordered_map<std::string, std::unique_ptr<Shader>> m_customSkyShaders;
    RenderTarget m_windowTarget;  // HDR scene for render(target = nullptr)
    ShadowMap m_shadowMap;
    LightClusters m_clusters;
    GLuint m_emptyVao = 0;  // the fullscreen triangle has no attributes, but core needs a VAO
    GLuint m_drawSsbo = 0;
    GLsizeiptr m_drawSsboCapacity = 0;
    GLuint m_lightSsbo = 0;
    GLuint m_clusterSsbo = 0;
    GLuint m_clusterLightSsbo = 0;
    GLuint m_materialSsbo = 0;
    GLsizeiptr m_materialSsboBytes = 64 * sizeof(GpuMaterial);
    GLsizeiptr m_lightSsboBytes = 64 * sizeof(LightData);
    GLsizeiptr m_clusterSsboBytes = LightClusters::Count * sizeof(LightClusters::Range);
    GLsizeiptr m_clusterLightSsboBytes = 4096 * sizeof(std::uint32_t);

    std::vector<LightData> m_lights;
    std::vector<GpuMaterial> m_materials;
    bool m_materialsDirty = true;
    Skybox m_skybox;

    // Reflections: the sky rendered into m_skyCapture, then it and every probe's cubemap
    // prefiltered into a layer of m_reflectionArray (GL_TEXTURE_CUBE_MAP_ARRAY, one mip per
    // roughness step). The sky is captured again whenever it looks different.
    int m_reflectionSize = 128;
    int m_reflectionLevels = 1;
    GLuint m_reflectionArray = 0;
    int m_reflectionCapacity = 0;  // layers
    GLuint m_skyCapture = 0;       // GL_TEXTURE_CUBE_MAP, full mip chain
    GLuint m_reflectionFbo = 0;
    GLuint m_probeSsbo = 0;
    GLsizeiptr m_probeSsboBytes = 16 * sizeof(GpuReflectionProbe);
    std::vector<ReflectionProbe> m_probes;
    std::vector<ProbeLayer> m_probeLayers;
    std::vector<GpuReflectionProbe> m_gpuProbes;
    std::vector<std::uint32_t> m_probeOrder;
    bool m_reflectionsEnabled = true;  // off in previews: the hemisphere ambient stands in
    bool m_probesEnabled = true;       // off while capturing a probe: the sky alone
    bool m_skyCaptureValid = false;
    Skybox m_capturedSky;  // what m_skyCapture shows
    glm::vec3 m_capturedSunDirection{0.0f};
    glm::vec3 m_capturedSunRadiance{0.0f};
    RenderTarget m_captureTarget;
    glm::vec3 m_sunDirection{0.0f, 1.0f, 0.0f};
    glm::vec3 m_sunRadiance{0.0f};
    glm::vec3 m_skyColor{0.30f, 0.36f, 0.45f};
    glm::vec3 m_groundColor{0.10f, 0.09f, 0.08f};
    PostProcessSettings m_post;
    float m_renderScale = 1.0f;
    bool m_lightsDirty = true;
    bool m_depthPrepass = false;
    bool m_skyVisible = true;
    ShadowSettings m_shadowSettings;
    // Every cascade shares the light's rotation; each cascade's orthographic projection to
    // uv + depth is then a scale and an offset
    struct CascadeUniforms
    {
        glm::mat3 lightRotation{1.0f};      // world to light space
        glm::vec4 scale[MaxCascades]{};     // xyz: light space to uv + depth; w: normal offset in metres
        glm::vec4 offset[MaxCascades]{};
        glm::vec4 splits{0.0f};             // view-space depth where each cascade ends
        int count = 0;
    };
    CascadeUniforms m_cascades;

    struct ModelEntry
    {
        std::uint32_t firstSubmesh;
        std::uint32_t submeshCount;
        Bounds bounds;
        std::uint32_t firstSkinned = 0;
        std::uint32_t skinnedCount = 0;
        GLuint sourceFirst = 0;      // first source vertex in SkinnedGeometry
        GLuint skinnedVertices = 0;
        std::uint32_t jointCount = 0;
        std::vector<glm::vec4> bindPalette;  // three rows per joint
        std::vector<MaterialId> importedMaterials;  // one per ModelData::materials entry
    };

    std::vector<Submesh> m_submeshes;
    std::vector<SkinnedSubmesh> m_skinnedSubmeshes;
    std::vector<ModelEntry> m_models;

    std::vector<Skin> m_skins;
    std::vector<std::uint32_t> m_freeSkins;
    RangeAllocator m_paletteJoints;
    std::vector<glm::vec4> m_palette;  // CPU staging; animators write their slice in place
    std::vector<SkinnedGeometry::Job> m_skinJobs;
    GLsizeiptr m_skinnedVerticesLastFrame = 0;

    // Instances in submission order; uploadDraws groups them by submesh into m_draws
    std::vector<std::uint32_t> m_instanceSubmesh;
    std::vector<DrawData> m_instanceDraws;
    std::vector<WorldBox> m_instanceBoxes;
    std::vector<DrawData> m_draws;
    std::vector<WorldBox> m_drawBoxes;  // static slots of m_draws
    std::vector<GLuint> m_groupStart;
    std::vector<GLuint> m_groupCursor;
    std::vector<GLuint> m_highlightCursor;
    // Skinned instances, one entry per submesh; their slots follow the static ones
    std::vector<MeshRange> m_skinnedRanges;
    std::vector<DrawData> m_skinnedDraws;
    std::vector<WorldBox> m_skinnedBoxes;
    std::vector<TransparentDraw> m_transparent;
    std::vector<std::uint32_t> m_transparentOrder;  // indices into m_transparent: in view, back to front
    bool m_drawsDirty = false;
    GLsizeiptr m_highlightCount = 0;
    // cull() fills the indirect buffers for one view; static instances reach their DrawData
    // through m_visibleIds, uploaded as the geometry's draw ids
    std::vector<GLuint> m_visibleIds;
    std::vector<CullItem> m_cullItems;  // one per slot of m_draws
    GLuint m_cullItemSsbo = 0;
    GLsizeiptr m_cullItemBytes = 1024 * sizeof(CullItem);
    bool m_cullItemsDirty = true;
    Culling m_culling = Culling::Gpu;
    bool m_cullValid = false;
    bool m_cullClampNear = false;
    glm::mat4 m_culledViewProj{1.0f};
    GLsizeiptr m_culledInstances = 0;
    GLsizeiptr m_statVisible = 0;
    GLsizei m_statDraws = 0;  // indirect commands
    int m_statMultiDraws = 0;
    std::size_t m_statTransparent = 0;
    // Swapped in by renderPreview so it doesn't disturb the scene's instances and lights
    std::vector<std::uint32_t> m_previewSubmesh;
    std::vector<DrawData> m_previewDraws;
    std::vector<WorldBox> m_previewBoxes;
    std::vector<WorldBox> m_previewSkinnedBoxes;
    std::vector<MeshRange> m_previewSkinnedRanges;
    std::vector<DrawData> m_previewSkinnedDraws;
    std::vector<TransparentDraw> m_previewTransparent;
    std::vector<LightData> m_previewLights;

    struct SpriteVertex
    {
        glm::vec3 pos;
        glm::vec3 normal;
        glm::vec2 uv;
        glm::vec4 color;
        std::uint32_t flags;  // 1 = lit, 2 = receives shadows
        std::uint32_t entity;
    };
    struct SpriteBatch
    {
        TextureId texture;
        GLint first;
        GLsizei count;
    };
    std::vector<SpriteDraw> m_sprites;
    std::vector<SpriteDraw> m_previewSprites;
    std::vector<SpriteVertex> m_spriteVertices;
    std::vector<SpriteBatch> m_spriteBatches;
    std::vector<std::uint32_t> m_spriteOrder;
    GLuint m_spriteVao = 0;
    GLuint m_spriteVbo = 0;
    bool m_mipsDirty = true;

    GLint m_viewProjLocation = -1;
    GLint m_drawLocation = -1;  // uDraw of the lit, pick and mask programs
    GLint m_pickDrawLocation = -1;
    GLint m_maskDrawLocation = -1;
    GLint m_eyeLocation = -1;
    GLint m_viewDepthLocation = -1;
    GLint m_clusterTileLocation = -1;
    GLint m_clusterZLocation = -1;
    GLint m_depthViewProjLocation = -1;
    GLint m_sunDirectionLocation = -1;
    GLint m_sunRadianceLocation = -1;
    GLint m_skyColorLocation = -1;
    GLint m_groundColorLocation = -1;
    GLint m_exposureLocation = -1;
    GLint m_tonemapperLocation = -1;
    GLint m_fxaaLocation = -1;
    GLint m_tonemapOutputLocation = -1;
    GLint m_cullPlanesLocation = -1;
    GLint m_cullPlaneCountLocation = -1;
    GLint m_cullItemCountLocation = -1;
    GLint m_pickViewProjLocation = -1;
    GLint m_maskViewProjLocation = -1;
    GLint m_dilateWidthLocation = -1;
    GLint m_outlineColorLocation = -1;
    GLint m_outlineWidthLocation = -1;
    GLint m_reflectionsEnabledLocation = -1;
    GLint m_probeCountLocation = -1;
    GLint m_reflectionMaxLodLocation = -1;
    GLint m_skyReflectionIntensityLocation = -1;
    GLint m_prefilterRoughnessLocation = -1;
    GLint m_prefilterSourceSizeLocation = -1;
    GLint m_prefilterTargetSizeLocation = -1;
    GLint m_prefilterRayBasisLocation = -1;
    std::chrono::steady_clock::time_point m_lastShaderPoll;
#ifdef NDEBUG
    bool m_shaderAutoReload = false;
#else
    bool m_shaderAutoReload = true;
#endif

    explicit Renderer(const Config& config);
    void onShadersLoaded();
    void uploadDraws();
    // clampNear: keep what lies before the near plane (the shadow pass flattens it onto it)
    void cull(const glm::mat4& viewProj, bool clampNear);
    void cullCpu(const glm::vec4* planes, int planeCount);
    void cullGpu(const glm::vec4* planes, int planeCount);
    void uploadLights();
    void uploadClusters();
    void renderShadowMap(const ViewMatrices& view);
    // The sun's shadow uniforms (lighting.glsl) of the bound program
    void setShadowUniforms(const Shader& shader, bool shadows) const;
    void prepare();
    void drawScene(bool highlightedOnly) const;
    bool transparent(MaterialId material) const
    {
        return material < m_materials.size() && (m_materials[material].flags & MaterialTransparent) != 0;
    }
    // Adds one submesh draw to the opaque or the transparent bucket, by draw.material
    void addSubmeshDraw(std::uint32_t submesh, const DrawData& draw, const WorldBox& box);
    // m_transparentOrder = the transparent draws in viewProj's frustum, farthest first
    void orderTransparent(const glm::mat4& viewProj);
    // m_transparentOrder one draw call each, with the bound program's uDraw at drawLocation.
    // bothFaces: back faces first, then front faces, so a closed object blends in order.
    void drawTransparent(GLint drawLocation, bool highlightedOnly, bool bothFaces) const;
    // sortDepth: back to front by it (view-space depth = dot(xyz, pos) + w) within each sortOrder
    void buildSprites(const glm::vec4* sortDepth);
    void drawSprites() const;
    // The shader m_skybox draws with; nullptr: none (SkyType::Color)
    const Shader* skyShader();
    void drawSky(const ViewMatrices& view);
    // The sky program's uniforms and cubemap (unit 0) for rays rayBasis * (ndc.xy, 1)
    void setSkyUniforms(const Shader& shader, const glm::mat3& rayBasis) const;
    bool skyCaptureCurrent() const;
    // Before the scene passes: captures the sky if it changed, prefilters what's new into the
    // reflection array and uploads the probes in the order the shader walks them
    void updateReflections();
    // True if it had to reallocate, losing every layer's contents
    bool reserveReflectionLayers(int layers);
    void captureSky();
    // source (a mipmapped cube map) convolved into every mip of the array's layer
    void prefilterInto(GLuint source, int layer);
    void setLightingUniforms(const Shader& shader, const glm::mat4& viewProj, const glm::vec4& eye,
                             const glm::vec4& viewDepth, int width, int height, bool shadows) const;
    Skin* skinSlot(SkinId id);
    void releaseSkin(std::uint32_t index);

public:
    // Returns nullptr if the shaders fail to load
    static std::unique_ptr<Renderer> create();
    static std::unique_ptr<Renderer> create(const Config& config);
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Also adds the model's own textures and materials
    ModelId addModel(const ModelData& model);
    // Model space; zero-sized for an unknown model. Skinned models: bind pose.
    Bounds modelBounds(ModelId model) const;
    bool modelSkinned(ModelId model) const { return model < m_models.size() && m_models[model].skinnedCount > 0; }

    // Replaces the model's imported materials, by their index in ModelData::materials, for every
    // instance that doesn't override them. InvalidMaterial (or past the end) keeps the imported one.
    void setModelMaterials(ModelId model, std::span<const MaterialId> materials);

    // sRGB RGBA8, scaled to the texture array's layer size. Returns the layer.
    GLuint addTexture(const ImageData& image);
    MaterialId addMaterial(const Material& material);
    void setMaterial(MaterialId id, const Material& material);

    // material overrides every submesh's own material; InvalidMaterial keeps them
    void addInstance(ModelId model, const glm::mat4& transform, std::uint32_t entityId = PickBuffer::NoId,
                     bool highlight = false, MaterialId material = InvalidMaterial);
    void clearInstances();  // and sprites
    // Drawn after the lit pass, blended, depth-tested without writing depth; picked by renderIds
    void addSprite(const SpriteDraw& sprite) { m_sprites.push_back(sprite); }

    // Skinned instances. acquireSkin keeps id if it is a live skin of model, else makes a new
    // one in bind pose; true if it made one. A skin nobody acquired since the last
    // beginFrame() is freed there, so acquire every frame while the instance exists.
    bool acquireSkin(SkinId& id, ModelId model);
    // The skin's palette slice to fill in place (model space, three rows per joint, joint
    // order of the skeleton); marks it for skinning this frame. Empty for a dead id.
    std::span<glm::vec4> writeSkinPalette(SkinId id);
    // Draws the model's skinned submeshes as the skin left them, its static ones as usual
    void addSkinnedInstance(SkinId skin, const glm::mat4& transform, std::uint32_t entityId = PickBuffer::NoId,
                            bool highlight = false, MaterialId material = InvalidMaterial);
    // Once per frame, after instances are submitted and before any view renders:
    // frees unused skins, uploads the palette and skins every changed instance
    void beginFrame();

    // Clears the directional light too
    void clearLights();
    // direction points from surfaces towards the light; only one directional light
    void setDirectionalLight(const glm::vec3& direction, const glm::vec3& color, float intensity);
    void addPointLight(const glm::vec3& position, const glm::vec3& color, float intensity, float range);
    // direction is where the light points; angles are half-angles from the cone axis
    void addSpotLight(const glm::vec3& position, const glm::vec3& direction, const glm::vec3& color,
                      float intensity, float range, float innerDeg, float outerDeg);

    // Submit every frame, like lights. A probe cubemap is prefiltered the first time it's
    // seen and again when its version changes.
    void clearReflectionProbes() { m_probes.clear(); }
    void addReflectionProbe(const ReflectionProbe& probe)
    {
        if (probe.cubemap != 0)
            m_probes.push_back(probe);
    }
    // The scene as seen from position, size x size per face, linear HDR before exposure; lit
    // by the sky's reflection only, no probes. For baking probes; uses the instances, lights
    // and sky submitted for this frame. Empty (size 0) if it fails.
    CubemapData captureCubemap(const glm::vec3& position, int size, float nearPlane, float farPlane);
    int reflectionSize() const { return m_reflectionSize; }
    // Hemisphere ambient, blended by the normal's y
    void setAmbient(const glm::vec3& sky, const glm::vec3& ground)
    {
        m_skyColor = sky;
        m_groundColor = ground;
    }
    void setSkybox(Skybox sky)    { m_skybox = std::move(sky); }
    const Skybox& skybox() const  { return m_skybox; }
    void setExposure(float exposure) { m_post.exposure = exposure; }
    float exposure() const           { return m_post.exposure; }
    PostProcessSettings& postProcess() { return m_post; }

    // Depth-only pass first, so the lit pass shades each pixel once
    void setDepthPrepass(bool enabled) { m_depthPrepass = enabled; }
    bool depthPrepass() const          { return m_depthPrepass; }
    ShadowSettings& shadowSettings()   { return m_shadowSettings; }
    // Frustum culling of instances against each pass's view
    void setCulling(Culling mode) { m_culling = mode; m_cullValid = false; }
    Culling culling() const       { return m_culling; }

    // Scene resolution relative to the output, [0.25, 1]; the tonemap pass upscales
    void setRenderScale(float scale) { m_renderScale = std::clamp(scale, 0.25f, 1.0f); }
    float renderScale() const        { return m_renderScale; }

    // target = nullptr draws to the window's framebuffer at width x height
    void render(const ViewMatrices& view, RenderTarget* target, int width, int height);
    void render(const ViewMatrices& view, RenderTarget& target)
    {
        render(view, &target, target.width(), target.height());
    }

    // One model, framed to fill target, under fixed studio lighting (asset thumbnails).
    // Leaves the scene's instances and lights as they were. from: direction towards the camera.
    void renderPreview(ModelId model, MaterialId material, RenderTarget& target, const glm::vec3& from);

    // Entity ids and highlight flags for picking
    void renderIds(const glm::mat4& viewProj, const PickBuffer& target);
    // Visible silhouette of the highlighted instances; target must already hold this frame's depth
    void renderMask(const glm::mat4& viewProj, const RenderTarget& target, OutlineMask& mask);
    // Draws over target within width pixels outside the mask from renderMask; color is linear
    void drawOutline(const RenderTarget& target, const OutlineMask& mask, const glm::vec4& color, int width);
    bool hasHighlight() const { return m_highlightCount > 0; }
    // Editor ground grid on the y = 0 plane over target's display, hidden by the scene's depth.
    // After render() into the same target.
    void drawGrid(const RenderTarget& target, const ViewMatrices& view);
    // Off: render() leaves the background a flat grey instead of drawing the sky (editor views).
    // Reflections still show the sky.
    void setSkyVisible(bool visible) { m_skyVisible = visible; }
    bool skyVisible() const          { return m_skyVisible; }

    void reloadShaders();
    void pollShaderChanges();  // cheap to call every frame, checks file times twice a second
    void setShaderAutoReload(bool enabled) { m_shaderAutoReload = enabled; }
    bool shaderAutoReload() const          { return m_shaderAutoReload; }
    const std::string& shaderError() const;

    Stats stats() const;
    GpuProfiler& profiler() { return m_profiler; }
};
