#include "FbxLoader.h"

#include "engine/anim/Pose.h"
#include "engine/core/Paths.h"

#include <ufbx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <set>
#include <unordered_map>

static glm::mat4 toGlm(const ufbx_matrix& m)
{
    return glm::mat4(
        glm::vec4(m.cols[0].x, m.cols[0].y, m.cols[0].z, 0.0f),
        glm::vec4(m.cols[1].x, m.cols[1].y, m.cols[1].z, 0.0f),
        glm::vec4(m.cols[2].x, m.cols[2].y, m.cols[2].z, 0.0f),
        glm::vec4(m.cols[3].x, m.cols[3].y, m.cols[3].z, 1.0f));
}

static JointTrs toTrs(const ufbx_transform& t)
{
    JointTrs trs;
    trs.t = glm::vec3(t.translation.x, t.translation.y, t.translation.z);
    trs.r = glm::normalize(glm::quat(static_cast<float>(t.rotation.w), static_cast<float>(t.rotation.x),
                                     static_cast<float>(t.rotation.y), static_cast<float>(t.rotation.z)));
    trs.s = glm::vec3(t.scale.x, t.scale.y, t.scale.z);
    return trs;
}

static std::string toString(const ufbx_string& s)
{
    return std::string(s.data, s.length);
}

// The file the image was read from (empty for embedded content) and the image itself
static std::optional<ImageData> loadTexture(const ufbx_texture& texture, const std::string& fbxPath, std::string& file)
{
    file.clear();
    if (texture.content.size > 0)
        return loadImageFromMemory(static_cast<const unsigned char*>(texture.content.data), texture.content.size);

    if (texture.relative_filename.length > 0) {
        std::string relative = toString(texture.relative_filename);
        std::replace(relative.begin(), relative.end(), '\\', '/');
        if (std::optional<ImageData> image = loadImage(directoryOf(fbxPath) + relative)) {
            file = directoryOf(fbxPath) + relative;
            return image;
        }
    }
    if (texture.absolute_filename.length > 0) {
        const std::string absolute = toString(texture.absolute_filename);
        if (std::optional<ImageData> image = loadImage(absolute)) {
            file = absolute;
            return image;
        }
    }
    return std::nullopt;
}

static const ufbx_texture* baseColorTexture(const ufbx_material* material)
{
    if (!material)
        return nullptr;
    if (material->pbr.base_color.texture)
        return material->pbr.base_color.texture;
    return material->fbx.diffuse_color.texture;
}

// FBX colors are authored in sRGB
static float srgbToLinear(ufbx_real c)
{
    const float f = static_cast<float>(c);
    return f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f);
}

static glm::vec3 linearColor(const ufbx_vec3& c)
{
    return {srgbToLinear(c.x), srgbToLinear(c.y), srgbToLinear(c.z)};
}

namespace {

class FbxBuilder
{
private:
    const ufbx_scene* m_scene;
    const std::string& m_path;
    std::unordered_map<const ufbx_texture*, int> m_textureSlots;  // -1 = failed to load
    std::unordered_map<const ufbx_material*, int> m_materialSlots;
    std::unordered_map<const ufbx_node*, int> m_nodeJoint;
    std::vector<const ufbx_node*> m_jointNodes;
    std::vector<Affine> m_defaultWorld;  // each joint's world transform in the file's default pose
    ModelData m_model;

    int textureFor(const ufbx_texture* texture)
    {
        auto [it, added] = m_textureSlots.try_emplace(texture, -1);
        if (!added)
            return it->second;
        TextureSource source;
        if (std::optional<ImageData> image = loadTexture(*texture, m_path, source.file)) {
            source.name = toString(texture->name);
            if (source.name.empty() && !source.file.empty())
                source.name = std::filesystem::path(source.file).filename().string();
            if (source.name.empty())
                source.name = "Texture " + std::to_string(m_model.textures.size());
            it->second = static_cast<int>(m_model.textures.size());
            m_model.textures.push_back(std::move(*image));
            m_model.textureSources.push_back(std::move(source));
        }
        return it->second;
    }

    // ufbx maps the classic FBX shading models (Phong, Lambert) onto its pbr values too
    MaterialData materialData(const ufbx_material& material)
    {
        MaterialData data;
        data.name = toString(material.name);
        if (data.name.empty())
            data.name = "Material " + std::to_string(m_model.materials.size());
        if (const ufbx_texture* texture = baseColorTexture(&material))
            data.texture = textureFor(texture);
        if (data.texture < 0) {
            const ufbx_material_map& map = material.pbr.base_color.has_value ? material.pbr.base_color
                                                                             : material.fbx.diffuse_color;
            if (map.has_value)
                data.baseColor = glm::vec4(linearColor(map.value_vec3), 1.0f);
        }
        if (material.pbr.metalness.has_value && !material.pbr.metalness.texture)
            data.metallic = std::clamp(static_cast<float>(material.pbr.metalness.value_real), 0.0f, 1.0f);
        if (material.pbr.roughness.has_value && !material.pbr.roughness.texture)
            data.smoothness = 1.0f - std::clamp(static_cast<float>(material.pbr.roughness.value_real), 0.0f, 1.0f);
        if (material.pbr.emission_color.has_value && !material.pbr.emission_color.texture) {
            const float factor =
                material.pbr.emission_factor.has_value ? static_cast<float>(material.pbr.emission_factor.value_real) : 1.0f;
            data.emission = linearColor(material.pbr.emission_color.value_vec3) * std::max(factor, 0.0f);
        }
        if (material.pbr.opacity.has_value && !material.pbr.opacity.texture) {
            const float opacity = std::clamp(static_cast<float>(material.pbr.opacity.value_real), 0.0f, 1.0f);
            if (opacity < 0.999f) {
                data.baseColor.a = opacity;
                data.transparent = true;
            }
        }
        return data;
    }

    int materialFor(const ufbx_material* material)
    {
        if (!material)
            return -1;
        auto [slot, inserted] = m_materialSlots.try_emplace(material, -1);
        if (inserted) {
            slot->second = static_cast<int>(m_model.materials.size());
            m_model.materials.push_back(materialData(*material));
        }
        return slot->second;
    }

    void addJoints(const ufbx_node* node, const std::set<const ufbx_node*>& used, int parent, SkeletonData& s)
    {
        int self = parent;
        if (used.contains(node)) {
            self = static_cast<int>(s.parents.size());
            m_nodeJoint[node] = self;
            m_jointNodes.push_back(node);
            s.parents.push_back(static_cast<std::int16_t>(parent));
            s.bindLocal.push_back(toTrs(node->local_transform));
            std::string name = toString(node->name);
            s.names.push_back(name.empty() ? "joint" + std::to_string(self) : name);
        }
        for (const ufbx_node* child : node->children)
            addJoints(child, used, self, s);
    }

    // The nearest joint at or above node; -1 if none
    int jointAbove(const ufbx_node* node) const
    {
        for (; node; node = node->parent) {
            if (const auto it = m_nodeJoint.find(node); it != m_nodeJoint.end())
                return it->second;
        }
        return -1;
    }

    // Every skin's bones and their ancestors, depth first so parents come first. A file without
    // meshes (animation only) gets every bone and its ancestors.
    void buildSkeleton()
    {
        std::set<const ufbx_node*> used;
        for (const ufbx_skin_deformer* skin : m_scene->skin_deformers) {
            for (const ufbx_skin_cluster* cluster : skin->clusters) {
                for (const ufbx_node* n = cluster->bone_node; n && !n->is_root; n = n->parent)
                    used.insert(n);
            }
        }
        if (used.empty() && m_scene->meshes.count == 0 && m_scene->anim_stacks.count > 0) {
            for (const ufbx_node* node : m_scene->nodes) {
                if (!node->bone)
                    continue;
                for (const ufbx_node* n = node; n && !n->is_root; n = n->parent)
                    used.insert(n);
            }
        }
        if (used.empty())
            return;

        SkeletonData s;
        for (const ufbx_node* child : m_scene->root_node->children)
            addJoints(child, used, -1, s);
        const std::size_t count = s.parents.size();
        if (count > MaxSkinJoints) {
            std::fprintf(stderr, "Error: %s has %zu joints, skins support at most %zu; loaded without skinning\n",
                         m_path.c_str(), count, MaxSkinJoints);
            m_nodeJoint.clear();
            m_jointNodes.clear();
            return;
        }

        // Bind pose: the clusters' bind matrices where there are some; other joints keep their
        // default local transform under their parent's bind pose
        std::vector<glm::mat4> bindWorld(count);
        std::vector<char> clustered(count, 0);
        for (const ufbx_skin_deformer* skin : m_scene->skin_deformers) {
            for (const ufbx_skin_cluster* cluster : skin->clusters) {
                const auto it = cluster->bone_node ? m_nodeJoint.find(cluster->bone_node) : m_nodeJoint.end();
                if (it == m_nodeJoint.end() || clustered[static_cast<std::size_t>(it->second)])
                    continue;
                bindWorld[static_cast<std::size_t>(it->second)] = toGlm(cluster->bind_to_world);
                clustered[static_cast<std::size_t>(it->second)] = 1;
            }
        }
        m_defaultWorld.resize(count);
        for (std::size_t j = 0; j < count; ++j) {
            const glm::mat4 defaultWorld = toGlm(m_jointNodes[j]->node_to_world);
            m_defaultWorld[j] = Affine::fromMat4(defaultWorld);
            const int parent = s.parents[j];
            const glm::mat4 parentBind = parent >= 0 ? bindWorld[static_cast<std::size_t>(parent)] : glm::mat4(1.0f);
            if (!clustered[j]) {
                const glm::mat4 parentDefault =
                    parent >= 0 ? m_defaultWorld[static_cast<std::size_t>(parent)].toMat4() : glm::mat4(1.0f);
                bindWorld[j] = parentBind * glm::inverse(parentDefault) * defaultWorld;
            }
            s.bindLocal[j] = decompose(Affine::fromMat4(glm::inverse(parentBind) * bindWorld[j]));
        }

        s.bindModel.resize(count);
        Pose bind;
        bind.setBind(s);
        localToModel(s, bind, s.bindModel);
        for (const std::string& name : s.names)
            s.nameHashes.push_back(jointNameHash(name));
        s.inverseBind.resize(count);
        for (std::size_t j = 0; j < count; ++j)
            s.inverseBind[j] = Affine::fromMat4(glm::inverse(s.bindModel[j].toMat4()));
        m_model.skeleton = std::move(s);
    }

    void addMesh(const ufbx_node& node)
    {
        const ufbx_mesh* mesh = node.mesh;
        const ufbx_skin_deformer* skin =
            m_model.skeleton && mesh->skin_deformers.count > 0 && mesh->skin_deformers.data[0]->clusters.count > 0
                ? mesh->skin_deformers.data[0]
                : nullptr;
        // Skinned vertices are stored in their bind pose, in model space. A mesh under a joint
        // without a skin of its own follows that joint rigidly, as glTF's do.
        const int rigidJoint = skin ? -1 : jointAbove(&node);
        glm::mat4 toModel = toGlm(node.geometry_to_world);
        std::vector<std::uint32_t> clusterJoint;
        if (skin) {
            const ufbx_skin_cluster* first = skin->clusters.data[0];
            toModel = toGlm(first->bind_to_world) * toGlm(first->geometry_to_bone);
            for (const ufbx_skin_cluster* cluster : skin->clusters) {
                const auto it = cluster->bone_node ? m_nodeJoint.find(cluster->bone_node) : m_nodeJoint.end();
                clusterJoint.push_back(it == m_nodeJoint.end() ? 0u : static_cast<std::uint32_t>(it->second));
            }
        } else if (rigidJoint >= 0) {
            // palette * v must give the joint's motion applied to the default-pose vertex
            const auto j = static_cast<std::size_t>(rigidJoint);
            const SkeletonData& s = *m_model.skeleton;
            toModel = glm::inverse(s.inverseBind[j].toMat4()) * glm::inverse(m_defaultWorld[j].toMat4()) * toModel;
        }
        const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(toModel)));
        const bool skinned = skin || rigidJoint >= 0;
        std::vector<std::uint32_t> triangle(mesh->max_face_triangles * 3);
        const std::string nodeName = toString(node.name).empty() ? toString(mesh->name) : toString(node.name);
        const bool split = mesh->material_parts.count > 1;

        for (const ufbx_mesh_part& part : mesh->material_parts) {
            if (part.num_triangles == 0)
                continue;

            std::vector<Vertex> vertices;
            std::vector<glm::u8vec4> joints, weights;
            vertices.reserve(part.num_triangles * 3);
            for (std::uint32_t faceIndex : part.face_indices) {
                const std::uint32_t count = ufbx_triangulate_face(triangle.data(), triangle.size(), mesh,
                                                                  mesh->faces.data[faceIndex]);
                for (std::uint32_t i = 0; i < count * 3; ++i) {
                    const std::uint32_t index = triangle[i];
                    Vertex v{};
                    const ufbx_vec3 p = ufbx_get_vertex_vec3(&mesh->vertex_position, index);
                    v.position = glm::vec3(toModel * glm::vec4(p.x, p.y, p.z, 1.0f));
                    if (mesh->vertex_normal.exists) {
                        const ufbx_vec3 n = ufbx_get_vertex_vec3(&mesh->vertex_normal, index);
                        const glm::vec3 normal = normalMatrix * glm::vec3(n.x, n.y, n.z);
                        v.normal = glm::length(normal) > 1e-12f ? glm::normalize(normal) : glm::vec3(0.0f, 1.0f, 0.0f);
                    }
                    if (mesh->vertex_uv.exists) {
                        const ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, index);
                        v.uv = glm::vec2(uv.x, 1.0f - uv.y);  // FBX has V up, images are top row first
                    }
                    vertices.push_back(v);
                    if (skin) {
                        std::uint32_t js[8] = {};
                        float ws[8] = {};
                        int n = 0;
                        const std::uint32_t vertex = mesh->vertex_indices.data[index];
                        if (vertex < skin->vertices.count) {
                            const ufbx_skin_vertex& sv = skin->vertices.data[vertex];
                            for (std::uint32_t w = 0; w < sv.num_weights && n < 8; ++w) {
                                const ufbx_skin_weight& weight = skin->weights.data[sv.weight_begin + w];
                                js[n] = weight.cluster_index < clusterJoint.size() ? clusterJoint[weight.cluster_index] : 0u;
                                ws[n] = static_cast<float>(weight.weight);
                                ++n;
                            }
                        }
                        glm::u8vec4 j, w;
                        quantizeInfluences(js, ws, n, j, w);
                        joints.push_back(j);
                        weights.push_back(w);
                    } else if (rigidJoint >= 0) {
                        joints.emplace_back(static_cast<std::uint8_t>(rigidJoint), 0, 0, 0);
                        weights.emplace_back(255, 0, 0, 0);
                    }
                }
            }

            MeshData out;
            out.indices.resize(vertices.size());
            std::vector<ufbx_vertex_stream> streams{{vertices.data(), vertices.size(), sizeof(Vertex)}};
            if (skinned) {
                streams.push_back({joints.data(), joints.size(), sizeof(glm::u8vec4)});
                streams.push_back({weights.data(), weights.size(), sizeof(glm::u8vec4)});
            }
            ufbx_error error;
            const std::size_t unique = ufbx_generate_indices(streams.data(), streams.size(), out.indices.data(),
                                                             out.indices.size(), nullptr, &error);
            if (error.type != UFBX_ERROR_NONE) {
                std::fprintf(stderr, "Failed to index mesh in %s: %s\n", m_path.c_str(), error.description.data);
                continue;
            }
            vertices.resize(unique);
            out.vertices = std::move(vertices);
            if (skinned) {
                joints.resize(unique);
                weights.resize(unique);
                out.joints = std::move(joints);
                out.weights = std::move(weights);
            }

            const ufbx_material* material = part.index < mesh->materials.count ? mesh->materials.data[part.index] : nullptr;
            out.material = materialFor(material);
            out.name = nodeName;
            if (split && out.material >= 0)
                out.name += " [" + m_model.materials[static_cast<std::size_t>(out.material)].name + "]";
            m_model.meshes.push_back(std::move(out));
        }
    }

    // Resampled at ClipData::DefaultRate from ufbx's evaluation of each joint's local transform
    ClipData buildClip(const ufbx_anim_stack& stack, std::string name) const
    {
        const SkeletonData& skeleton = *m_model.skeleton;
        ClipData clip;
        clip.name = std::move(name);
        clip.duration = static_cast<float>(std::max(stack.time_end - stack.time_begin, 0.0));
        clip.frameCount = static_cast<std::uint32_t>(std::ceil(clip.duration * clip.rate - 1e-3f)) + 1;
        const std::uint32_t frames = clip.frameCount;
        static constexpr int Components[3] = {3, 4, 3};

        struct Built
        {
            ClipData::Track track;
            std::vector<float> channel[3];
        };
        std::vector<Built> built;
        for (std::size_t j = 0; j < skeleton.jointCount(); ++j) {
            std::vector<float> values[3];
            for (int slot = 0; slot < 3; ++slot)
                values[slot].resize(static_cast<std::size_t>(frames) * Components[slot]);
            for (std::uint32_t f = 0; f < frames; ++f) {
                const double t = stack.time_begin + std::min(static_cast<double>(f) / clip.rate,
                                                             static_cast<double>(clip.duration));
                const JointTrs trs = toTrs(ufbx_evaluate_transform(stack.anim, m_jointNodes[j], t));
                float* tOut = values[0].data() + static_cast<std::size_t>(f) * 3;
                float* rOut = values[1].data() + static_cast<std::size_t>(f) * 4;
                float* sOut = values[2].data() + static_cast<std::size_t>(f) * 3;
                tOut[0] = trs.t.x, tOut[1] = trs.t.y, tOut[2] = trs.t.z;
                rOut[0] = trs.r.x, rOut[1] = trs.r.y, rOut[2] = trs.r.z, rOut[3] = trs.r.w;
                sOut[0] = trs.s.x, sOut[1] = trs.s.y, sOut[2] = trs.s.z;
                // Neighbouring rotations in one hemisphere, so playback can nlerp without a sign check
                if (f > 0) {
                    const float* prev = rOut - 4;
                    if (rOut[0] * prev[0] + rOut[1] * prev[1] + rOut[2] * prev[2] + rOut[3] * prev[3] < 0.0f) {
                        for (int c = 0; c < 4; ++c)
                            rOut[c] = -rOut[c];
                    }
                }
            }

            Built b;
            b.track.jointHash = skeleton.nameHashes[j];
            b.track.constant = skeleton.bindLocal[j];
            for (int slot = 0; slot < 3; ++slot) {
                const auto n = static_cast<std::size_t>(Components[slot]);
                std::vector<float>& v = values[slot];
                bool constant = true;
                for (std::size_t i = n; i < v.size() && constant; ++i)
                    constant = std::abs(v[i] - v[i % n]) <= 1e-5f;
                if (constant) {
                    if (slot == 0)
                        b.track.constant.t = glm::vec3(v[0], v[1], v[2]);
                    else if (slot == 1)
                        b.track.constant.r = glm::normalize(glm::quat(v[3], v[0], v[1], v[2]));
                    else
                        b.track.constant.s = glm::vec3(v[0], v[1], v[2]);
                    continue;
                }
                b.track.animated |= static_cast<std::uint8_t>(1 << slot);
                b.channel[slot] = std::move(v);
            }
            built.push_back(std::move(b));
        }

        for (Built& b : built) {
            b.track.offset = clip.frameStride;
            for (int slot = 0; slot < 3; ++slot) {
                if (b.track.animated & (1 << slot))
                    clip.frameStride += static_cast<std::uint32_t>(Components[slot]);
            }
            clip.tracks.push_back(b.track);
        }
        clip.frames.resize(static_cast<std::size_t>(frames) * clip.frameStride);
        for (const Built& b : built) {
            std::uint32_t offset = b.track.offset;
            for (int slot = 0; slot < 3; ++slot) {
                if (!(b.track.animated & (1 << slot)))
                    continue;
                const int n = Components[slot];
                for (std::uint32_t f = 0; f < frames; ++f)
                    std::copy_n(b.channel[slot].data() + static_cast<std::size_t>(f) * n, n,
                                clip.frames.data() + static_cast<std::size_t>(f) * clip.frameStride + offset);
                offset += static_cast<std::uint32_t>(n);
            }
        }
        return clip;
    }

public:
    FbxBuilder(const ufbx_scene* scene, const std::string& path) : m_scene(scene), m_path(path) {}

    std::optional<ModelData> build()
    {
        buildSkeleton();
        for (const ufbx_node* node : m_scene->nodes) {
            if (node->mesh)
                addMesh(*node);
        }
        if (m_model.meshes.empty() && !(m_model.skeleton && m_scene->anim_stacks.count > 0)) {
            std::fprintf(stderr, "No meshes in %s\n", m_path.c_str());
            return std::nullopt;
        }
        const bool anySkinned = std::any_of(m_model.meshes.begin(), m_model.meshes.end(),
                                            [](const MeshData& mesh) { return mesh.skinned(); });
        if (!anySkinned && !m_model.meshes.empty()) {
            m_model.skeleton.reset();
            return std::move(m_model);
        }
        std::set<std::string> names;
        for (std::size_t a = 0; a < m_scene->anim_stacks.count; ++a) {
            const ufbx_anim_stack& stack = *m_scene->anim_stacks.data[a];
            std::string base = toString(stack.name);
            if (const std::size_t bar = base.find('|'); bar != std::string::npos)
                base = base.substr(bar + 1);  // "Armature|Run" from Blender
            if (base.empty())
                base = "Clip " + std::to_string(a);
            std::replace(base.begin(), base.end(), '#', '_');  // separates the model from the clip in references
            std::string name = base;
            for (int i = 2; names.contains(name); ++i)
                name = base + " " + std::to_string(i);
            names.insert(name);
            m_model.clips.push_back(buildClip(stack, name));
        }
        return std::move(m_model);
    }
};

}  // namespace

// The model and the files it pulls in (an .obj's .mtl) go through readFile, so packed games load them too
static bool openFbxFile(void*, ufbx_stream* stream, const char* path, size_t pathLength, const ufbx_open_file_info*)
{
    std::string bytes;
    if (!readFile(std::string(path, pathLength), bytes))
        return false;
    ufbx_open_memory_opts memory{};  // copies the bytes
    return ufbx_open_memory(stream, bytes.data(), bytes.size(), &memory, nullptr);
}

std::optional<ModelData> loadFbx(const std::string& path)
{
    ufbx_load_opts opts{};
    opts.open_file_cb.fn = openFbxFile;
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1.0f;
    // Converts through the nodes' transforms instead of the root's, so joints start at the root
    opts.space_conversion = UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
    opts.generate_missing_normals = true;

    ufbx_error error;
    ufbx_scene* scene = ufbx_load_file(path.c_str(), &opts, &error);
    if (!scene) {
        std::fprintf(stderr, "Failed to load %s: %s\n", path.c_str(), error.description.data);
        return std::nullopt;
    }
    std::optional<ModelData> model = FbxBuilder(scene, path).build();
    ufbx_free_scene(scene);
    return model;
}
