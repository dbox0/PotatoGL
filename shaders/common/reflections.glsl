// Image-based specular from prefiltered cubemaps (Renderer: reflections). One cubemap array:
// layer 0 is the sky, the rest are reflection probes. Mip m holds roughness m / maxLod.
// Needs lighting.glsl first (hemisphere).

// Renderer::GpuReflectionProbe
struct ReflectionProbe {
    vec4 boxMin;    // w: array layer
    vec4 boxMax;    // w: blend distance
    vec4 position;  // capture point; w: 1 = box projection
    vec4 params;    // x: intensity
};

// Most important first; each takes what it covers of the weight the ones before it left
layout(std430, binding = 5) readonly buffer ReflectionProbes {
    ReflectionProbe probes[];
};

layout(binding = 2) uniform samplerCubeArray uReflections;
uniform bool uReflectionsEnabled;  // off: the hemisphere ambient stands in (thumbnails)
uniform int uProbeCount;
uniform float uReflectionMaxLod;
uniform float uSkyReflectionIntensity;

vec3 sampleReflection(vec3 dir, float layer, float perceptualRoughness) {
    return textureLod(uReflections, vec4(dir, layer), perceptualRoughness * uReflectionMaxLod).rgb;
}

// 1 deeper than the blend distance inside the box, falling to 0 at its faces
float probeWeight(ReflectionProbe p, vec3 pos) {
    vec3 inside = min(pos - p.boxMin.xyz, p.boxMax.xyz - pos);
    float depth = min(min(inside.x, inside.y), inside.z);
    return p.boxMax.w > 0.0 ? clamp(depth / p.boxMax.w, 0.0, 1.0) : step(0.0, depth);
}

// Where the ray from pos hits the box, seen from the capture point: reflections of the
// room's walls line up with them instead of sitting at infinity
vec3 boxProject(ReflectionProbe p, vec3 pos, vec3 r) {
    vec3 exits = max((p.boxMax.xyz - pos) / r, (p.boxMin.xyz - pos) / r);
    float t = min(min(exits.x, exits.y), exits.z);
    return pos + r * t - p.position.xyz;
}

// Incoming radiance along r for the given roughness: the probes around pos, then the sky
vec3 reflectionRadiance(vec3 pos, vec3 r, float perceptualRoughness) {
    if (!uReflectionsEnabled)
        return hemisphere(r);
    vec3 sum = vec3(0.0);
    float remaining = 1.0;
    for (int i = 0; i < uProbeCount && remaining > 1e-3; ++i) {
        ReflectionProbe p = probes[i];
        float w = probeWeight(p, pos);
        if (w <= 0.0)
            continue;
        vec3 dir = p.position.w > 0.5 ? boxProject(p, pos, r) : r;
        w *= remaining;
        sum += w * p.params.x * sampleReflection(dir, p.boxMin.w, perceptualRoughness);
        remaining -= w;
    }
    if (remaining > 1e-3)
        sum += remaining * uSkyReflectionIntensity * sampleReflection(r, 0.0, perceptualRoughness);
    return sum;
}
