#include "ComponentReflection.h"

#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/Components.h"
#include "engine/scene/Transform.h"

#include <glm/gtc/quaternion.hpp>

void registerSceneComponents(ComponentRegistry& components)
{
    // Always present; edited in the inspector's header
    components.add<Name>("Name").locked().inHeader().field<&Name::value>("value", "Name");
    components.add<Tag>("Tag").locked().inHeader().field<&Tag::value>("value", "Tag");
    components.add<Layer>("Layer").locked().inHeader().field<&Layer::index>("index", "Layer");

    // The quaternion is what's saved; the inspector edits Euler angles, which round-trip
    // through it and can flip near +-90 deg pitch
    components.add<Transform>("Transform")
        .locked()
        .property(
            "position", "Position", FieldType::Vec3,
            [](const void* c) -> FieldValue { return static_cast<const Transform*>(c)->getPos(); },
            [](void* c, const FieldValue& v) { static_cast<Transform*>(c)->setPos(std::get<glm::vec3>(v)); })
        .property(
            "rotation", "Rotation", FieldType::Quat,
            [](const void* c) -> FieldValue { return static_cast<const Transform*>(c)->getRot(); },
            [](void* c, const FieldValue& v) { static_cast<Transform*>(c)->setRot(std::get<glm::quat>(v)); })
        .hidden()
        .property(
            "euler", "Rotation", FieldType::Vec3,
            [](const void* c) -> FieldValue {
                return glm::degrees(glm::eulerAngles(static_cast<const Transform*>(c)->getRot()));
            },
            [](void* c, const FieldValue& v) {
                static_cast<Transform*>(c)->setEulerAngles(glm::radians(std::get<glm::vec3>(v)));
            },
            0.5f)
        .notSaved()
        .property(
            "scale", "Scale", FieldType::Vec3,
            [](const void* c) -> FieldValue { return static_cast<const Transform*>(c)->getScale(); },
            [](void* c, const FieldValue& v) { static_cast<Transform*>(c)->setScale(std::get<glm::vec3>(v)); },
            0.01f);

    components.add<MeshRenderer>("MeshRenderer")
        .inCategory("Rendering")
        .property(
            "mesh", "Mesh", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const MeshRenderer*>(c)->mesh; },
            [](void* c, const FieldValue& v) {
                auto* renderer = static_cast<MeshRenderer*>(c);
                renderer->mesh = std::get<std::string>(v);
                renderer->model = InvalidModel;
            })
        .asset(AssetKind::Model)
        .property(
            "material", "Material", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const MeshRenderer*>(c)->material; },
            [](void* c, const FieldValue& v) {
                auto* renderer = static_cast<MeshRenderer*>(c);
                renderer->material = std::get<std::string>(v);
                renderer->materialId = InvalidMaterial;
            })
        .asset(AssetKind::Material)
        .property(
            "model", "Model", FieldType::Int,
            [](const void* c) -> FieldValue { return static_cast<int>(static_cast<const MeshRenderer*>(c)->model); },
            nullptr)
        .hidden();

    components.add<SkinnedMeshRenderer>("SkinnedMeshRenderer")
        .inCategory("Rendering")
        .property(
            "mesh", "Mesh", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const SkinnedMeshRenderer*>(c)->mesh; },
            [](void* c, const FieldValue& v) {
                auto* renderer = static_cast<SkinnedMeshRenderer*>(c);
                renderer->mesh = std::get<std::string>(v);
                renderer->model = InvalidModel;
            })
        .asset(AssetKind::Model)
        .property(
            "material", "Material", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const SkinnedMeshRenderer*>(c)->material; },
            [](void* c, const FieldValue& v) {
                auto* renderer = static_cast<SkinnedMeshRenderer*>(c);
                renderer->material = std::get<std::string>(v);
                renderer->materialId = InvalidMaterial;
            })
        .asset(AssetKind::Material);

    components.add<Animator>("Animator")
        .inCategory("Animation")
        .property(
            "controller", "Controller", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const Animator*>(c)->controller; },
            [](void* c, const FieldValue& v) {
                auto* animator = static_cast<Animator*>(c);
                animator->controller = std::get<std::string>(v);
                animator->resolved = false;
            })
        .asset(AssetKind::AnimGraph)
        .property(
            "clip", "Clip", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const Animator*>(c)->clip; },
            [](void* c, const FieldValue& v) {
                auto* animator = static_cast<Animator*>(c);
                animator->clip = std::get<std::string>(v);
                animator->resolved = false;
            })
        .asset(AssetKind::Animation)
        .field<&Animator::speed>("speed", 0.01f)
        .field<&Animator::loop>("loop")
        .field<&Animator::playOnStart>("playOnStart")
        .field<&Animator::rootMotion>("rootMotion")
        .options({"Off", "Apply", "Manual"})
        .field<&Animator::culling>("culling")
        .options({"Always Animate", "Cull Update"});

    components.add<BoneSocket>("BoneSocket")
        .inCategory("Animation")
        .property(
            "joint", "Joint", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const BoneSocket*>(c)->joint; },
            [](void* c, const FieldValue& v) {
                auto* socket = static_cast<BoneSocket*>(c);
                socket->joint = std::get<std::string>(v);
                socket->resolvedFor = nullptr;
            })
        .joint();

    components.add<SpriteRenderer>("SpriteRenderer")
        .inCategory("Rendering")
        .property(
            "sprite", "Sprite", FieldType::String,
            [](const void* c) -> FieldValue { return static_cast<const SpriteRenderer*>(c)->sprite; },
            [](void* c, const FieldValue& v) {
                auto* sprite = static_cast<SpriteRenderer*>(c);
                sprite->sprite = std::get<std::string>(v);
                sprite->texture = InvalidTexture;
            })
        .asset(AssetKind::Texture)
        .field<&SpriteRenderer::color>("color", 0.01f).color()
        .field<&SpriteRenderer::size>("size", 0.01f)
        .field<&SpriteRenderer::flipX>("flipX", "Flip X")
        .field<&SpriteRenderer::flipY>("flipY", "Flip Y")
        .field<&SpriteRenderer::sortOrder>("sortOrder")
        .field<&SpriteRenderer::lit>("lit")
        .field<&SpriteRenderer::receiveShadows>("receiveShadows");

    components.add<CameraComponent>("Camera")
        .inCategory("Rendering")
        .field<&CameraComponent::fovDeg>("fovDeg", "FOV", 0.5f)
        .field<&CameraComponent::nearPlane>("nearPlane", "Near", 0.01f)
        .field<&CameraComponent::farPlane>("farPlane", "Far", 1.0f)
        .field<&CameraComponent::orthographic>("orthographic")
        .field<&CameraComponent::orthoHeight>("orthoHeight", 0.1f);
    components.add<BoxCollider>("BoxCollider")
        .inCategory("Physics")
        .field<&BoxCollider::center>("center", 0.01f)
        .field<&BoxCollider::size>("size", 0.01f)
        .field<&BoxCollider::isTrigger>("isTrigger");
    components.add<SphereCollider>("SphereCollider")
        .inCategory("Physics")
        .field<&SphereCollider::center>("center", 0.01f)
        .field<&SphereCollider::radius>("radius", 0.01f)
        .field<&SphereCollider::isTrigger>("isTrigger");
    components.add<CapsuleCollider>("CapsuleCollider")
        .inCategory("Physics")
        .field<&CapsuleCollider::center>("center", 0.01f)
        .field<&CapsuleCollider::radius>("radius", 0.01f)
        .field<&CapsuleCollider::height>("height", 0.01f)
        .field<&CapsuleCollider::isTrigger>("isTrigger");
    components.add<Rigidbody>("Rigidbody")
        .inCategory("Physics")
        .field<&Rigidbody::mass>("mass", 0.01f)
        .field<&Rigidbody::linearDamping>("linearDamping", 0.01f)
        .field<&Rigidbody::angularDamping>("angularDamping", 0.01f)
        .field<&Rigidbody::useGravity>("useGravity")
        .field<&Rigidbody::isKinematic>("isKinematic")
        .field<&Rigidbody::interpolate>("interpolate")
        .field<&Rigidbody::collisionDetection>("collisionDetection")
        .options({"Discrete", "Continuous"})
        .field<&Rigidbody::freezePositionX>("freezePositionX")
        .field<&Rigidbody::freezePositionY>("freezePositionY")
        .field<&Rigidbody::freezePositionZ>("freezePositionZ")
        .field<&Rigidbody::freezeRotationX>("freezeRotationX")
        .field<&Rigidbody::freezeRotationY>("freezeRotationY")
        .field<&Rigidbody::freezeRotationZ>("freezeRotationZ");
    components.add<CharacterController>("CharacterController")
        .inCategory("Physics")
        .field<&CharacterController::center>("center", 0.01f)
        .field<&CharacterController::radius>("radius", 0.01f)
        .field<&CharacterController::height>("height", 0.01f)
        .field<&CharacterController::slopeLimit>("slopeLimit", 0.5f)
        .field<&CharacterController::stepOffset>("stepOffset", 0.01f)
        .field<&CharacterController::skinWidth>("skinWidth", 0.001f)
        .field<&CharacterController::pushStrength>("pushStrength", 1.0f);
    components.add<PlayerInput>("PlayerInput")
        .inCategory("Input")
        .field<&PlayerInput::actions>("actions").asset(AssetKind::InputActions)
        .field<&PlayerInput::defaultMap>("defaultMap")
        .field<&PlayerInput::gamepad>("gamepad")
        .options({"Any", "First", "Second", "Third", "Fourth", "None"})
        .field<&PlayerInput::keyboardMouse>("keyboardMouse", "Keyboard & Mouse");
    components.add<PhysicsMaterial>("PhysicsMaterial")
        .inCategory("Physics")
        .field<&PhysicsMaterial::friction>("friction", 0.01f)
        .field<&PhysicsMaterial::bounciness>("bounciness", 0.01f);

    components.add<DirectionalLight>("DirectionalLight")
        .inCategory("Lighting")
        .field<&DirectionalLight::color>("color", 0.01f).color()
        .field<&DirectionalLight::intensity>("intensity", 0.01f);

    components.add<PointLight>("PointLight")
        .inCategory("Lighting")
        .field<&PointLight::color>("color", 0.01f).color()
        .field<&PointLight::intensity>("intensity", 0.01f)
        .field<&PointLight::range>("range", 0.1f);

    components.add<SpotLight>("SpotLight")
        .inCategory("Lighting")
        .field<&SpotLight::color>("color", 0.01f).color()
        .field<&SpotLight::intensity>("intensity", 0.01f)
        .field<&SpotLight::range>("range", 0.1f)
        .field<&SpotLight::innerDeg>("innerDeg", "Inner Angle", 0.5f)
        .field<&SpotLight::outerDeg>("outerDeg", "Outer Angle", 0.5f);

    components.add<Skybox>("Skybox")
        .inCategory("Rendering")
        .field<&Skybox::type>("type")
        .options({"Procedural", "Cubemap (HDRI)", "Custom Shader", "Solid Color"})
        .field<&Skybox::texture>("texture").asset(AssetKind::Texture)
        .field<&Skybox::shader>("shader").asset(AssetKind::Shader)
        .field<&Skybox::tint>("tint", 0.01f).color()
        .field<&Skybox::intensity>("intensity", 0.01f)
        .field<&Skybox::rotation>("rotation", 0.5f)
        .field<&Skybox::zenithColor>("zenithColor", 0.01f).color()
        .field<&Skybox::horizonColor>("horizonColor", 0.01f).color()
        .field<&Skybox::groundColor>("groundColor", 0.01f).color()
        .field<&Skybox::sunSize>("sunSize", 0.01f)
        .field<&Skybox::color>("color", 0.01f).color()
        .field<&Skybox::ambientFromSky>("ambientFromSky")
        .field<&Skybox::ambientSky>("ambientSky", 0.01f).color()
        .field<&Skybox::ambientGround>("ambientGround", 0.01f).color()
        .field<&Skybox::ambientIntensity>("ambientIntensity", 0.01f)
        .field<&Skybox::reflectionIntensity>("reflectionIntensity", 0.01f);

    components.add<ReflectionProbe>("ReflectionProbe")
        .inCategory("Rendering")
        .field<&ReflectionProbe::boxSize>("boxSize", 0.1f)
        .field<&ReflectionProbe::boxOffset>("boxOffset", 0.1f)
        .field<&ReflectionProbe::blendDistance>("blendDistance", 0.05f)
        .field<&ReflectionProbe::boxProjection>("boxProjection")
        .field<&ReflectionProbe::importance>("importance")
        .field<&ReflectionProbe::intensity>("intensity", 0.01f)
        .field<&ReflectionProbe::nearClip>("nearClip", 0.01f)
        .field<&ReflectionProbe::farClip>("farClip", 1.0f)
        .field<&ReflectionProbe::texture>("texture").asset(AssetKind::Texture);

    components.add<Disabled>("Disabled");

    // Removing it unpacks the instance: a plain copy from then on
    components.add<PrefabInstance>("PrefabInstance")
        .label("Prefab Instance")
        .field<&PrefabInstance::prefab>("prefab", "Prefab")
        .asset(AssetKind::Prefab)
        .addable = false;
}
