#version 430 core
#include "common/lighting.glsl"
#include "common/reflections.glsl"

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;
flat in uint vMaterial;
out vec4 FragColor;

// MaterialData.h GpuMaterial
struct Material {
    vec4 baseColor;
    vec4 emission;
    vec4 uvTransform;  // tiling xy, offset zw
    float metallic;
    float smoothness;
    uint textureLayer;
    uint flags;  // 1 = transparent, 2 = preserve specular
};

layout(std430, binding = 4) readonly buffer Materials {
    Material materials[];
};

uniform sampler2DArray uTextures;

// Metallic workflow: metals tint their reflection with the base color and have no diffuse.
// Transparent materials write premultiplied color for glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA).
void main() {
    Material mat = materials[vMaterial];
    vec2 uv = vUv * mat.uvTransform.xy + mat.uvTransform.zw;
    vec4 base = texture(uTextures, vec3(uv, float(mat.textureLayer))) * mat.baseColor;
    bool transparent = (mat.flags & 1u) != 0u;
    bool preserveSpecular = (mat.flags & 2u) != 0u;
    float alpha = transparent ? clamp(base.a, 0.0, 1.0) : 1.0;

    vec3 n = normalize(gl_FrontFacing ? vNormal : -vNormal);
    vec3 v = viewVector(vWorldPos);
    float depth = viewDepth(vWorldPos);

    float perceptualRoughness = clamp(1.0 - mat.smoothness, 0.045, 1.0);
    Surface surface;
    surface.diffuse = base.rgb * (1.0 - mat.metallic);
    surface.f0 = mix(vec3(0.04), base.rgb, mat.metallic);
    surface.roughness = specularAntiAlias(n, perceptualRoughness * perceptualRoughness);
    // Glass: alpha only lets the background through the diffuse part
    if (transparent && preserveSpecular)
        surface.diffuse *= alpha;

    // Hemisphere diffuse ambient; specular from the reflection probes and the sky's cubemap,
    // read at the anti-aliased roughness so distant curved surfaces don't sparkle
    float specularRoughness = sqrt(surface.roughness);
    float nv = max(dot(n, v), 1e-4);
    vec3 r = specularDirection(n, v, specularRoughness);
    vec3 color = surface.diffuse * hemisphere(n) +
                 environmentBrdf(surface.f0, specularRoughness, nv) * reflectionRadiance(vWorldPos, r, specularRoughness);
    color += directLighting(surface, vWorldPos, n, v, depth, true);
    if (transparent && !preserveSpecular)
        color *= alpha;
    color += mat.emission.rgb * alpha;
    if (uShowCascades)
        color *= cascadeTint(depth);

    FragColor = vec4(color, alpha);
}
