#include "Renderer.h"

#include "engine/anim/Pose.h"
#include "engine/core/Paths.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

// Model-space bounds under an affine transform
static glm::vec3 transformExtent(const glm::mat4& m, const glm::vec3& extent)
{
    return glm::abs(glm::vec3(m[0])) * extent.x + glm::abs(glm::vec3(m[1])) * extent.y +
           glm::abs(glm::vec3(m[2])) * extent.z;
}

// Maps NDC (x, y, 1) of a cube face, as rendered into it, to the face's world directions:
// x and y follow the face's s and t texture axes (cubemapDirection), z points at its centre
static glm::mat3 cubeFaceBasis(int face)
{
    switch (face) {
    case 0: return {{0.0f, 0.0f, -1.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}};
    case 1: return {{0.0f, 0.0f, 1.0f}, {0.0f, -1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}};
    case 2: return {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}};
    case 3: return {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, -1.0f, 0.0f}};
    case 4: return {{1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
    default: return {{-1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}};
    }
}

// Orphans the buffer and refills it, doubling its capacity until the data fits
static void streamBuffer(GLuint buffer, GLsizeiptr& capacity, const void* data, GLsizeiptr bytes)
{
    while (capacity < bytes)
        capacity *= 2;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, capacity, nullptr, GL_STREAM_DRAW);
    if (bytes > 0)
        glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, bytes, data);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
}

Renderer::Renderer(const Config& config)
    : m_geometry(config.vertices, config.indices, config.draws),
      m_skinned(config.vertices / 4, config.indices / 4, config.draws),
      m_indirect(config.draws),
      m_highlightIndirect(config.draws),
      m_skinnedIndirect(config.draws),
      m_skinnedHighlightIndirect(config.draws),
      m_textures(config.textureSize, config.textureSize, config.textureLayers),
      m_drawSsboCapacity(std::max<GLsizeiptr>(config.draws, 1)),
      m_reflectionSize(static_cast<int>(std::bit_ceil(static_cast<unsigned>(std::clamp(config.reflectionSize, 16, 2048)))))
{
    // Mips down to 8 texels: the roughest ones are blurry enough that smaller adds nothing
    m_reflectionLevels = std::max(1, std::countr_zero(static_cast<unsigned>(m_reflectionSize)) - 2);
    glGenBuffers(1, &m_drawSsbo);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_drawSsbo);
    glBufferData(GL_SHADER_STORAGE_BUFFER, m_drawSsboCapacity * sizeof(DrawData), nullptr, GL_DYNAMIC_DRAW);
    glGenBuffers(1, &m_lightSsbo);
    glGenBuffers(1, &m_clusterSsbo);
    glGenBuffers(1, &m_clusterLightSsbo);
    glGenBuffers(1, &m_materialSsbo);
    glGenBuffers(1, &m_cullItemSsbo);
    glGenBuffers(1, &m_probeSsbo);
    glGenFramebuffers(1, &m_reflectionFbo);
    streamBuffer(m_probeSsbo, m_probeSsboBytes, nullptr, 0);
    streamBuffer(m_lightSsbo, m_lightSsboBytes, nullptr, 0);
    streamBuffer(m_clusterSsbo, m_clusterSsboBytes, nullptr, 0);
    streamBuffer(m_clusterLightSsbo, m_clusterLightSsboBytes, nullptr, 0);
    streamBuffer(m_cullItemSsbo, m_cullItemBytes, nullptr, 0);
    addMaterial(Material{});  // DefaultMaterial
    glGenVertexArrays(1, &m_emptyVao);
    // Allocated up front so the shadow sampler always has a depth texture behind it
    m_shadowMap.resize(m_shadowSettings.size, m_shadowSettings.cascades);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
}

std::unique_ptr<Renderer> Renderer::create()
{
    return create(Config{});
}

std::unique_ptr<Renderer> Renderer::create(const Config& config)
{
    std::unique_ptr<Renderer> renderer(new Renderer(config));
    const std::string meshVert = enginePath("shaders/mesh.vert");
    if (!renderer->m_shader.load(meshVert, enginePath("shaders/mesh.frag")) ||
        !renderer->m_pickShader.load(meshVert, enginePath("shaders/pick.frag")) ||
        !renderer->m_maskShader.load(meshVert, enginePath("shaders/mask.frag")) ||
        !renderer->m_dilateShader.load(enginePath("shaders/fullscreen.vert"), enginePath("shaders/dilate.frag")) ||
        !renderer->m_outlineShader.load(enginePath("shaders/fullscreen.vert"), enginePath("shaders/outline.frag")) ||
        !renderer->m_tonemapShader.load(enginePath("shaders/fullscreen.vert"), enginePath("shaders/tonemap.frag")) ||
        !renderer->m_gridShader.load(enginePath("shaders/fullscreen.vert"), enginePath("shaders/grid.frag")) ||
        !renderer->m_depthShader.load(meshVert, enginePath("shaders/depth.frag")) ||
        !renderer->m_skinShader.loadCompute(enginePath("shaders/skin.comp")) ||
        !renderer->m_cullShader.loadCompute(enginePath("shaders/cull.comp")) ||
        !renderer->m_spriteShader.load(enginePath("shaders/sprite.vert"), enginePath("shaders/sprite.frag")) ||
        !renderer->m_spritePickShader.load(enginePath("shaders/sprite.vert"), enginePath("shaders/spritePick.frag")) ||
        !renderer->m_skyProceduralShader.load(enginePath("shaders/skybox.vert"), enginePath("shaders/skybox/procedural.frag")) ||
        !renderer->m_skyCubemapShader.load(enginePath("shaders/skybox.vert"), enginePath("shaders/skybox/cubemap.frag")) ||
        !renderer->m_prefilterShader.load(enginePath("shaders/skybox.vert"), enginePath("shaders/prefilter.frag")))
        return nullptr;
    renderer->onShadersLoaded();

    glGenVertexArrays(1, &renderer->m_spriteVao);
    glGenBuffers(1, &renderer->m_spriteVbo);
    glBindVertexArray(renderer->m_spriteVao);
    glBindBuffer(GL_ARRAY_BUFFER, renderer->m_spriteVbo);
    constexpr GLsizei stride = sizeof(SpriteVertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(SpriteVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(SpriteVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(SpriteVertex, uv)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(SpriteVertex, color)));
    glEnableVertexAttribArray(4);
    glVertexAttribIPointer(4, 2, GL_UNSIGNED_INT, stride, reinterpret_cast<void*>(offsetof(SpriteVertex, flags)));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return renderer;
}

Renderer::~Renderer()
{
    glDeleteBuffers(1, &m_drawSsbo);
    glDeleteBuffers(1, &m_lightSsbo);
    glDeleteBuffers(1, &m_clusterSsbo);
    glDeleteBuffers(1, &m_clusterLightSsbo);
    glDeleteBuffers(1, &m_materialSsbo);
    glDeleteBuffers(1, &m_cullItemSsbo);
    glDeleteBuffers(1, &m_probeSsbo);
    glDeleteFramebuffers(1, &m_reflectionFbo);
    glDeleteTextures(1, &m_reflectionArray);
    glDeleteTextures(1, &m_skyCapture);
    m_captureTarget.release();
    glDeleteVertexArrays(1, &m_emptyVao);
    glDeleteBuffers(1, &m_spriteVbo);
    glDeleteVertexArrays(1, &m_spriteVao);
}

void Renderer::onShadersLoaded()
{
    m_shader.use();
    m_shader.setInt("uTextures", 0);
    m_viewProjLocation = m_shader.uniformLocation("uViewProj");
    m_drawLocation = m_shader.uniformLocation("uDraw");
    m_pickDrawLocation = m_pickShader.uniformLocation("uDraw");
    m_maskDrawLocation = m_maskShader.uniformLocation("uDraw");
    m_eyeLocation = m_shader.uniformLocation("uEye");
    m_viewDepthLocation = m_shader.uniformLocation("uViewDepth");
    m_clusterTileLocation = m_shader.uniformLocation("uClusterTile");
    m_clusterZLocation = m_shader.uniformLocation("uClusterZ");
    m_depthViewProjLocation = m_depthShader.uniformLocation("uViewProj");
    m_sunDirectionLocation = m_shader.uniformLocation("uSunDirection");
    m_sunRadianceLocation = m_shader.uniformLocation("uSunRadiance");
    m_skyColorLocation = m_shader.uniformLocation("uSkyColor");
    m_groundColorLocation = m_shader.uniformLocation("uGroundColor");
    m_exposureLocation = m_tonemapShader.uniformLocation("uExposure");
    m_tonemapperLocation = m_tonemapShader.uniformLocation("uTonemapper");
    m_fxaaLocation = m_tonemapShader.uniformLocation("uFxaa");
    m_tonemapOutputLocation = m_tonemapShader.uniformLocation("uInvOutputSize");
    m_cullPlanesLocation = m_cullShader.uniformLocation("uPlanes");
    m_cullPlaneCountLocation = m_cullShader.uniformLocation("uPlaneCount");
    m_cullItemCountLocation = m_cullShader.uniformLocation("uItemCount");
    m_cullValid = false;
    m_pickViewProjLocation = m_pickShader.uniformLocation("uViewProj");
    m_maskViewProjLocation = m_maskShader.uniformLocation("uViewProj");
    m_dilateWidthLocation = m_dilateShader.uniformLocation("uWidth");
    m_outlineColorLocation = m_outlineShader.uniformLocation("uColor");
    m_outlineWidthLocation = m_outlineShader.uniformLocation("uWidth");
    m_shader.setInt("uReflections", 2);
    m_reflectionsEnabledLocation = m_shader.uniformLocation("uReflectionsEnabled");
    m_probeCountLocation = m_shader.uniformLocation("uProbeCount");
    m_reflectionMaxLodLocation = m_shader.uniformLocation("uReflectionMaxLod");
    m_skyReflectionIntensityLocation = m_shader.uniformLocation("uSkyReflectionIntensity");
    m_prefilterRoughnessLocation = m_prefilterShader.uniformLocation("uRoughness");
    m_prefilterSourceSizeLocation = m_prefilterShader.uniformLocation("uSourceSize");
    m_prefilterTargetSizeLocation = m_prefilterShader.uniformLocation("uTargetSize");
    m_prefilterRayBasisLocation = m_prefilterShader.uniformLocation("uRayBasis");
}

const std::string& Renderer::shaderError() const
{
    if (!m_shader.lastError().empty())
        return m_shader.lastError();
    if (!m_pickShader.lastError().empty())
        return m_pickShader.lastError();
    if (!m_maskShader.lastError().empty())
        return m_maskShader.lastError();
    if (!m_dilateShader.lastError().empty())
        return m_dilateShader.lastError();
    if (!m_outlineShader.lastError().empty())
        return m_outlineShader.lastError();
    if (!m_tonemapShader.lastError().empty())
        return m_tonemapShader.lastError();
    if (!m_gridShader.lastError().empty())
        return m_gridShader.lastError();
    if (!m_depthShader.lastError().empty())
        return m_depthShader.lastError();
    if (!m_cullShader.lastError().empty())
        return m_cullShader.lastError();
    if (!m_skyProceduralShader.lastError().empty())
        return m_skyProceduralShader.lastError();
    if (!m_skyCubemapShader.lastError().empty())
        return m_skyCubemapShader.lastError();
    if (!m_prefilterShader.lastError().empty())
        return m_prefilterShader.lastError();
    if (m_skybox.type == SkyType::Custom) {
        if (const auto it = m_customSkyShaders.find(m_skybox.shader);
            it != m_customSkyShaders.end() && !it->second->lastError().empty())
            return it->second->lastError();
    }
    return m_skinShader.lastError();
}

ModelId Renderer::addModel(const ModelData& model)
{
    std::vector<GLuint> layers;
    layers.reserve(model.textures.size());
    for (const ImageData& image : model.textures)
        layers.push_back(addTexture(image));

    std::vector<MaterialId> materials;
    materials.reserve(model.materials.size());
    for (const MaterialData& data : model.materials) {
        Material material;
        material.baseColor = data.baseColor;
        material.emission = data.emission;
        material.metallic = data.metallic;
        material.smoothness = data.smoothness;
        material.transparent = data.transparent;
        if (data.texture >= 0 && static_cast<std::size_t>(data.texture) < layers.size())
            material.textureLayer = layers[static_cast<std::size_t>(data.texture)];
        materials.push_back(addMaterial(material));
    }

    ModelEntry entry{};
    const SkeletonData* skeleton = model.skeleton ? &*model.skeleton : nullptr;
    if (skeleton) {
        entry.jointCount = static_cast<std::uint32_t>(skeleton->jointCount());
        entry.bindPalette.resize(skeleton->jointCount() * 3);
        writePalette(*skeleton, skeleton->bindModel, entry.bindPalette);
    }

    Bounds bounds{glm::vec3(std::numeric_limits<float>::max()), glm::vec3(std::numeric_limits<float>::lowest())};
    entry.firstSubmesh = static_cast<std::uint32_t>(m_submeshes.size());
    entry.firstSkinned = static_cast<std::uint32_t>(m_skinnedSubmeshes.size());
    std::vector<Vertex> skinVertices;
    std::vector<glm::u8vec4> skinJoints, skinWeights;
    for (const MeshData& mesh : model.meshes) {
        if (mesh.indices.empty())
            continue;
        const bool hasMaterial = mesh.material >= 0 && static_cast<std::size_t>(mesh.material) < materials.size();
        const MaterialId material = hasMaterial ? materials[static_cast<std::size_t>(mesh.material)] : DefaultMaterial;
        const int slot = hasMaterial ? mesh.material : -1;
        const bool skinned = skeleton && mesh.skinned() && mesh.joints.size() == mesh.vertices.size() &&
                             mesh.weights.size() == mesh.vertices.size();

        // Skinned meshes also get a static bind-pose copy, for plain MeshRenderers and thumbnails
        std::vector<Vertex> bindPose;
        if (skinned) {
            bindPose.resize(mesh.vertices.size());
            for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
                glm::vec4 rows[3] = {glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(0.0f)};
                for (int c = 0; c < 4; ++c) {
                    const float w = static_cast<float>(mesh.weights[i][c]) / 255.0f;
                    const std::size_t joint = std::min<std::size_t>(mesh.joints[i][c], skeleton->jointCount() - 1);
                    for (int r = 0; r < 3; ++r)
                        rows[r] += entry.bindPalette[joint * 3 + static_cast<std::size_t>(r)] * w;
                }
                const Vertex& v = mesh.vertices[i];
                const glm::vec4 p(v.position, 1.0f);
                const glm::vec3 n(glm::dot(glm::vec3(rows[0]), v.normal), glm::dot(glm::vec3(rows[1]), v.normal),
                                  glm::dot(glm::vec3(rows[2]), v.normal));
                bindPose[i] = {{glm::dot(rows[0], p), glm::dot(rows[1], p), glm::dot(rows[2], p)},
                               glm::length(n) > 1e-8f ? glm::normalize(n) : v.normal, v.uv};
            }
        }
        const std::vector<Vertex>& vertices = skinned ? bindPose : mesh.vertices;
        for (const Vertex& v : vertices) {
            bounds.min = glm::min(bounds.min, v.position);
            bounds.max = glm::max(bounds.max, v.position);
        }
        m_submeshes.push_back({m_geometry.addMesh(vertices, mesh.indices), material, slot, skinned});

        if (skinned) {
            const GLuint firstIndex = m_skinned.addIndices(mesh.indices);
            m_skinnedSubmeshes.push_back({firstIndex, static_cast<GLuint>(mesh.indices.size()),
                                          static_cast<GLuint>(skinVertices.size()), material, slot});
            skinVertices.insert(skinVertices.end(), mesh.vertices.begin(), mesh.vertices.end());
            skinJoints.insert(skinJoints.end(), mesh.joints.begin(), mesh.joints.end());
            skinWeights.insert(skinWeights.end(), mesh.weights.begin(), mesh.weights.end());
        }
    }
    entry.submeshCount = static_cast<std::uint32_t>(m_submeshes.size()) - entry.firstSubmesh;
    entry.skinnedCount = static_cast<std::uint32_t>(m_skinnedSubmeshes.size()) - entry.firstSkinned;
    if (entry.submeshCount == 0)
        return InvalidModel;
    if (entry.skinnedCount > 0) {
        entry.sourceFirst = m_skinned.addSource(skinVertices, skinJoints, skinWeights);
        entry.skinnedVertices = static_cast<GLuint>(skinVertices.size());
    } else {
        entry.bindPalette.clear();
        entry.jointCount = 0;
    }
    entry.bounds = bounds;
    entry.importedMaterials = std::move(materials);
    m_models.push_back(std::move(entry));
    return static_cast<ModelId>(m_models.size() - 1);
}

void Renderer::setModelMaterials(ModelId model, std::span<const MaterialId> materials)
{
    if (model >= m_models.size())
        return;
    const ModelEntry& entry = m_models[model];
    const auto pick = [&](int slot) {
        if (slot < 0)
            return DefaultMaterial;
        const auto i = static_cast<std::size_t>(slot);
        const bool replaced = i < materials.size() && materials[i] < m_materials.size();
        return replaced ? materials[i] : entry.importedMaterials[i];
    };
    for (std::uint32_t i = 0; i < entry.submeshCount; ++i) {
        Submesh& submesh = m_submeshes[entry.firstSubmesh + i];
        submesh.material = pick(submesh.materialSlot);
    }
    for (std::uint32_t i = 0; i < entry.skinnedCount; ++i) {
        SkinnedSubmesh& submesh = m_skinnedSubmeshes[entry.firstSkinned + i];
        submesh.material = pick(submesh.materialSlot);
    }
}

static constexpr std::uint32_t SkinIndexBits = 20;
static constexpr std::uint32_t SkinIndexMask = (1u << SkinIndexBits) - 1;

Renderer::Skin* Renderer::skinSlot(SkinId id)
{
    if (id == InvalidSkin)
        return nullptr;
    const std::uint32_t index = id & SkinIndexMask;
    if (index >= m_skins.size())
        return nullptr;
    Skin& skin = m_skins[index];
    if (skin.model == InvalidModel || skin.generation != (id >> SkinIndexBits))
        return nullptr;
    return &skin;
}

void Renderer::releaseSkin(std::uint32_t index)
{
    Skin& skin = m_skins[index];
    const ModelEntry& model = m_models[skin.model];
    m_skinned.freeOutput(skin.output, model.skinnedVertices);
    m_paletteJoints.free(skin.jointBase, model.jointCount);
    skin.model = InvalidModel;
    skin.generation = (skin.generation + 1) & (UINT32_MAX >> SkinIndexBits);
    skin.dirty = false;
    skin.used = false;
    m_freeSkins.push_back(index);
}

bool Renderer::acquireSkin(SkinId& id, ModelId model)
{
    if (Skin* skin = skinSlot(id); skin && skin->model == model) {
        skin->used = true;
        return false;
    }
    id = InvalidSkin;  // a skin of another model is left to beginFrame, like any unused one
    if (!modelSkinned(model))
        return false;

    std::uint32_t index;
    if (!m_freeSkins.empty()) {
        index = m_freeSkins.back();
        m_freeSkins.pop_back();
    } else {
        index = static_cast<std::uint32_t>(m_skins.size());
        if (index > SkinIndexMask)
            return false;
        m_skins.emplace_back();
    }
    const ModelEntry& entry = m_models[model];
    Skin& skin = m_skins[index];
    skin.model = model;
    skin.output = m_skinned.allocateOutput(entry.skinnedVertices);
    skin.jointBase = m_paletteJoints.allocate(entry.jointCount);
    skin.used = true;
    skin.dirty = true;
    m_palette.resize(static_cast<std::size_t>(m_paletteJoints.end()) * 3);
    std::copy(entry.bindPalette.begin(), entry.bindPalette.end(),
              m_palette.begin() + static_cast<std::ptrdiff_t>(skin.jointBase) * 3);
    id = index | skin.generation << SkinIndexBits;
    return true;
}

std::span<glm::vec4> Renderer::writeSkinPalette(SkinId id)
{
    Skin* skin = skinSlot(id);
    if (!skin)
        return {};
    skin->dirty = true;
    return std::span<glm::vec4>(m_palette).subspan(static_cast<std::size_t>(skin->jointBase) * 3,
                                                   static_cast<std::size_t>(m_models[skin->model].jointCount) * 3);
}

void Renderer::addSkinnedInstance(SkinId id, const glm::mat4& transform, std::uint32_t entityId, bool highlight,
                                  MaterialId material)
{
    const Skin* skin = skinSlot(id);
    if (!skin)
        return;
    const ModelEntry& entry = m_models[skin->model];
    const bool overridden = material < m_materials.size();
    DrawData draw{};
    draw.setModel(transform);
    draw.entityId = entityId;
    draw.highlight = highlight ? 1u : 0u;
    const glm::vec3 localCenter = (entry.bounds.min + entry.bounds.max) * 0.5f;
    const glm::vec3 localExtent = (entry.bounds.max - entry.bounds.min) * 0.5f;
    const glm::vec3 center(transform * glm::vec4(localCenter, 1.0f));
    const WorldBox staticBox{center, transformExtent(transform, localExtent)};
    // Bind-pose box grown to its bounding sphere, so limbs swinging around the center stay inside
    const WorldBox skinnedBox{center, transformExtent(transform, glm::vec3(glm::length(localExtent)))};
    for (std::uint32_t i = 0; i < entry.submeshCount; ++i) {
        const std::uint32_t submesh = entry.firstSubmesh + i;
        if (m_submeshes[submesh].bindPose)
            continue;
        draw.material = overridden ? material : m_submeshes[submesh].material;
        addSubmeshDraw(submesh, draw, staticBox);
    }
    for (std::uint32_t i = 0; i < entry.skinnedCount; ++i) {
        const SkinnedSubmesh& submesh = m_skinnedSubmeshes[entry.firstSkinned + i];
        draw.material = overridden ? material : submesh.material;
        const MeshRange range{submesh.firstIndex, submesh.indexCount,
                              static_cast<GLint>(skin->output + submesh.vertexOffset)};
        if (transparent(draw.material)) {
            m_transparent.push_back({range, skinnedBox, draw, 0, true});
            continue;
        }
        m_skinnedRanges.push_back(range);
        m_skinnedDraws.push_back(draw);
        m_skinnedBoxes.push_back(skinnedBox);
    }
    m_drawsDirty = true;
}

void Renderer::beginFrame()
{
    for (std::uint32_t i = 0; i < m_skins.size(); ++i) {
        Skin& skin = m_skins[i];
        if (skin.model == InvalidModel)
            continue;
        if (!skin.used)
            releaseSkin(i);
        else
            skin.used = false;
    }

    m_skinJobs.clear();
    m_skinnedVerticesLastFrame = 0;
    for (Skin& skin : m_skins) {
        if (skin.model == InvalidModel || !skin.dirty)
            continue;
        const ModelEntry& model = m_models[skin.model];
        m_skinJobs.push_back({model.sourceFirst, skin.output, model.skinnedVertices, skin.jointBase, 0, {}});
        m_skinnedVerticesLastFrame += model.skinnedVertices;
        skin.dirty = false;
    }
    if (m_skinJobs.empty())
        return;
    GpuScope scope(m_profiler, "Skinning");
    m_skinShader.use();
    m_skinned.skin(std::span<const glm::vec4>(m_palette.data(), static_cast<std::size_t>(m_paletteJoints.end()) * 3),
                   m_skinJobs);
}

Renderer::Bounds Renderer::modelBounds(ModelId model) const
{
    return model < m_models.size() ? m_models[model].bounds : Bounds{};
}

GLuint Renderer::addTexture(const ImageData& image)
{
    m_mipsDirty = true;
    return m_textures.addLayer(image.width, image.height, image.rgba.data());
}

MaterialId Renderer::addMaterial(const Material& material)
{
    m_materials.push_back(GpuMaterial::from(material));
    m_materialsDirty = true;
    return static_cast<MaterialId>(m_materials.size() - 1);
}

void Renderer::setMaterial(MaterialId id, const Material& material)
{
    if (id >= m_materials.size())
        return;
    m_materials[id] = GpuMaterial::from(material);
    m_materialsDirty = true;
}

void Renderer::addInstance(ModelId model, const glm::mat4& transform, std::uint32_t entityId, bool highlight,
                           MaterialId material)
{
    if (model >= m_models.size())
        return;
    const ModelEntry& entry = m_models[model];
    const bool overridden = material < m_materials.size();
    DrawData draw{};
    draw.setModel(transform);
    draw.entityId = entityId;
    draw.highlight = highlight ? 1u : 0u;
    const WorldBox box{glm::vec3(transform * glm::vec4((entry.bounds.min + entry.bounds.max) * 0.5f, 1.0f)),
                       transformExtent(transform, (entry.bounds.max - entry.bounds.min) * 0.5f)};
    for (std::uint32_t i = 0; i < entry.submeshCount; ++i) {
        const std::uint32_t submesh = entry.firstSubmesh + i;
        draw.material = overridden ? material : m_submeshes[submesh].material;
        addSubmeshDraw(submesh, draw, box);
    }
    m_drawsDirty = true;
}

void Renderer::addSubmeshDraw(std::uint32_t submesh, const DrawData& draw, const WorldBox& box)
{
    if (transparent(draw.material)) {
        m_transparent.push_back({m_submeshes[submesh].range, box, draw, 0, false});
        return;
    }
    m_instanceSubmesh.push_back(submesh);
    m_instanceDraws.push_back(draw);
    m_instanceBoxes.push_back(box);
}

void Renderer::orderTransparent(const glm::mat4& viewProj)
{
    m_transparentOrder.clear();
    if (m_transparent.empty())
        return;
    const glm::mat4 t = glm::transpose(viewProj);
    const glm::vec4 planes[6] = {t[3] + t[0], t[3] - t[0], t[3] + t[1], t[3] - t[1], t[3] - t[2], t[3] + t[2]};
    const int planeCount = m_culling == Culling::Off ? 0 : 6;
    for (std::uint32_t i = 0; i < m_transparent.size(); ++i) {
        const WorldBox& box = m_transparent[i].box;
        bool visible = true;
        for (int p = 0; p < planeCount && visible; ++p) {
            const glm::vec3 n(planes[p]);
            visible = glm::dot(n, box.center) + planes[p].w + glm::dot(glm::abs(n), box.extent) >= 0.0f;
        }
        if (visible)
            m_transparentOrder.push_back(i);
    }
    // Clip-space z before the divide grows with view depth under both projections
    const glm::vec4 z = t[2];
    std::stable_sort(m_transparentOrder.begin(), m_transparentOrder.end(), [&](std::uint32_t a, std::uint32_t b) {
        return glm::dot(glm::vec3(z), m_transparent[a].box.center) > glm::dot(glm::vec3(z), m_transparent[b].box.center);
    });
}

void Renderer::drawTransparent(GLint drawLocation, bool highlightedOnly, bool bothFaces) const
{
    if (m_transparentOrder.empty())
        return;
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_drawSsbo);
    if (bothFaces)
        glEnable(GL_CULL_FACE);
    int bound = -1;  // 0 = static geometry, 1 = skinned
    for (const std::uint32_t index : m_transparentOrder) {
        const TransparentDraw& t = m_transparent[index];
        if (highlightedOnly && !t.draw.highlight)
            continue;
        if (bound != (t.skinned ? 1 : 0)) {
            bound = t.skinned ? 1 : 0;
            if (t.skinned)
                m_skinned.bind();
            else
                m_geometry.bind();
        }
        glUniform1i(drawLocation, static_cast<GLint>(t.slot));
        const auto* indices = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(t.range.firstIndex) * sizeof(GLuint));
        for (int face = bothFaces ? 0 : 1; face < 2; ++face) {
            if (bothFaces)
                glCullFace(face == 0 ? GL_FRONT : GL_BACK);
            glDrawElementsBaseVertex(GL_TRIANGLES, static_cast<GLsizei>(t.range.indexCount), GL_UNSIGNED_INT, indices,
                                     t.range.baseVertex);
        }
    }
    if (bothFaces) {
        glDisable(GL_CULL_FACE);
        glCullFace(GL_BACK);
    }
    glUniform1i(drawLocation, -1);
    glBindVertexArray(0);
}

void Renderer::clearInstances()
{
    m_instanceSubmesh.clear();
    m_instanceDraws.clear();
    m_instanceBoxes.clear();
    m_skinnedRanges.clear();
    m_skinnedDraws.clear();
    m_skinnedBoxes.clear();
    m_transparent.clear();
    m_sprites.clear();
    m_drawsDirty = true;
}

void Renderer::buildSprites(const glm::vec4* sortDepth)
{
    m_spriteOrder.resize(m_sprites.size());
    for (std::uint32_t i = 0; i < m_spriteOrder.size(); ++i)
        m_spriteOrder[i] = i;
    if (sortDepth) {
        const glm::vec4 d = *sortDepth;
        const auto depth = [&](const SpriteDraw& s) { return glm::dot(glm::vec3(d), glm::vec3(s.world[3])) + d.w; };
        std::stable_sort(m_spriteOrder.begin(), m_spriteOrder.end(), [&](std::uint32_t a, std::uint32_t b) {
            const SpriteDraw& sa = m_sprites[a];
            const SpriteDraw& sb = m_sprites[b];
            if (sa.sortOrder != sb.sortOrder)
                return sa.sortOrder < sb.sortOrder;
            return depth(sa) > depth(sb);
        });
    }

    m_spriteVertices.clear();
    m_spriteBatches.clear();
    for (const std::uint32_t index : m_spriteOrder) {
        const SpriteDraw& s = m_sprites[index];
        const glm::vec3 x = glm::vec3(s.world[0]) * s.size.x;
        const glm::vec3 y = glm::vec3(s.world[1]) * s.size.y;
        const glm::vec3 centre(s.world[3]);
        const glm::vec3 cross = glm::cross(x, y);
        const glm::vec3 normal = glm::dot(cross, cross) > 1e-12f ? glm::normalize(cross) : glm::vec3(0.0f, 0.0f, 1.0f);
        const std::uint32_t flags = (s.lit ? 1u : 0u) | (s.receiveShadows ? 2u : 0u);
        const auto vertex = [&](float fx, float fy, float u, float v) {
            return SpriteVertex{centre + x * fx + y * fy, normal, {u, v}, s.color, flags, s.entityId};
        };
        const SpriteVertex topLeft = vertex(-0.5f, 0.5f, s.uv.x, s.uv.y);
        const SpriteVertex topRight = vertex(0.5f, 0.5f, s.uv.z, s.uv.y);
        const SpriteVertex bottomRight = vertex(0.5f, -0.5f, s.uv.z, s.uv.w);
        const SpriteVertex bottomLeft = vertex(-0.5f, -0.5f, s.uv.x, s.uv.w);
        if (m_spriteBatches.empty() || m_spriteBatches.back().texture != s.texture)
            m_spriteBatches.push_back({s.texture, static_cast<GLint>(m_spriteVertices.size()), 0});
        m_spriteVertices.insert(m_spriteVertices.end(), {bottomLeft, bottomRight, topRight, bottomLeft, topRight, topLeft});
        m_spriteBatches.back().count += 6;
    }

    glBindBuffer(GL_ARRAY_BUFFER, m_spriteVbo);
    const auto bytes = static_cast<GLsizeiptr>(m_spriteVertices.size() * sizeof(SpriteVertex));
    glBufferData(GL_ARRAY_BUFFER, bytes, nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, m_spriteVertices.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void Renderer::drawSprites() const
{
    glBindVertexArray(m_spriteVao);
    glActiveTexture(GL_TEXTURE0);
    for (const SpriteBatch& batch : m_spriteBatches) {
        glBindTexture(GL_TEXTURE_2D, batch.texture);
        glDrawArrays(GL_TRIANGLES, batch.first, batch.count);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
}

const Shader* Renderer::skyShader()
{
    switch (m_skybox.type) {
    case SkyType::Color:
        return nullptr;
    case SkyType::Procedural:
        break;
    case SkyType::Cubemap:
        if (m_skybox.cubemap != 0)
            return &m_skyCubemapShader;
        break;
    case SkyType::Custom: {
        if (m_skybox.shader.empty())
            break;
        auto [it, inserted] = m_customSkyShaders.try_emplace(m_skybox.shader);
        if (inserted) {
            it->second = std::make_unique<Shader>();
            it->second->load(enginePath("shaders/skybox.vert"), m_skybox.shader);
        }
        if (it->second->valid())
            return it->second.get();
        break;
    }
    }
    return &m_skyProceduralShader;
}

// Where the opaque scene left the far plane: depth-tested at 1 with GL_LEQUAL, writes no depth
void Renderer::drawSky(const ViewMatrices& view)
{
    const Shader* shader = skyShader();
    if (!shader)
        return;

    // NDC (x, y, 1) -> view ray: perspective rays fan out through the projection, orthographic
    // ones are all the view direction. Off-centre projections shift them by p[2].
    const glm::mat4& p = view.proj;
    glm::mat3 viewRays(0.0f);
    if (isOrthographic(p)) {
        viewRays[2] = glm::vec3(0.0f, 0.0f, -1.0f);
    } else {
        viewRays[0] = glm::vec3(1.0f / p[0][0], 0.0f, 0.0f);
        viewRays[1] = glm::vec3(0.0f, 1.0f / p[1][1], 0.0f);
        viewRays[2] = glm::vec3(p[2][0] / p[0][0], p[2][1] / p[1][1], -1.0f);
    }
    const glm::mat3 rotation(glm::rotate(glm::mat4(1.0f), glm::radians(-m_skybox.rotationDeg), glm::vec3(0.0f, 1.0f, 0.0f)));
    shader->use();
    setSkyUniforms(*shader, rotation * glm::mat3(glm::inverse(view.view)) * viewRays);

    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glBindVertexArray(m_emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
}

void Renderer::setSkyUniforms(const Shader& shader, const glm::mat3& rayBasis) const
{
    const glm::mat3 rotation(glm::rotate(glm::mat4(1.0f), glm::radians(-m_skybox.rotationDeg), glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec3 sunDirection = rotation * m_sunDirection;
    glUniformMatrix3fv(shader.uniformLocation("uRayBasis"), 1, GL_FALSE, &rayBasis[0][0]);
    glUniform3fv(shader.uniformLocation("uZenithColor"), 1, &m_skybox.zenith.x);
    glUniform3fv(shader.uniformLocation("uHorizonColor"), 1, &m_skybox.horizon.x);
    glUniform3fv(shader.uniformLocation("uGroundColor"), 1, &m_skybox.ground.x);
    glUniform3fv(shader.uniformLocation("uSunDirection"), 1, &sunDirection.x);
    glUniform3fv(shader.uniformLocation("uSunRadiance"), 1, &m_sunRadiance.x);
    glUniform1f(shader.uniformLocation("uSunSize"), m_skybox.sunSize);
    glUniform3fv(shader.uniformLocation("uTint"), 1, &m_skybox.tint.x);
    glUniform1f(shader.uniformLocation("uIntensity"), m_skybox.intensity);
    glUniform1f(shader.uniformLocation("uTime"), m_skybox.time);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_skybox.cubemap);
}

// Everything that changes how the sky looks, except time: animated custom skies reflect
// the moment they were captured
bool Renderer::skyCaptureCurrent() const
{
    const Skybox& a = m_capturedSky;
    const Skybox& b = m_skybox;
    return m_skyCaptureValid && a.type == b.type && a.cubemap == b.cubemap && a.cubemapVersion == b.cubemapVersion &&
           a.shader == b.shader && a.zenith == b.zenith && a.horizon == b.horizon && a.ground == b.ground &&
           a.color == b.color && a.tint == b.tint && a.intensity == b.intensity && a.rotationDeg == b.rotationDeg &&
           a.sunSize == b.sunSize && m_capturedSunDirection == m_sunDirection && m_capturedSunRadiance == m_sunRadiance;
}

bool Renderer::reserveReflectionLayers(int layers)
{
    if (layers <= m_reflectionCapacity && m_reflectionArray != 0)
        return false;
    const int capacity = static_cast<int>(std::bit_ceil(static_cast<unsigned>(std::max(layers, 4))));
    glDeleteTextures(1, &m_reflectionArray);
    glGenTextures(1, &m_reflectionArray);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, m_reflectionArray);
    glTexStorage3D(GL_TEXTURE_CUBE_MAP_ARRAY, m_reflectionLevels, GL_R11F_G11F_B10F, m_reflectionSize, m_reflectionSize,
                   capacity * 6);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (const GLenum wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
        glTexParameteri(GL_TEXTURE_CUBE_MAP_ARRAY, wrap, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, 0);
    m_reflectionCapacity = capacity;
    return true;
}

// The sky pass's program drawn into each face (Solid Color: cleared to it), then mipmapped
// for the prefilter's filtered importance sampling
void Renderer::captureSky()
{
    const int size = m_reflectionSize;
    if (m_skyCapture == 0) {
        glGenTextures(1, &m_skyCapture);
        glBindTexture(GL_TEXTURE_CUBE_MAP, m_skyCapture);
        glTexStorage2D(GL_TEXTURE_CUBE_MAP, std::countr_zero(static_cast<unsigned>(size)) + 1, GL_RGBA16F, size, size);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        for (const GLenum wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R})
            glTexParameteri(GL_TEXTURE_CUBE_MAP, wrap, GL_CLAMP_TO_EDGE);
    }
    const Shader* shader = skyShader();
    const glm::mat3 rotation(glm::rotate(glm::mat4(1.0f), glm::radians(-m_skybox.rotationDeg), glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec4 clear(m_skybox.color * m_skybox.intensity, 1.0f);

    glBindFramebuffer(GL_FRAMEBUFFER, m_reflectionFbo);
    glViewport(0, 0, size, size);
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(m_emptyVao);
    if (shader)
        shader->use();
    for (int face = 0; face < 6; ++face) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, m_skyCapture, 0);
        if (!shader) {
            glClearBufferfv(GL_COLOR, 0, &clear.x);
            continue;
        }
        setSkyUniforms(*shader, rotation * cubeFaceBasis(face));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_skyCapture);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

    m_capturedSky = m_skybox;
    m_capturedSunDirection = m_sunDirection;
    m_capturedSunRadiance = m_sunRadiance;
    m_skyCaptureValid = true;
}

// Mip m gets perceptual roughness m / (levels - 1), matching the shader's lod
void Renderer::prefilterInto(GLuint source, int layer)
{
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, source);
    GLint sourceSize = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_CUBE_MAP_POSITIVE_X, 0, GL_TEXTURE_WIDTH, &sourceSize);
    if (sourceSize <= 0) {
        glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
        return;
    }
    m_prefilterShader.use();
    glUniform1f(m_prefilterSourceSizeLocation, static_cast<float>(sourceSize));
    glBindFramebuffer(GL_FRAMEBUFFER, m_reflectionFbo);
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(m_emptyVao);
    for (int level = 0; level < m_reflectionLevels; ++level) {
        const int size = m_reflectionSize >> level;
        glViewport(0, 0, size, size);
        glUniform1f(m_prefilterRoughnessLocation,
                    m_reflectionLevels > 1 ? static_cast<float>(level) / static_cast<float>(m_reflectionLevels - 1) : 0.0f);
        glUniform1f(m_prefilterTargetSizeLocation, static_cast<float>(size));
        for (int face = 0; face < 6; ++face) {
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, m_reflectionArray, level, layer * 6 + face);
            const glm::mat3 basis = cubeFaceBasis(face);
            glUniformMatrix3fv(m_prefilterRayBasisLocation, 1, GL_FALSE, &basis[0][0]);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
    }
    glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, 0, 0, 0);
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
}

void Renderer::updateReflections()
{
    if (!m_reflectionsEnabled)
        return;
    GpuScope scope(m_profiler, "Reflections");

    // Probe cubemaps keep their layer while some probe uses them; new ones take free layers
    if (m_probesEnabled) {
        for (ProbeLayer& entry : m_probeLayers)
            entry.used = false;
        for (const ReflectionProbe& probe : m_probes) {
            auto it = std::find_if(m_probeLayers.begin(), m_probeLayers.end(),
                                   [&](const ProbeLayer& e) { return e.cubemap == probe.cubemap; });
            if (it == m_probeLayers.end()) {
                m_probeLayers.push_back({probe.cubemap, probe.version, 0, false, true});
                continue;
            }
            it->used = true;
            if (it->version != probe.version) {
                it->version = probe.version;
                it->filtered = false;
            }
        }
        std::erase_if(m_probeLayers, [](const ProbeLayer& e) { return !e.used; });
        std::vector<bool> taken(m_probeLayers.size() + 1, false);
        taken[0] = true;  // the sky
        for (const ProbeLayer& entry : m_probeLayers) {
            if (entry.layer > 0 && static_cast<std::size_t>(entry.layer) < taken.size())
                taken[static_cast<std::size_t>(entry.layer)] = true;
        }
        int layers = 1;
        for (ProbeLayer& entry : m_probeLayers) {
            if (entry.layer <= 0 || static_cast<std::size_t>(entry.layer) >= taken.size()) {
                const auto free = std::find(taken.begin(), taken.end(), false);
                entry.layer = static_cast<int>(free - taken.begin());
                *free = true;
                entry.filtered = false;
            }
            layers = std::max(layers, entry.layer + 1);
        }
        if (reserveReflectionLayers(layers)) {
            m_skyCaptureValid = false;
            for (ProbeLayer& entry : m_probeLayers)
                entry.filtered = false;
        }
    } else if (reserveReflectionLayers(1)) {
        m_skyCaptureValid = false;
    }

    if (!skyCaptureCurrent()) {
        captureSky();
        prefilterInto(m_skyCapture, 0);
    }
    if (!m_probesEnabled)
        return;
    for (ProbeLayer& entry : m_probeLayers) {
        if (!entry.filtered) {
            prefilterInto(entry.cubemap, entry.layer);
            entry.filtered = true;
        }
    }

    m_probeOrder.resize(m_probes.size());
    for (std::uint32_t i = 0; i < m_probeOrder.size(); ++i)
        m_probeOrder[i] = i;
    const auto volume = [](const ReflectionProbe& p) {
        const glm::vec3 size = glm::max(p.boxMax - p.boxMin, glm::vec3(0.0f));
        return size.x * size.y * size.z;
    };
    std::stable_sort(m_probeOrder.begin(), m_probeOrder.end(), [&](std::uint32_t a, std::uint32_t b) {
        const ReflectionProbe& pa = m_probes[a];
        const ReflectionProbe& pb = m_probes[b];
        if (pa.importance != pb.importance)
            return pa.importance > pb.importance;
        return volume(pa) < volume(pb);
    });
    m_gpuProbes.clear();
    for (const std::uint32_t index : m_probeOrder) {
        const ReflectionProbe& p = m_probes[index];
        const auto it = std::find_if(m_probeLayers.begin(), m_probeLayers.end(),
                                     [&](const ProbeLayer& e) { return e.cubemap == p.cubemap; });
        m_gpuProbes.push_back({glm::vec4(glm::min(p.boxMin, p.boxMax), static_cast<float>(it->layer)),
                               glm::vec4(glm::max(p.boxMin, p.boxMax), std::max(p.blendDistance, 0.0f)),
                               glm::vec4(p.position, p.boxProjection ? 1.0f : 0.0f),
                               glm::vec4(std::max(p.intensity, 0.0f), 0.0f, 0.0f, 0.0f)});
    }
    streamBuffer(m_probeSsbo, m_probeSsboBytes, m_gpuProbes.data(),
                 static_cast<GLsizeiptr>(m_gpuProbes.size() * sizeof(GpuReflectionProbe)));
}

CubemapData Renderer::captureCubemap(const glm::vec3& position, int size, float nearPlane, float farPlane)
{
    CubemapData cube;
    if (size <= 0)
        return cube;
    m_captureTarget.resize(size, size);
    if (!m_captureTarget.valid())
        return cube;
    const bool probes = m_probesEnabled;
    const float renderScale = m_renderScale;
    m_probesEnabled = false;
    m_renderScale = 1.0f;

    // Same format as the HDR target, so faces copy over as they are
    GLuint faces = 0;
    glGenTextures(1, &faces);
    glBindTexture(GL_TEXTURE_CUBE_MAP, faces);
    glTexStorage2D(GL_TEXTURE_CUBE_MAP, 1, GL_R11F_G11F_B10F, size, size);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

    const float n = std::max(nearPlane, 1e-3f);
    const glm::mat4 proj = glm::perspective(glm::radians(90.0f), 1.0f, n, std::max(farPlane, n * 2.0f));
    for (int face = 0; face < 6; ++face) {
        // Rows: the face's right (s), up (t) and back axes; a rotation for every face
        const glm::mat3 basis = cubeFaceBasis(face);
        const glm::mat3 rotation = glm::transpose(glm::mat3(basis[0], basis[1], -basis[2]));
        glm::mat4 view(rotation);
        view[3] = glm::vec4(-(rotation * position), 1.0f);
        render(ViewMatrices{view, proj}, m_captureTarget);
        glCopyImageSubData(m_captureTarget.hdrTexture(), GL_TEXTURE_2D, 0, 0, 0, 0, faces, GL_TEXTURE_CUBE_MAP, 0, 0, 0,
                           face, size, size, 1);
    }

    cube.size = size;
    glBindTexture(GL_TEXTURE_CUBE_MAP, faces);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    for (int face = 0; face < 6; ++face) {
        std::vector<float>& pixels = cube.faces[static_cast<std::size_t>(face)];
        pixels.resize(static_cast<std::size_t>(size) * size * 3);
        glGetTexImage(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGB, GL_FLOAT, pixels.data());
    }
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    glDeleteTextures(1, &faces);
    computeHemisphereAverages(cube);

    m_probesEnabled = probes;
    m_renderScale = renderScale;
    return cube;
}

void Renderer::setLightingUniforms(const Shader& shader, const glm::mat4& viewProj, const glm::vec4& eye,
                                   const glm::vec4& viewDepth, int width, int height, bool shadows) const
{
    Shader::setMat4(shader.uniformLocation("uViewProj"), viewProj);
    glUniform4fv(shader.uniformLocation("uEye"), 1, &eye.x);
    glUniform4fv(shader.uniformLocation("uViewDepth"), 1, &viewDepth.x);
    glUniform2f(shader.uniformLocation("uClusterTile"), static_cast<float>(LightClusters::X) / static_cast<float>(width),
                static_cast<float>(LightClusters::Y) / static_cast<float>(height));
    glUniform3fv(shader.uniformLocation("uClusterZ"), 1, &m_clusters.sliceParams().x);
    glUniform3fv(shader.uniformLocation("uSunDirection"), 1, &m_sunDirection.x);
    glUniform3fv(shader.uniformLocation("uSunRadiance"), 1, &m_sunRadiance.x);
    glUniform3fv(shader.uniformLocation("uSkyColor"), 1, &m_skyColor.x);
    glUniform3fv(shader.uniformLocation("uGroundColor"), 1, &m_groundColor.x);
    setShadowUniforms(shader, shadows);
}

void Renderer::setShadowUniforms(const Shader& shader, bool shadows) const
{
    const ShadowSettings& settings = m_shadowSettings;
    glUniform1i(shader.uniformLocation("uShadows"), shadows ? 1 : 0);
    glUniformMatrix3fv(shader.uniformLocation("uShadowRotation"), 1, GL_FALSE, glm::value_ptr(m_cascades.lightRotation));
    glUniform4fv(shader.uniformLocation("uCascadeScale"), MaxCascades, &m_cascades.scale[0].x);
    glUniform4fv(shader.uniformLocation("uCascadeOffset"), MaxCascades, &m_cascades.offset[0].x);
    glUniform4fv(shader.uniformLocation("uCascadeSplits"), 1, &m_cascades.splits.x);
    glUniform1i(shader.uniformLocation("uCascadeCount"), m_cascades.count);
    glUniform1f(shader.uniformLocation("uCascadeBlend"), std::clamp(settings.cascadeBlend, 0.0f, 0.5f));
    glUniform1i(shader.uniformLocation("uShadowFilter"), static_cast<int>(settings.filter));
    glUniform1f(shader.uniformLocation("uShadowDistance"), settings.distance);
    glUniform1i(shader.uniformLocation("uShowCascades"), settings.showCascades ? 1 : 0);
}

Renderer::ShadowSettings Renderer::ShadowSettings::preset(ShadowQuality quality)
{
    ShadowSettings s;
    switch (quality) {
    case ShadowQuality::Low:
        s.cascades = 2;
        s.size = 1024;
        s.distance = 30.0f;
        s.filter = ShadowFilter::Pcf3x3;
        break;
    case ShadowQuality::Medium:
        break;
    case ShadowQuality::High:
        s.cascades = 4;
        s.size = 2048;
        s.distance = 80.0f;
        s.filter = ShadowFilter::Pcf5x5;
        s.cascadeBlend = 0.1f;
        break;
    case ShadowQuality::Ultra:
        s.cascades = 4;
        s.size = 4096;
        s.distance = 150.0f;
        s.filter = ShadowFilter::Pcf7x7;
        s.cascadeBlend = 0.1f;
        break;
    }
    return s;
}

void Renderer::clearLights()
{
    m_lights.clear();
    m_sunRadiance = glm::vec3(0.0f);
    m_lightsDirty = true;
}

void Renderer::setDirectionalLight(const glm::vec3& direction, const glm::vec3& color, float intensity)
{
    m_sunDirection = glm::normalize(direction);
    m_sunRadiance = color * intensity;
}

void Renderer::addPointLight(const glm::vec3& position, const glm::vec3& color, float intensity, float range)
{
    const float r = std::max(range, 1e-3f);
    m_lights.push_back({glm::vec4(position, 1.0f / (r * r)), glm::vec4(color * intensity, 0.0f),
                        glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)});
    m_lightsDirty = true;
}

// Cone factor = saturate(cos(angle) * scale + offset): 0 at the outer angle, 1 inside the inner one
void Renderer::addSpotLight(const glm::vec3& position, const glm::vec3& direction, const glm::vec3& color,
                            float intensity, float range, float innerDeg, float outerDeg)
{
    const float r = std::max(range, 1e-3f);
    const float cosOuter = std::cos(glm::radians(std::clamp(outerDeg, 0.0f, 89.9f)));
    const float cosInner = std::cos(glm::radians(std::clamp(innerDeg, 0.0f, outerDeg)));
    const float scale = 1.0f / std::max(cosInner - cosOuter, 1e-4f);
    const float offset = -cosOuter * scale;
    m_lights.push_back({glm::vec4(position, 1.0f / (r * r)), glm::vec4(color * intensity, scale),
                        glm::vec4(glm::normalize(direction), offset)});
    m_lightsDirty = true;
}

void Renderer::uploadLights()
{
    streamBuffer(m_lightSsbo, m_lightSsboBytes, m_lights.data(),
                 static_cast<GLsizeiptr>(m_lights.size() * sizeof(LightData)));
}

void Renderer::uploadClusters()
{
    const auto& ranges = m_clusters.ranges();
    const auto& indices = m_clusters.indices();
    streamBuffer(m_clusterSsbo, m_clusterSsboBytes, ranges.data(),
                 static_cast<GLsizeiptr>(ranges.size() * sizeof(LightClusters::Range)));
    streamBuffer(m_clusterLightSsbo, m_clusterLightSsboBytes, indices.data(),
                 static_cast<GLsizeiptr>(indices.size() * sizeof(std::uint32_t)));
}

// Cascaded shadow maps. The first `distance` metres of the view are split into slices, closer
// ones shorter (a blend of uniform and logarithmic splits). Each cascade's orthographic box fits
// the bounding sphere of its slice: the radius doesn't change as the camera turns, and snapping
// the center to whole texels keeps shadow edges from shimmering as the camera moves.
void Renderer::renderShadowMap(const ViewMatrices& view)
{
    const ShadowSettings& settings = m_shadowSettings;
    const int count = std::clamp(settings.cascades, 1, MaxCascades);
    m_shadowMap.resize(settings.size, count);

    float zNear, zFar;
    clipPlanes(view.proj, zNear, zFar);
    const float shadowFar = std::clamp(settings.distance, zNear + 1e-3f, zFar);
    const float lambda = std::clamp(settings.splitLambda, 0.0f, 1.0f);
    const float blend = std::clamp(settings.cascadeBlend, 0.0f, 0.5f);
    // Log splits from a near plane this close would put almost nothing in the first cascade
    const float logNear = std::max(zNear, 0.05f);

    // Near and far corners of the view frustum, in world space
    const glm::mat4 invViewProj = glm::inverse(view.viewProj());
    glm::vec3 nearCorners[4], farCorners[4];
    for (int i = 0; i < 4; ++i) {
        const glm::vec2 xy(i & 1 ? 1.0f : -1.0f, i & 2 ? 1.0f : -1.0f);
        const glm::vec4 n = invViewProj * glm::vec4(xy, -1.0f, 1.0f);
        const glm::vec4 f = invViewProj * glm::vec4(xy, 1.0f, 1.0f);
        nearCorners[i] = glm::vec3(n) / n.w;
        farCorners[i] = glm::vec3(f) / f.w;
    }
    // Depth along the view is linear in the corner interpolation, perspective or not
    const auto corner = [&](int i, float depth) {
        return glm::mix(nearCorners[i], farCorners[i], (depth - zNear) / (zFar - zNear));
    };

    const glm::vec3 up = std::abs(m_sunDirection.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::mat4 lightView = glm::lookAt(glm::vec3(0.0f), -m_sunDirection, up);
    const glm::mat4 toUv = glm::translate(glm::mat4(1.0f), glm::vec3(0.5f)) * glm::scale(glm::mat4(1.0f), glm::vec3(0.5f));
    // Wider filters reach farther across the surface, so they need a larger normal offset
    static constexpr float NormalOffsetTexels[] = {1.5f, 2.0f, 2.5f};
    const float normalOffsetTexels = NormalOffsetTexels[static_cast<int>(settings.filter)];

    m_cascades = CascadeUniforms{};
    m_cascades.lightRotation = glm::mat3(lightView);
    m_cascades.count = count;
    m_cascades.splits = glm::vec4(std::numeric_limits<float>::max());

    float sliceStart = zNear, previousSplit = 0.0f;
    for (int cascade = 0; cascade < count; ++cascade) {
        const float k = static_cast<float>(cascade + 1) / static_cast<float>(count);
        const float logSplit = logNear * std::pow(shadowFar / logNear, k);
        const float uniformSplit = zNear + (shadowFar - zNear) * k;
        const float sliceEnd = cascade + 1 == count ? shadowFar : glm::mix(uniformSplit, logSplit, lambda);
        m_cascades.splits[cascade] = sliceEnd;

        // The slice reaches back over the previous cascade's blend band, which samples this one
        glm::vec3 corners[8];
        glm::vec3 center(0.0f);
        for (int i = 0; i < 4; ++i) {
            corners[i] = corner(i, sliceStart);
            corners[i + 4] = corner(i, sliceEnd);
            center += corners[i] + corners[i + 4];
        }
        center /= 8.0f;
        float radius = 0.0f;
        for (const glm::vec3& c : corners)
            radius = std::max(radius, glm::length(c - center));
        radius = std::ceil(radius * 16.0f) / 16.0f;  // float noise must not change the texel size

        glm::vec3 c = glm::vec3(lightView * glm::vec4(center, 1.0f));
        const float texel = 2.0f * radius / static_cast<float>(settings.size);
        c.x = std::floor(c.x / texel) * texel;
        c.y = std::floor(c.y / texel) * texel;
        // Casters up to a radius beyond the sphere keep depth precision; depth clamp flattens farther ones
        // onto the near plane, where they still cast
        const glm::mat4 lightProj = glm::ortho(c.x - radius, c.x + radius, c.y - radius, c.y + radius,
                                               -(c.z + 2.0f * radius), -(c.z - radius));
        // Orthographic and axis-aligned with the light: a scale and an offset per axis
        const glm::mat4 projToUv = toUv * lightProj;
        m_cascades.scale[cascade] = glm::vec4(projToUv[0][0], projToUv[1][1], projToUv[2][2], normalOffsetTexels * texel);
        m_cascades.offset[cascade] = glm::vec4(glm::vec3(projToUv[3]), 0.0f);

        const glm::mat4 lightViewProj = lightProj * lightView;
        cull(lightViewProj, true);  // before the bind: the GPU path dispatches a compute program
        m_shadowMap.bind(cascade);
        glViewport(0, 0, settings.size, settings.size);
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_CLAMP);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.5f, 2.0f);
        m_depthShader.use();
        Shader::setMat4(m_depthViewProjLocation, lightViewProj);
        drawScene(false);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_DEPTH_CLAMP);

        // Same band as lighting.glsl: the far `blend` of the range from the previous split (0 for the first)
        sliceStart = sliceEnd - blend * (sliceEnd - previousSplit);
        previousSplit = sliceEnd;
    }
}

// Counting sort by submesh, so each submesh's instances are contiguous and need one command.
// Highlighted instances go first in their group, so the mask pass draws just them.
void Renderer::uploadDraws()
{
    const std::size_t submeshCount = m_submeshes.size();
    const std::size_t count = m_instanceDraws.size();

    m_groupStart.assign(submeshCount + 1, 0);
    for (const std::uint32_t submesh : m_instanceSubmesh)
        ++m_groupStart[submesh + 1];
    for (std::size_t i = 1; i <= submeshCount; ++i)
        m_groupStart[i] += m_groupStart[i - 1];

    m_highlightCount = 0;
    m_highlightCursor.assign(m_groupStart.begin(), m_groupStart.end() - 1);
    for (std::size_t i = 0; i < count; ++i) {
        if (m_instanceDraws[i].highlight) {
            ++m_highlightCursor[m_instanceSubmesh[i]];
            ++m_highlightCount;
        }
    }
    m_groupCursor.assign(m_highlightCursor.begin(), m_highlightCursor.end());  // first plain slot
    std::copy(m_groupStart.begin(), m_groupStart.end() - 1, m_highlightCursor.begin());
    m_draws.resize(count);
    m_drawBoxes.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        std::vector<GLuint>& cursor = m_instanceDraws[i].highlight ? m_highlightCursor : m_groupCursor;
        const GLuint slot = cursor[m_instanceSubmesh[i]]++;
        m_draws[slot] = m_instanceDraws[i];
        m_drawBoxes[slot] = m_instanceBoxes[i];
    }
    // m_highlightCursor[s] now ends group s's highlighted slots
    for (const DrawData& draw : m_skinnedDraws)
        m_highlightCount += draw.highlight ? 1 : 0;
    m_draws.insert(m_draws.end(), m_skinnedDraws.begin(), m_skinnedDraws.end());
    // Transparent slots come last; culling never sees them, the transparent pass draws them by slot
    for (TransparentDraw& t : m_transparent) {
        t.slot = static_cast<GLuint>(m_draws.size());
        m_draws.push_back(t.draw);
        m_highlightCount += t.draw.highlight ? 1 : 0;
    }

    m_cullItems.clear();
    GLuint command = 0;
    for (std::size_t s = 0; s < submeshCount; ++s) {
        if (m_groupStart[s + 1] == m_groupStart[s])
            continue;
        for (GLuint slot = m_groupStart[s]; slot < m_groupStart[s + 1]; ++slot) {
            const WorldBox& box = m_drawBoxes[slot];
            m_cullItems.push_back({box.center, command, box.extent, slot < m_highlightCursor[s] ? 1u : 0u});
        }
        ++command;
    }
    for (std::size_t k = 0; k < m_skinnedDraws.size(); ++k) {
        const WorldBox& box = m_skinnedBoxes[k];
        m_cullItems.push_back({box.center, static_cast<GLuint>(k), box.extent,
                               2u | (m_skinnedDraws[k].highlight ? 1u : 0u)});
    }
    m_cullItemsDirty = true;

    const auto slots = static_cast<GLsizeiptr>(m_draws.size());
    // GPU culling writes highlighted ids to a second region after the static ones
    m_geometry.reserveDraws(2 * slots);
    m_skinned.reserveDraws(slots);
    while (m_drawSsboCapacity < slots)
        m_drawSsboCapacity *= 2;
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_drawSsbo);
    glBufferData(GL_SHADER_STORAGE_BUFFER, m_drawSsboCapacity * sizeof(DrawData), nullptr, GL_DYNAMIC_DRAW);
    glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, slots * sizeof(DrawData), m_draws.data());
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    m_cullValid = false;
}

// Gribb-Hartmann planes from the clip matrix; a box is out when it lies wholly behind one
void Renderer::cull(const glm::mat4& viewProj, bool clampNear)
{
    if (m_cullValid && m_cullClampNear == clampNear && m_culledViewProj == viewProj)
        return;
    m_cullValid = true;
    m_cullClampNear = clampNear;
    m_culledViewProj = viewProj;

    const glm::mat4 t = glm::transpose(viewProj);
    const glm::vec4 planes[6] = {t[3] + t[0], t[3] - t[0], t[3] + t[1], t[3] - t[1], t[3] - t[2], t[3] + t[2]};
    const int planeCount = m_culling == Culling::Off ? 0 : clampNear ? 5 : 6;
    if (m_culling == Culling::Gpu)
        cullGpu(planes, planeCount);
    else
        cullCpu(planes, planeCount);
}

// Visible static slots keep their order, so each group's highlighted ones still come first
void Renderer::cullCpu(const glm::vec4* planes, int planeCount)
{
    auto visible = [&](const WorldBox& box) {
        for (int p = 0; p < planeCount; ++p) {
            const glm::vec3 n(planes[p]);
            if (glm::dot(n, box.center) + planes[p].w + glm::dot(glm::abs(n), box.extent) < 0.0f)
                return false;
        }
        return true;
    };

    m_visibleIds.clear();
    m_indirect.clear();
    m_highlightIndirect.clear();
    for (std::size_t s = 0; s + 1 < m_groupStart.size(); ++s) {
        const auto base = static_cast<GLuint>(m_visibleIds.size());
        const GLuint highlightEnd = m_highlightCursor[s];
        for (GLuint slot = m_groupStart[s]; slot < highlightEnd; ++slot) {
            if (visible(m_drawBoxes[slot]))
                m_visibleIds.push_back(slot);
        }
        const GLuint highlighted = static_cast<GLuint>(m_visibleIds.size()) - base;
        for (GLuint slot = highlightEnd; slot < m_groupStart[s + 1]; ++slot) {
            if (visible(m_drawBoxes[slot]))
                m_visibleIds.push_back(slot);
        }
        const GLuint instances = static_cast<GLuint>(m_visibleIds.size()) - base;
        if (instances > 0)
            m_indirect.add(m_submeshes[s].range, instances, base);
        if (highlighted > 0)
            m_highlightIndirect.add(m_submeshes[s].range, highlighted, base);
    }
    m_geometry.uploadDrawIds(m_visibleIds);
    m_indirect.upload();
    m_highlightIndirect.upload();
    m_culledInstances = static_cast<GLsizeiptr>(m_visibleIds.size());

    // Skinned slots follow the static ones: one command each, its own output region, no remap
    const std::size_t staticCount = m_drawBoxes.size();
    m_skinnedIndirect.clear();
    m_skinnedHighlightIndirect.clear();
    for (std::size_t k = 0; k < m_skinnedDraws.size(); ++k) {
        if (!visible(m_skinnedBoxes[k]))
            continue;
        const auto slot = static_cast<GLuint>(staticCount + k);
        m_skinnedIndirect.add(m_skinnedRanges[k], 1, slot);
        if (m_skinnedDraws[k].highlight)
            m_skinnedHighlightIndirect.add(m_skinnedRanges[k], 1, slot);
        ++m_culledInstances;
    }
    m_skinnedIndirect.upload();
    m_skinnedHighlightIndirect.upload();
}

// Every non-empty group gets a command with no instances, reserving its group's slot range in the
// draw ids (highlighted: the same range after all static slots); cull.comp counts the visible ones in.
// The command count stays fixed, since drawing a GPU-written count needs GL 4.6.
void Renderer::cullGpu(const glm::vec4* planes, int planeCount)
{
    const auto staticCount = static_cast<GLuint>(m_drawBoxes.size());
    m_indirect.clear();
    m_highlightIndirect.clear();
    for (std::size_t s = 0; s + 1 < m_groupStart.size(); ++s) {
        if (m_groupStart[s + 1] == m_groupStart[s])
            continue;
        m_indirect.add(m_submeshes[s].range, 0, m_groupStart[s]);
        m_highlightIndirect.add(m_submeshes[s].range, 0, staticCount + m_groupStart[s]);
    }
    m_skinnedIndirect.clear();
    m_skinnedHighlightIndirect.clear();
    for (std::size_t k = 0; k < m_skinnedDraws.size(); ++k) {
        const auto slot = static_cast<GLuint>(staticCount + k);
        m_skinnedIndirect.add(m_skinnedRanges[k], 0, slot);
        m_skinnedHighlightIndirect.add(m_skinnedRanges[k], 0, slot);
    }
    m_indirect.upload();
    m_highlightIndirect.upload();
    m_skinnedIndirect.upload();
    m_skinnedHighlightIndirect.upload();
    m_geometry.uploadDrawIds({});
    m_culledInstances = -1;

    if (m_cullItems.empty())
        return;
    if (m_cullItemsDirty) {
        streamBuffer(m_cullItemSsbo, m_cullItemBytes, m_cullItems.data(),
                     static_cast<GLsizeiptr>(m_cullItems.size() * sizeof(CullItem)));
        m_cullItemsDirty = false;
    }

    GpuScope scope(m_profiler, "GPU cull");
    m_cullShader.use();
    glUniform4fv(m_cullPlanesLocation, 6, &planes[0].x);
    glUniform1i(m_cullPlaneCountLocation, planeCount);
    const auto count = static_cast<GLuint>(m_cullItems.size());
    glUniform1ui(m_cullItemCountLocation, count);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_cullItemSsbo);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_indirect.buffer());
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_highlightIndirect.buffer());
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_skinnedIndirect.buffer());
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_skinnedHighlightIndirect.buffer());
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, m_geometry.drawIdBuffer());
    // Mesa crocus on Haswell intermittently hangs the GPU on a compute dispatch queued after
    // 3D work in the same batch (seen even with an empty shader); a flush starts a new batch
    glFlush();
    glDispatchCompute((count + 63) / 64, 1, 1);
    glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
    for (GLuint binding = 0; binding <= 5; ++binding)
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, 0);
}

void Renderer::prepare()
{
    if (m_mipsDirty) {
        m_textures.generateMipmaps();
        m_mipsDirty = false;
    }
    if (m_drawsDirty) {
        GpuScope scope(m_profiler, "Upload draws");
        uploadDraws();
        m_drawsDirty = false;
    }
    if (m_lightsDirty) {
        uploadLights();
        m_lightsDirty = false;
    }
    if (m_materialsDirty) {
        streamBuffer(m_materialSsbo, m_materialSsboBytes, m_materials.data(),
                     static_cast<GLsizeiptr>(m_materials.size() * sizeof(GpuMaterial)));
        m_materialsDirty = false;
    }
}

void Renderer::drawScene(bool highlightedOnly) const
{
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_drawSsbo);
    m_geometry.bind();
    (highlightedOnly ? m_highlightIndirect : m_indirect).draw();
    if ((highlightedOnly ? m_skinnedHighlightIndirect : m_skinnedIndirect).size() > 0) {
        m_skinned.bind();
        (highlightedOnly ? m_skinnedHighlightIndirect : m_skinnedIndirect).draw();
    }
}

// Shadow map, optional depth prepass, lit scene into the HDR buffer, then one fullscreen pass:
// tonemap + FXAA + sRGB encode
void Renderer::render(const ViewMatrices& view, RenderTarget* target, int width, int height)
{
    prepare();
    updateReflections();
    RenderTarget* scene = target;
    if (!scene) {
        m_windowTarget.resize(width, height);
        scene = &m_windowTarget;
    }
    if (!scene->valid())
        return;
    scene->setSceneScale(m_renderScale);
    const int outputWidth = width, outputHeight = height;
    width = scene->sceneWidth();
    height = scene->sceneHeight();

    const bool shadows = m_shadowSettings.enabled && m_sunRadiance != glm::vec3(0.0f);
    if (shadows) {
        GpuScope scope(m_profiler, "Shadow map");
        renderShadowMap(view);
    }
    m_clusters.build(m_lights, view.view, view.proj);
    uploadClusters();

    const glm::mat4 viewProj = view.viewProj();
    const glm::vec4 viewDepth = -glm::vec4(view.view[0][2], view.view[1][2], view.view[2][2], view.view[3][2]);
    // Orthographic view rays are parallel: towards the camera along its +Z
    const glm::vec4 eye = isOrthographic(view.proj) ? glm::vec4(-glm::vec3(viewDepth), 0.0f)
                                                    : glm::vec4(glm::vec3(glm::inverse(view.view)[3]), 1.0f);

    cull(viewProj, false);
    m_statVisible = m_culledInstances;
    m_statDraws = m_indirect.size() + m_skinnedIndirect.size();
    m_statMultiDraws = (m_indirect.size() > 0 ? 1 : 0) + (m_skinnedIndirect.size() > 0 ? 1 : 0);

    scene->bindHdr();
    glViewport(0, 0, width, height);
    const glm::vec3 clear = !m_skyVisible                    ? glm::vec3(0.05f)
                            : m_skybox.type == SkyType::Color ? m_skybox.color * m_skybox.intensity
                                                              : glm::vec3(0.0f);
    glClearColor(clear.r, clear.g, clear.b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (m_depthPrepass) {
        GpuScope scope(m_profiler, "Depth prepass");
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        m_depthShader.use();
        Shader::setMat4(m_depthViewProjLocation, viewProj);
        drawScene(false);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        // Same vertex shader with invariant gl_Position, so the lit pass hits the exact same depths
        glDepthFunc(GL_EQUAL);
        glDepthMask(GL_FALSE);
    }

    {
        GpuScope scope(m_profiler, "Lit pass");
        m_shader.use();
        Shader::setMat4(m_viewProjLocation, viewProj);
        glUniform4fv(m_eyeLocation, 1, &eye.x);
        glUniform4fv(m_viewDepthLocation, 1, &viewDepth.x);
        glUniform2f(m_clusterTileLocation, static_cast<float>(LightClusters::X) / static_cast<float>(width),
                    static_cast<float>(LightClusters::Y) / static_cast<float>(height));
        glUniform3fv(m_clusterZLocation, 1, &m_clusters.sliceParams().x);
        glUniform3fv(m_sunDirectionLocation, 1, &m_sunDirection.x);
        glUniform3fv(m_sunRadianceLocation, 1, &m_sunRadiance.x);
        glUniform3fv(m_skyColorLocation, 1, &m_skyColor.x);
        glUniform3fv(m_groundColorLocation, 1, &m_groundColor.x);
        setShadowUniforms(m_shader, shadows);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_lightSsbo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_clusterSsbo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_clusterLightSsbo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_materialSsbo);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, m_probeSsbo);
        glUniform1i(m_reflectionsEnabledLocation, m_reflectionsEnabled ? 1 : 0);
        glUniform1i(m_probeCountLocation, m_probesEnabled ? static_cast<GLint>(m_gpuProbes.size()) : 0);
        glUniform1f(m_reflectionMaxLodLocation, static_cast<float>(m_reflectionLevels - 1));
        glUniform1f(m_skyReflectionIntensityLocation, m_skybox.reflectionIntensity);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_CUBE_MAP_ARRAY, m_reflectionArray);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D_ARRAY, m_shadowMap.texture());
        m_textures.bind(0);
        drawScene(false);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
    }

    if (m_skyVisible) {
        GpuScope scope(m_profiler, "Skybox");
        drawSky(view);
    }

    orderTransparent(viewProj);
    m_statTransparent = m_transparentOrder.size();
    if (!m_transparentOrder.empty()) {
        GpuScope scope(m_profiler, "Transparent");
        // The lit pass left the program, its uniforms, buffers and textures bound
        m_shader.use();
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        drawTransparent(m_drawLocation, false, true);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    if (!m_sprites.empty()) {
        GpuScope scope(m_profiler, "Sprites");
        buildSprites(&viewDepth);
        m_spriteShader.use();
        setLightingUniforms(m_spriteShader, viewProj, eye, viewDepth, width, height, shadows);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        drawSprites();
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    // Outline mask, gizmos and grid depth-test against the display's depth
    if (target)
        target->resolveDepth();

    {
        GpuScope scope(m_profiler, "Tonemap");
        if (target)
            target->bind();
        else
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, outputWidth, outputHeight);
        // Only the scene is sRGB-encoded; UI drawn afterwards already has sRGB colors
        glEnable(GL_FRAMEBUFFER_SRGB);
        glDisable(GL_DEPTH_TEST);
        glBindVertexArray(m_emptyVao);
        m_tonemapShader.use();
        glUniform1f(m_exposureLocation, m_post.exposure);
        glUniform1i(m_tonemapperLocation, static_cast<int>(m_post.tonemapper));
        glUniform1i(m_fxaaLocation, m_post.fxaa ? 1 : 0);
        glUniform2f(m_tonemapOutputLocation, 1.0f / static_cast<float>(outputWidth),
                    1.0f / static_cast<float>(outputHeight));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, scene->hdrTexture());
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindVertexArray(0);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_FRAMEBUFFER_SRGB);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::renderPreview(ModelId model, MaterialId material, RenderTarget& target, const glm::vec3& from)
{
    if (model >= m_models.size() || !target.valid())
        return;

    m_previewSubmesh.clear();
    m_previewDraws.clear();
    m_previewLights.clear();
    m_instanceSubmesh.swap(m_previewSubmesh);
    m_instanceDraws.swap(m_previewDraws);
    m_previewBoxes.clear();
    m_instanceBoxes.swap(m_previewBoxes);
    m_previewSkinnedBoxes.clear();
    m_skinnedBoxes.swap(m_previewSkinnedBoxes);
    const GLsizeiptr statVisible = m_statVisible;
    const GLsizei statDraws = m_statDraws;
    const int statMultiDraws = m_statMultiDraws;
    const std::size_t statTransparent = m_statTransparent;
    m_previewSkinnedRanges.clear();
    m_previewSkinnedDraws.clear();
    m_skinnedRanges.swap(m_previewSkinnedRanges);
    m_skinnedDraws.swap(m_previewSkinnedDraws);
    m_previewTransparent.clear();
    m_transparent.swap(m_previewTransparent);
    m_lights.swap(m_previewLights);
    m_previewSprites.clear();
    m_sprites.swap(m_previewSprites);
    const glm::vec3 sunDirection = m_sunDirection, sunRadiance = m_sunRadiance;
    const glm::vec3 sky = m_skyColor, ground = m_groundColor;
    Skybox skybox = std::move(m_skybox);
    const PostProcessSettings post = m_post;
    const float renderScale = m_renderScale;
    const bool shadows = m_shadowSettings.enabled, prepass = m_depthPrepass;
    const bool reflections = m_reflectionsEnabled;
    m_reflectionsEnabled = false;

    const glm::vec3 back = glm::normalize(from);
    const glm::vec3 side = glm::normalize(glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), back));
    m_sunDirection = glm::normalize(back + side * -0.8f + glm::vec3(0.0f, 1.2f, 0.0f));  // key light, upper left
    m_sunRadiance = glm::vec3(2.6f);
    m_skyColor = glm::vec3(0.40f, 0.42f, 0.48f);
    m_groundColor = glm::vec3(0.12f, 0.11f, 0.10f);
    m_skybox = Skybox{};
    m_skybox.color = glm::vec3(0.028f);
    m_post = PostProcessSettings{};
    m_renderScale = 1.0f;
    m_shadowSettings.enabled = false;
    m_depthPrepass = false;
    m_lightsDirty = true;

    addInstance(model, glm::mat4(1.0f), PickBuffer::NoId, false, material);

    const Bounds& bounds = m_models[model].bounds;
    const glm::vec3 center = (bounds.min + bounds.max) * 0.5f;
    const float radius = std::max(glm::length(bounds.max - bounds.min) * 0.5f, 1e-3f);
    constexpr float fov = glm::radians(30.0f);
    const float distance = radius / std::sin(fov * 0.5f);
    const glm::vec3 eye = center + back * distance;
    const ViewMatrices view{glm::lookAt(eye, center, glm::vec3(0.0f, 1.0f, 0.0f)),
                            glm::perspective(fov, static_cast<float>(target.width()) / static_cast<float>(target.height()),
                                             std::max(distance - radius * 1.5f, distance * 0.01f), distance + radius * 1.5f)};
    render(view, &target, target.width(), target.height());

    m_instanceSubmesh.swap(m_previewSubmesh);
    m_instanceDraws.swap(m_previewDraws);
    m_instanceBoxes.swap(m_previewBoxes);
    m_skinnedBoxes.swap(m_previewSkinnedBoxes);
    m_statVisible = statVisible;
    m_statDraws = statDraws;
    m_statMultiDraws = statMultiDraws;
    m_statTransparent = statTransparent;
    m_skinnedRanges.swap(m_previewSkinnedRanges);
    m_skinnedDraws.swap(m_previewSkinnedDraws);
    m_transparent.swap(m_previewTransparent);
    m_lights.swap(m_previewLights);
    m_sprites.swap(m_previewSprites);
    m_sunDirection = sunDirection;
    m_sunRadiance = sunRadiance;
    m_skyColor = sky;
    m_groundColor = ground;
    m_skybox = std::move(skybox);
    m_post = post;
    m_renderScale = renderScale;
    m_shadowSettings.enabled = shadows;
    m_depthPrepass = prepass;
    m_reflectionsEnabled = reflections;
    m_drawsDirty = true;
    m_lightsDirty = true;
}

void Renderer::renderIds(const glm::mat4& viewProj, const PickBuffer& target)
{
    prepare();
    cull(viewProj, false);
    target.bind();
    glViewport(0, 0, target.width(), target.height());
    target.clear();
    m_pickShader.use();
    Shader::setMat4(m_pickViewProjLocation, viewProj);
    drawScene(false);
    // Picked like opaque ones: they write the pick buffer's depth, the nearest surface wins
    orderTransparent(viewProj);
    drawTransparent(m_pickDrawLocation, false, false);
    if (!m_sprites.empty()) {
        buildSprites(nullptr);
        m_spritePickShader.use();
        Shader::setMat4(m_spritePickShader.uniformLocation("uViewProj"), viewProj);
        drawSprites();
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::renderMask(const glm::mat4& viewProj, const RenderTarget& target, OutlineMask& mask)
{
    prepare();
    cull(viewProj, false);
    mask.resize(target);
    if (!mask.valid())
        return;
    mask.bindMask();
    glViewport(0, 0, mask.width(), mask.height());
    const GLfloat zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    glClearBufferfv(GL_COLOR, 0, zero);
    if (!hasHighlight()) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return;
    }
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    m_maskShader.use();
    Shader::setMat4(m_maskViewProjLocation, viewProj);
    drawScene(true);
    orderTransparent(viewProj);
    drawTransparent(m_maskDrawLocation, true, false);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// Separable box dilation: a horizontal pass into the mask's second texture, then vertical onto target
void Renderer::drawOutline(const RenderTarget& target, const OutlineMask& mask, const glm::vec4& color, int width)
{
    if (!hasHighlight() || !mask.valid())
        return;
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(m_emptyVao);

    mask.bindDilated();
    glViewport(0, 0, mask.width(), mask.height());
    m_dilateShader.use();
    glUniform1i(m_dilateWidthLocation, width);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, mask.maskTexture());
    glDrawArrays(GL_TRIANGLES, 0, 3);

    target.bind();
    glViewport(0, 0, target.width(), target.height());
    glEnable(GL_FRAMEBUFFER_SRGB);
    m_outlineShader.use();
    glUniform4fv(m_outlineColorLocation, 1, &color.x);
    glUniform1i(m_outlineWidthLocation, width);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, mask.dilatedTexture());
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);

    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::drawGrid(const RenderTarget& target, const ViewMatrices& view)
{
    if (!target.valid())
        return;
    const glm::mat4 viewProj = view.viewProj();
    const glm::vec3 camera(glm::inverse(view.view)[3]);
    target.bind();
    glViewport(0, 0, target.width(), target.height());
    glEnable(GL_FRAMEBUFFER_SRGB);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glBindVertexArray(m_emptyVao);
    m_gridShader.use();
    Shader::setMat4(m_gridShader.uniformLocation("uViewProj"), viewProj);
    Shader::setMat4(m_gridShader.uniformLocation("uInvViewProj"), glm::inverse(viewProj));
    glUniform2f(m_gridShader.uniformLocation("uInvSize"), 1.0f / static_cast<float>(target.width()),
                1.0f / static_cast<float>(target.height()));
    glUniform3fv(m_gridShader.uniformLocation("uCameraPos"), 1, &camera.x);
    // Higher up, the grid reaches farther
    glUniform1f(m_gridShader.uniformLocation("uFadeDistance"), std::max(60.0f, 12.0f * std::abs(camera.y)));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Renderer::reloadShaders()
{
    const bool mesh = m_shader.reload();
    const bool pick = m_pickShader.reload();
    const bool mask = m_maskShader.reload();
    const bool dilate = m_dilateShader.reload();
    const bool outline = m_outlineShader.reload();
    const bool tonemap = m_tonemapShader.reload();
    m_gridShader.reload();
    const bool depth = m_depthShader.reload();
    const bool cull = m_cullShader.reload();
    m_skinShader.reload();
    m_skyProceduralShader.reload();
    m_skyCubemapShader.reload();
    for (auto& [path, shader] : m_customSkyShaders)
        shader->reload();
    const bool prefilter = m_prefilterShader.reload();
    m_skyCaptureValid = false;
    for (ProbeLayer& entry : m_probeLayers)
        entry.filtered = false;
    if (mesh || pick || mask || dilate || outline || tonemap || depth || cull || prefilter)
        onShadersLoaded();
}

void Renderer::pollShaderChanges()
{
    if (!m_shaderAutoReload)
        return;
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastShaderPoll < std::chrono::milliseconds(500))
        return;
    m_lastShaderPoll = now;
    const bool mesh = m_shader.reloadIfChanged();
    const bool pick = m_pickShader.reloadIfChanged();
    const bool mask = m_maskShader.reloadIfChanged();
    const bool dilate = m_dilateShader.reloadIfChanged();
    const bool outline = m_outlineShader.reloadIfChanged();
    const bool tonemap = m_tonemapShader.reloadIfChanged();
    if (m_gridShader.reloadIfChanged())
        std::printf("Grid shader reloaded\n");
    const bool depth = m_depthShader.reloadIfChanged();
    const bool cull = m_cullShader.reloadIfChanged();
    const bool skin = m_skinShader.reloadIfChanged();
    const bool sprite = m_spriteShader.reloadIfChanged() | m_spritePickShader.reloadIfChanged();
    if (sprite)
        std::printf("Sprite shaders reloaded\n");
    bool sky = m_skyProceduralShader.reloadIfChanged() | m_skyCubemapShader.reloadIfChanged();
    for (auto& [path, shader] : m_customSkyShaders)
        sky = shader->reloadIfChanged() || sky;
    if (sky) {
        m_skyCaptureValid = false;
        std::printf("Skybox shaders reloaded\n");
    }
    if (m_prefilterShader.reloadIfChanged()) {
        onShadersLoaded();
        m_skyCaptureValid = false;
        for (ProbeLayer& entry : m_probeLayers)
            entry.filtered = false;
        std::printf("Reflection prefilter reloaded\n");
    }
    if (skin) {
        for (Skin& s : m_skins)
            s.dirty = s.model != InvalidModel;
        std::printf("Skinning shader reloaded\n");
    }
    if (mesh || pick || mask || dilate || outline || tonemap || depth || cull) {
        onShadersLoaded();
        std::printf("Shaders reloaded\n");
    }
}

Renderer::Stats Renderer::stats() const
{
    Stats s{};
    s.vertices = m_geometry.vertexCount();
    s.vertexCapacity = m_geometry.vertexCapacity();
    s.indices = m_geometry.indexCount();
    s.indexCapacity = m_geometry.indexCapacity();
    s.instances = static_cast<GLsizeiptr>(m_draws.size());
    s.visibleInstances = m_statVisible;
    s.commands = m_statDraws;
    s.multiDrawCalls = m_statMultiDraws;
    s.transparentCalls = m_statTransparent * 2;  // back faces, then front faces
    s.commandCapacity = m_indirect.capacity();
    s.textureLayers = m_textures.layerCount();
    s.textureLayerCapacity = m_textures.layerCapacity();
    s.textureSize = m_textures.layerSize();
    s.models = m_models.size();
    s.materials = m_materials.size();
    s.lights = m_lights.size();
    s.clusterRefs = m_clusters.indices().size();
    s.skins = m_skins.size() - m_freeSkins.size();
    s.transparent = m_transparent.size();
    s.visibleTransparent = m_statTransparent;
    s.skinnedVertices = m_skinned.outputVertexCount();
    s.skinnedThisFrame = m_skinnedVerticesLastFrame;
    s.reflectionProbes = m_probes.size();
    s.reflectionLayers = 1 + static_cast<int>(m_probeLayers.size());
    s.reflectionLayerCapacity = m_reflectionCapacity;
    s.reflectionSize = m_reflectionSize;
    return s;
}
