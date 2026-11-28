#pragma once

#include <entt/entity/entity.hpp>
#include <glm/glm.hpp>

#include <cstdint>

class AssetCache;
class Renderer;
class Scene;

enum class AnimationTick
{
    Rest,     // Edit mode without Preview: bind pose, times reset
    Hold,     // paused: poses stay as they are
    Play,     // Play mode: Animators with playOnStart start, playing ones advance
    Preview,  // Edit mode with Preview on: every Animator plays
};

// Queued on the scene's EventBus (delivered at its next flush) when a clip an Animator plays
// passes one of its events, in Play mode only. Listeners compare name with
// NamedEvent::hash("Footstep") and check entity is theirs.
struct AnimationEvent
{
    entt::entity entity = entt::null;
    std::uint32_t name = 0;
    float value = 0.0f;
};

// The game camera, for culling and level of detail; only given in Play mode
struct AnimationView
{
    glm::mat4 viewProj{1.0f};
    float focal = 1.0f;  // projection[1][1]: how big a radius looks at a depth
};

// Level of detail: Animators that look small update less often (their state machines skip
// frames and catch up with the time saved). Sizes are a radius over half the view's height.
struct AnimationSettings
{
    bool lod = true;
    float halfRateBelow = 0.06f;
    float quarterRateBelow = 0.025f;
};
AnimationSettings& animationSettings();

// What the last updateAnimation() did, for the profiler
struct AnimationStats
{
    int animators = 0;
    int evaluated = 0;  // poses computed
    int culled = 0;     // out of view (AnimatorCulling::CullUpdate)
    int skipped = 0;    // waiting for their LOD frame
};
const AnimationStats& animationStats();

// Before Scene::updateWorldTransforms: poses every SkinnedMeshRenderer, writes changed
// palettes into the renderer and drives BoneSocket transforms. Acquires the skins, so it
// must run every frame for them to stay alive. Root motion moves Transforms in Play mode.
void updateAnimation(Scene& scene, AssetCache& assets, Renderer& renderer, float dt, AnimationTick tick,
                     const AnimationView* view = nullptr);

// Animators start over: playOnStart applies again, controllers go back to their defaults (entering Play)
void resetAnimation(Scene& scene);
