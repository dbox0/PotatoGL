// Shared by every lit pass: lights, clusters, sun shadow, hemisphere ambient
struct Light {
    vec4 positionInvRangeSq;
    vec4 colorSpotScale;
    vec4 directionSpotOffset;
};

layout(std430, binding = 1) readonly buffer Lights {
    Light lights[];
};

// Per cluster: offset and count into clusterLights
layout(std430, binding = 2) readonly buffer Clusters {
    uvec2 clusters[];
};

layout(std430, binding = 3) readonly buffer ClusterLights {
    uint clusterLights[];
};

const uvec3 ClusterGrid = uvec3(16, 9, 24);  // LightClusters::X, Y, Z

layout(binding = 1) uniform sampler2DShadow uShadowMap;

uniform vec3 uSunDirection;  // towards the light
uniform vec3 uSunRadiance;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform vec4 uEye;        // w = 1: camera position; w = 0: direction towards an orthographic camera
uniform vec4 uViewDepth;  // view-space depth = dot(xyz, worldPos) + w
uniform vec2 uClusterTile;  // tiles per pixel
uniform vec3 uClusterZ;     // slice = f(depth) * x + y, f = log when z = 1

uniform bool uShadows;
uniform mat4 uShadowMatrix;  // world to shadow map uv + depth
uniform float uShadowNormalOffset;
uniform float uShadowDistance;

const float PI = 3.14159265;

struct Surface {
    vec3 diffuse;     // albedo of the diffuse lobe
    vec3 f0;          // specular color at normal incidence; below 0.02 (sprites: 0) = no specular
    float roughness;  // GGX alpha = perceptual roughness squared, > 0
};

// Light intensities are in the engine's units: a white light of intensity 1 hitting a white
// diffuse surface head-on gives it radiance 1 (Lambert without the 1/pi). The specular lobe
// is scaled by pi to match.

// Trowbridge-Reitz (GGX) distribution
float distributionGgx(float nh, float a) {
    float a2 = a * a;
    float d = (nh * a2 - nh) * nh + 1.0;
    return a2 / (PI * d * d);
}

// Height-correlated Smith visibility, Hammon's approximation; includes the 1 / (4 nl nv)
float visibilitySmithGgx(float nl, float nv, float a) {
    return 0.5 / max(mix(2.0 * nl * nv, nl + nv, a), 1e-5);
}

// Schlick; f0 under 0.02 (no real material) turns specular off, so diffuse-only surfaces get no rim
vec3 fresnelSchlick(vec3 f0, float vh) {
    float fc = pow(1.0 - vh, 5.0);
    return f0 + (clamp(50.0 * f0.g, 0.0, 1.0) - f0) * fc;
}

// Lambert diffuse + Cook-Torrance GGX specular
vec3 shade(Surface s, vec3 n, vec3 v, vec3 l, vec3 radiance) {
    float nl = dot(n, l);
    if (nl <= 0.0)
        return vec3(0.0);
    vec3 h = normalize(l + v);
    float nv = max(dot(n, v), 1e-4);
    float nh = max(dot(n, h), 0.0);
    float vh = max(dot(v, h), 0.0);
    vec3 spec = fresnelSchlick(s.f0, vh) * (distributionGgx(nh, s.roughness) * visibilitySmithGgx(nl, nv, s.roughness) * PI);
    return (s.diffuse + spec) * radiance * nl;
}

// Pre-integrated specular for an environment, analytic fit (Karis 2014, mobile)
vec3 environmentBrdf(vec3 f0, float perceptualRoughness, float nv) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = perceptualRoughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + clamp(50.0 * f0.g, 0.0, 1.0) * ab.y;
}

// Normal variance across the pixel widens the lobe, so thin highlights on curved or distant
// surfaces don't sparkle (Kaplanyan 2016, Tokuyoshi 2017). Takes and returns GGX alpha.
float specularAntiAlias(vec3 n, float a) {
    vec3 dx = dFdx(n), dy = dFdy(n);
    float variance = 0.25 * (dot(dx, dx) + dot(dy, dy));
    return sqrt(clamp(a * a + min(2.0 * variance, 0.18), 0.0, 1.0));
}

vec3 hemisphere(vec3 dir) {
    return mix(uGroundColor, uSkyColor, dir.y * 0.5 + 0.5);
}

// Where an environment's specular lobe points: rough surfaces reflect along a direction bent
// towards the normal
vec3 specularDirection(vec3 n, vec3 v, float perceptualRoughness) {
    return normalize(mix(reflect(-v, n), n, perceptualRoughness * perceptualRoughness));
}

// Hemisphere ambient for both lobes
vec3 ambientLighting(Surface s, vec3 n, vec3 v, float perceptualRoughness) {
    float nv = max(dot(n, v), 1e-4);
    vec3 r = specularDirection(n, v, perceptualRoughness);
    return s.diffuse * hemisphere(n) + environmentBrdf(s.f0, perceptualRoughness, nv) * hemisphere(r);
}

// Inverse square, windowed to reach exactly 0 at the range (Karis 2013)
float distanceFalloff(float distSq, float invRangeSq) {
    float f = distSq * invRangeSq;
    float window = clamp(1.0 - f * f, 0.0, 1.0);
    return window * window / max(distSq, 1e-4);
}

float viewDepth(vec3 worldPos) {
    return dot(uViewDepth.xyz, worldPos) + uViewDepth.w;
}

vec3 viewVector(vec3 worldPos) {
    return normalize(uEye.xyz - worldPos * uEye.w);
}

// 4 hardware-PCF taps half a texel apart: a 3x3 tent filter. Normal offset instead of a large depth bias.
float sunShadow(vec3 worldPos, vec3 n, float depth) {
    vec3 p = (uShadowMatrix * vec4(worldPos + n * uShadowNormalOffset, 1.0)).xyz;
    vec2 texel = 0.5 / vec2(textureSize(uShadowMap, 0));
    float lit = texture(uShadowMap, vec3(p.xy + vec2(-texel.x, -texel.y), p.z))
              + texture(uShadowMap, vec3(p.xy + vec2( texel.x, -texel.y), p.z))
              + texture(uShadowMap, vec3(p.xy + vec2(-texel.x,  texel.y), p.z))
              + texture(uShadowMap, vec3(p.xy + vec2( texel.x,  texel.y), p.z));
    return mix(lit * 0.25, 1.0, smoothstep(0.8 * uShadowDistance, uShadowDistance, depth));
}

// The sun (shadowed if uShadows and shadowed) plus the point and spot lights of this pixel's cluster
vec3 directLighting(Surface s, vec3 worldPos, vec3 n, vec3 v, float depth, bool shadowed) {
    float shadow = uShadows && shadowed ? sunShadow(worldPos, n, depth) : 1.0;
    vec3 color = shade(s, n, v, uSunDirection, uSunRadiance * shadow);

    float slice = (uClusterZ.z > 0.5 ? log(max(depth, 1e-4)) : depth) * uClusterZ.x + uClusterZ.y;
    ivec3 cell = clamp(ivec3(ivec2(gl_FragCoord.xy * uClusterTile), int(floor(slice))),
                       ivec3(0), ivec3(ClusterGrid) - 1);
    uvec2 range = clusters[uint(cell.x) + ClusterGrid.x * (uint(cell.y) + ClusterGrid.y * uint(cell.z))];

    for (uint i = 0u; i < range.y; ++i) {
        Light light = lights[clusterLights[range.x + i]];
        vec3 toLight = light.positionInvRangeSq.xyz - worldPos;
        float distSq = dot(toLight, toLight);
        if (distSq * light.positionInvRangeSq.w >= 1.0)
            continue;
        vec3 l = toLight * inversesqrt(max(distSq, 1e-8));
        float cone = clamp(dot(-l, light.directionSpotOffset.xyz) * light.colorSpotScale.w +
                           light.directionSpotOffset.w, 0.0, 1.0);
        float attenuation = distanceFalloff(distSq, light.positionInvRangeSq.w) * cone * cone;
        color += shade(s, n, v, l, light.colorSpotScale.rgb * attenuation);
    }
    return color;
}
