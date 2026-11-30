#pragma once

#include "engine/anim/AnimGraphPlayer.h"
#include "engine/anim/Clip.h"
#include "engine/anim/Pose.h"
#include "engine/anim/Skeleton.h"
#include "engine/assets/AssetTypes.h"
#include "engine/input/InputActions.h"
#include "engine/render/Renderer.h"

#include <entt/entity/entity.hpp>
#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct Name
{
    std::string value;
};

// mesh and material are what gets saved; App resolves them through the AssetCache
struct MeshRenderer
{
    std::string mesh;              // model path relative to the resource dir, e.g. "assets/Duck.glb"
    ModelId model = InvalidModel;  // runtime handle, reset whenever mesh changes
    std::string material;          // .mat path; empty = the model's own materials
    MaterialId materialId = InvalidMaterial;  // runtime handle, reset whenever material changes
};

// A textured quad in the local XY plane, centred on the object, facing +Z. Never casts shadows.
// Unlit (the default): color * texture goes to the HDR target as-is, so exposure and the
// tonemap curve apply to it like to everything else.
struct SpriteRenderer
{
    std::string sprite;
    glm::vec4 color{1.0f};       // sRGB
    glm::vec2 size{0.0f};        // world units; 0 = the texture size / pixelsPerUnit
    bool flipX = false;
    bool flipY = false;
    int sortOrder = 0;           // lower draws first; then back to front
    bool lit = false;            // diffuse lighting from the sun, lights and ambient
    bool receiveShadows = true;  // only when lit
    TextureId texture = InvalidTexture;  // runtime, reset whenever sprite changes
    glm::vec2 drawnSize{0.0f};           // runtime: the size last submitted, for the editor
};

// On the root of a prefab instance: the .prefab it's rebuilt from when that changes
struct PrefabInstance
{
    std::string prefab;
};

// Stable identity: saved with the scene and kept across save/load, Play/Stop and undo,
// unlike entt::entity handles. 0 means none (and stands for the root in references).
struct Uuid
{
    std::uint64_t value = 0;
};

// Intrusive doubly linked child list; children are kept in insertion order
struct Relationship
{
    entt::entity parent = entt::null;
    entt::entity firstChild = entt::null;
    entt::entity lastChild = entt::null;
    entt::entity prevSibling = entt::null;
    entt::entity nextSibling = entt::null;
    std::size_t childCount = 0;
};

// The game view renders through the first enabled one; the editor has its own camera
struct CameraComponent
{
    float fovDeg = 60.0f;
    float nearPlane = 0.1f;
    float farPlane = 100.0f;
    bool orthographic = false;
    float orthoHeight = 10.0f;

    glm::mat4 projection(float aspect) const
    {
        return makeProjection(orthographic, glm::radians(fovDeg), orthoHeight, aspect, nearPlane, farPlane);
    }
};

struct WorldTransform
{
    glm::mat4 matrix = glm::mat4(1.0f);
};


// LIGHTS
struct DirectionalLight{
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
};

struct PointLight{
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 10.0f;
};

struct SpotLight{
    glm::vec3 color{1.0f};
    float intensity = 1.0f;
    float range = 10.0f;
    float innerDeg = 20.0f;
    float outerDeg = 30.0f;
};

// The scene's background and hemisphere ambient; the first enabled one counts, anywhere in
// the scene. Without one the defaults apply: the procedural sky. Colors are linear.
struct Skybox
{
    Renderer::SkyType type = Renderer::SkyType::Procedural;
    std::string texture;  // Cubemap: equirectangular panorama (.hdr, .png, ...); Custom: uSkybox
    std::string shader;   // Custom: fragment shader, see docs/Skybox.md
    glm::vec3 tint{1.0f};
    float intensity = 1.0f;
    float rotation = 0.0f;  // degrees about +Y
    glm::vec3 zenithColor{0.20f, 0.30f, 0.48f};
    glm::vec3 horizonColor{0.55f, 0.60f, 0.66f};
    glm::vec3 groundColor{0.10f, 0.09f, 0.08f};
    float sunSize = 1.0f;  // Procedural: sun disk size; 0 = none
    glm::vec3 color{0.05f, 0.05f, 0.06f};  // Color: the background
    // Hemisphere ambient follows the sky: the panorama's averages for Cubemap, else the
    // zenith/horizon blend above and the ground color below
    bool ambientFromSky = true;
    glm::vec3 ambientSky{0.30f, 0.36f, 0.45f};  // when not from the sky
    glm::vec3 ambientGround{0.10f, 0.09f, 0.08f};
    float ambientIntensity = 1.0f;
    // Every surface reflects the sky where no Reflection Probe covers it; this scales it
    float reflectionIntensity = 1.0f;
};

// A baked cubemap that surfaces inside its box reflect instead of the sky. The box is
// axis-aligned in world space, around the object's position plus boxOffset; rotation and
// scale don't apply. Bake captures the scene from the object's position (Lighting > Bake
// Reflection Probes, or the inspector's button) into texture, a cubemap strip saved next to
// the scene. See docs/Reflections.md.
struct ReflectionProbe
{
    glm::vec3 boxSize{10.0f};
    glm::vec3 boxOffset{0.0f};
    float blendDistance = 1.0f;  // fades in over this far inside the box's faces
    bool boxProjection = false;  // for rooms: reflections line up with the box's walls
    int importance = 1;          // where boxes overlap, higher wins, then the smaller box
    float intensity = 1.0f;
    float nearClip = 0.3f;       // of the bake's capture
    float farClip = 1000.0f;
    std::string texture;         // the baked cubemap, or any panorama / cubemap strip
};

// ANIMATION
// Saved fields first; the rest is runtime state, rebuilt by the AnimationSystem after load,
// copy or undo like MeshRenderer::model

// Without an Animator it shows the bind pose
struct SkinnedMeshRenderer
{
    std::string mesh;
    std::string material;
    ModelId model = InvalidModel;
    MaterialId materialId = InvalidMaterial;
    SkinId skin = InvalidSkin;
    std::shared_ptr<const SkeletonData> skeleton;
    std::vector<Affine> jointModel;  // current pose, model space; sockets and gizmos read it
    bool posed = false;              // jointModel isn't the bind pose
};

enum class RootMotion : std::uint8_t
{
    Off,     // the clip's root translation stays in the pose
    Apply,   // taken out of the pose (horizontally) and moves the Transform, in Play mode
    Manual,  // taken out of the pose; Animator::deltaPosition says how far, the script moves
};

enum class AnimatorCulling : std::uint8_t
{
    AlwaysAnimate,
    CullUpdate,  // out of the game camera's view: state machines run, no pose is evaluated
};

// Two-bone IK goals applied after the pose, on humanoid rigs (detectHumanoid)
enum class IkGoal : std::uint8_t
{
    LeftFoot,
    RightFoot,
    LeftHand,
    RightHand,
};
inline constexpr std::size_t IkGoalCount = 4;

struct IkTarget
{
    glm::vec3 position{0.0f};  // world space
    float weight = 0.0f;       // 0: off
    glm::vec3 hint{0.0f};      // world space, where the knee / elbow points
    float hintWeight = 0.0f;   // 0: bends the way the pose already does
};

// Animates the SkinnedMeshRenderer of its own entity: an Animator Controller (.animgraph)
// state machine when controller is set, else a single clip. Scripts drive controllers
// through parameters, like Unity:
//   Animator& anim = ctx.get<Animator>();
//   anim.setFloat("Speed", speed);
//   anim.setTrigger("Jump");
//   if (anim.isInState("Attack")) ...
// Names are hashed per call (a few ns); parameters a script sets before the controller is
// loaded are kept until it is.
struct Animator
{
    std::string controller;  // "assets/Characters/Robot.animgraph"
    std::string clip;        // "assets/Fox.glb#Run"; without a controller
    float speed = 1.0f;
    bool loop = true;
    bool playOnStart = true;
    RootMotion rootMotion = RootMotion::Off;
    AnimatorCulling culling = AnimatorCulling::CullUpdate;

    // --- Controller parameters and states ---
    void setFloat(std::string_view name, float value);
    void setInt(std::string_view name, int value);
    void setBool(std::string_view name, bool value);
    void setTrigger(std::string_view name);
    void resetTrigger(std::string_view name);
    float getFloat(std::string_view name) const;
    int getInt(std::string_view name) const;
    bool getBool(std::string_view name) const;
    // Jumps to the state at once / blends to it over duration seconds
    void play(std::string_view state, int layer = 0, float normalizedTime = 0.0f);
    void crossFade(std::string_view state, float duration, int layer = 0);
    bool isInState(std::string_view state, int layer = 0) const;
    bool isInTransition(int layer = 0) const;
    // Of the current state (the one being entered during a transition); 1 per pass of its motion
    float normalizedTime(int layer = 0) const;
    // "" before the controller is loaded
    std::string_view currentState(int layer = 0) const;
    void setLayerWeight(int layer, float weight);
    float layerWeight(int layer) const;
    int layerCount() const;
    void setIkGoal(IkGoal goal, const glm::vec3& worldPosition, float weight);
    void setIkHint(IkGoal goal, const glm::vec3& worldPosition, float weight);

    // Root motion of the last update, in the parent's space of the Transform (RootMotion::Manual)
    glm::vec3 deltaPosition{0.0f};
    std::array<IkTarget, IkGoalCount> ik{};
    bool visible = true;  // in the game camera's view at the last update

    // --- Runtime, never saved ---
    bool playing = false;  // gameplay may start and stop it
    float time = 0.0f;     // single clip, seconds
    bool started = false;  // playOnStart was applied
    bool resolved = false; // clip / controller looked up since it last changed
    bool evaluated = false;
    bool driven = false;   // time is set from outside every frame (Animation Viewer): evaluated, never advanced
    std::uint64_t clipVersion = 0;  // AssetCache::animVersion() when resolved
    std::shared_ptr<const ClipData> clipData;
    std::shared_ptr<const ClipBinding> clipBinding;
    int rootJoint = -1;  // of the single clip's root motion
    AnimGraphInstance graph;
    float lodTime = 0.0f;  // time saved up while a far Animator skips updates
    // Local transforms put over the sampled pose (the Animation Viewer's Poser)
    std::vector<std::pair<int, JointTrs>> overrides;
    const SkeletonData* boundTo = nullptr;
    Pose pose;
};

// On a child of a skinned object: follows one of its joints. Its Transform is driven, not edited.
struct BoneSocket
{
    std::string joint;
    int jointIndex = -1;
    const SkeletonData* resolvedFor = nullptr;
};


struct ScriptComponent
{
    std::string script;
};

// Colliders are in the object's local space and scale with it (engine/physics/Physics.h).
// Without a Rigidbody on the object or an ancestor they're static: solid for rigidbodies,
// hit by queries, and they still move when their Transform does.
struct BoxCollider
{
    glm::vec3 center = glm::vec3(0.0f);
    glm::vec3 size = glm::vec3(1.0f);
    bool isTrigger = false;
};

struct SphereCollider
{
    glm::vec3 center = glm::vec3(0.0f);
    float radius = 0.5f;
    bool isTrigger = false;
};

// Along local Y; height includes both caps
struct CapsuleCollider
{
    glm::vec3 center = glm::vec3(0.0f);
    float radius = 0.5f;
    float height = 2.0f;
    bool isTrigger = false;
};

enum class CollisionDetection : std::uint8_t
{
    Discrete,    // checked at each step's end position: fast, can tunnel through thin colliders
    Continuous,  // swept between steps (Jolt LinearCast): for fast, small objects
};

// Simulated by Jolt. Its body is made of the solid colliders on this object and on its
// descendants that have no Rigidbody of their own. Dynamic bodies write their pose back to
// the Transform after each fixed step (in world space: a moving parent doesn't carry them);
// kinematic ones follow the Transform and push dynamic ones out of the way.
// Setting the Transform of a dynamic body teleports it and keeps its velocity.
// Velocity, forces and impulses go through PhysicsWorld (ScriptContext::addForce, ...).
struct Rigidbody
{
    float mass = 1.0f;               // kg
    float linearDamping = 0.05f;     // per second, 0 = none
    float angularDamping = 0.05f;
    bool useGravity = true;
    bool isKinematic = false;
    bool interpolate = true;         // render between the last two steps (one step behind, smooth)
    CollisionDetection collisionDetection = CollisionDetection::Discrete;
    // World axes. Freezing all six makes it kinematic.
    bool freezePositionX = false;
    bool freezePositionY = false;
    bool freezePositionZ = false;
    bool freezeRotationX = false;
    bool freezeRotationY = false;
    bool freezeRotationZ = false;
};

// Surface of the body this object owns: its static colliders' body, or its Rigidbody's.
// Without one: friction 0.6, bounciness 0. Two bodies touching use the geometric mean of
// their frictions and the larger bounciness.
struct PhysicsMaterial
{
    float friction = 0.6f;
    float bounciness = 0.0f;  // restitution, 0-1
};

// Bits of CharacterController::collisionFlags: where the last move touched something,
// like Unity's CollisionFlags
namespace CollisionFlags
{
inline constexpr std::uint8_t None = 0;
inline constexpr std::uint8_t Sides = 1;
inline constexpr std::uint8_t Above = 2;  // the top cap
inline constexpr std::uint8_t Below = 4;  // the bottom cap
}  // namespace CollisionFlags

// A capsule moved by gameplay, not by the simulation (Jolt CharacterVirtual), like Unity's.
// ctx.move(motion) slides it along what it hits, climbs steps up to stepOffset and walks
// slopes up to slopeLimit; it applies no gravity itself (ctx.simpleMove does). The capsule
// stays upright whatever the object's rotation; radius scales with the larger of X/Z, height
// with Y. Rigidbodies, queries and triggers see it as a kinematic body. See docs/Physics.md.
struct CharacterController
{
    glm::vec3 center{0.0f, 1.0f, 0.0f};  // local; the default suits a model with its pivot at the feet
    float radius = 0.5f;
    float height = 2.0f;        // includes both caps
    float slopeLimit = 45.0f;   // degrees; steeper ground can't be walked up
    float stepOffset = 0.3f;    // m; steps up to this high are climbed, and it sticks to ground this far below
    float skinWidth = 0.02f;    // m kept between the capsule and what it touches
    float pushStrength = 100.0f;  // N it can push dynamic Rigidbodies with; 0: doesn't push

    // --- Runtime, from the last move; never saved ---
    bool isGrounded = false;
    std::uint8_t collisionFlags = CollisionFlags::None;
    glm::vec3 velocity{0.0f};     // what the last move actually did, m/s
    glm::vec3 groundNormal{0.0f, 1.0f, 0.0f};
    float fallSpeed = 0.0f;       // simpleMove's vertical speed
};

struct AudioListener{};
struct AudioSource{};

// Every object has a Tag and a Layer, set next to its name in the inspector. Their names
// are the project's (engine/scene/TagsAndLayers.h).
struct Tag
{
    std::string value = "Untagged";
};

// For layer masks in physics queries and PhysicsWorld::setLayerCollision. A Rigidbody's
// body collides with the layer of the Rigidbody's object.
struct Layer
{
    int index = 0;  // 0-31; 0 = Default
};

// Tags: empty types, EnTT stores no data for them
struct Disabled {};  // skipped by gameplay systems and scripts
struct Dead {};      // destroyed at the end of the gameplay step
struct Selected {};  // editor selection; it and its descendants get an outline. Never saved.
