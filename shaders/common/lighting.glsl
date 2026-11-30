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

layout(binding = 1) uniform sampler2DArrayShadow uShadowMap;  // one layer per cascade

uniform vec3 uSunDirection;  // towards the light
uniform vec3 uSunRadiance;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform vec4 uEye;        // w = 1: camera position; w = 0: direction towards an orthographic camera
uniform vec4 uViewDepth;  // view-space depth = dot(xyz, worldPos) + w
uniform vec2 uClusterTile;  // tiles per pixel
uniform vec3 uClusterZ;     // slice = f(depth) * x + y, f = log when z = 1

// Renderer::CascadeUniforms
const int MaxCascades = 4;
uniform bool uShadows;
uniform mat3 uShadowRotation;              // world to light space, shared by every cascade
uniform vec4 uCascadeScale[MaxCascades];   // xyz: light space to uv + depth; w: normal offset in metres
uniform vec4 uCascadeOffset[MaxCascades];
uniform vec4 uCascadeSplits;               // view-space depth where each cascade ends
uniform int uCascadeCount;
uniform float uCascadeBlend;               // fraction of a cascade's range faded into the next one
uniform int uShadowFilter;                 // Renderer::ShadowFilter: 0 = 3x3, 1 = 5x5, 2 = 7x7
uniform float uShadowDistance;
uniform bool uShowCascades;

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

// Tent-filtered PCF from bilinear hardware-PCF taps placed and weighted so they sum to a
// 3x3, 5x5 or 7x7 tent (Castano 2013, "Shadow Mapping Summary"): 4, 9 or 16 taps
float shadowTap(vec2 base, vec2 offset, vec2 texel, float layer, float depth) {
    return texture(uShadowMap, vec4(base + offset * texel, layer, depth));
}

float shadowPcf(vec3 p, float layer) {
    vec2 size = vec2(textureSize(uShadowMap, 0).xy);
    vec2 texel = 1.0 / size;
    vec2 uv = p.xy * size;
    vec2 base = floor(uv + 0.5);
    vec2 st = uv + 0.5 - base;
    base = (base - 0.5) * texel;
    float s = st.x, t = st.y;
    float sum = 0.0;

    if (uShadowFilter == 0) {
        vec2 uw = vec2(3.0 - 2.0 * s, 1.0 + 2.0 * s);
        vec2 u = vec2((2.0 - s) / uw.x - 1.0, s / uw.y + 1.0);
        vec2 vw = vec2(3.0 - 2.0 * t, 1.0 + 2.0 * t);
        vec2 v = vec2((2.0 - t) / vw.x - 1.0, t / vw.y + 1.0);
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i)
                sum += uw[i] * vw[j] * shadowTap(base, vec2(u[i], v[j]), texel, layer, p.z);
        return sum * (1.0 / 16.0);
    }
    if (uShadowFilter == 1) {
        vec3 uw = vec3(4.0 - 3.0 * s, 7.0, 1.0 + 3.0 * s);
        vec3 u = vec3((3.0 - 2.0 * s) / uw.x - 2.0, (3.0 + s) / uw.y, s / uw.z + 2.0);
        vec3 vw = vec3(4.0 - 3.0 * t, 7.0, 1.0 + 3.0 * t);
        vec3 v = vec3((3.0 - 2.0 * t) / vw.x - 2.0, (3.0 + t) / vw.y, t / vw.z + 2.0);
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
                sum += uw[i] * vw[j] * shadowTap(base, vec2(u[i], v[j]), texel, layer, p.z);
        return sum * (1.0 / 144.0);
    }
    vec4 uw = vec4(5.0 * s - 6.0, 11.0 * s - 28.0, -(11.0 * s + 17.0), -(5.0 * s + 1.0));
    vec4 u = vec4((4.0 * s - 5.0) / uw.x - 3.0, (4.0 * s - 16.0) / uw.y - 1.0,
                  -(7.0 * s + 5.0) / uw.z + 1.0, -s / uw.w + 3.0);
    vec4 vw = vec4(5.0 * t - 6.0, 11.0 * t - 28.0, -(11.0 * t + 17.0), -(5.0 * t + 1.0));
    vec4 v = vec4((4.0 * t - 5.0) / vw.x - 3.0, (4.0 * t - 16.0) / vw.y - 1.0,
                  -(7.0 * t + 5.0) / vw.z + 1.0, -t / vw.w + 3.0);
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            sum += uw[i] * vw[j] * shadowTap(base, vec2(u[i], v[j]), texel, layer, p.z);
    return sum * (1.0 / 2704.0);
}

// The cascade covering a view-space depth: the first whose split lies beyond it
int shadowCascade(float depth) {
    int cascade = int(dot(vec4(greaterThan(vec4(depth), uCascadeSplits)), vec4(1.0)));
    return min(cascade, uCascadeCount - 1);
}

// lightPos, lightNormal: in light space. Normal offset (scaled to the cascade's texels)
// instead of a large depth bias.
float cascadeShadow(int cascade, vec3 lightPos, vec3 lightNormal) {
    vec4 scale = uCascadeScale[cascade];
    vec3 p = (lightPos + lightNormal * scale.w) * scale.xyz + uCascadeOffset[cascade].xyz;
    return shadowPcf(p, float(cascade));
}

float sunShadow(vec3 worldPos, vec3 n, float depth) {
    vec3 lightPos = uShadowRotation * worldPos;
    vec3 lightNormal = uShadowRotation * n;
    int cascade = shadowCascade(depth);
    float lit = cascadeShadow(cascade, lightPos, lightNormal);

    // Fade into the next cascade over the far end of this one's range
    if (cascade + 1 < uCascadeCount && uCascadeBlend > 0.0) {
        float end = uCascadeSplits[cascade];
        float start = cascade > 0 ? uCascadeSplits[cascade - 1] : 0.0;
        float band = uCascadeBlend * (end - start);
        float w = clamp((depth - (end - band)) / band, 0.0, 1.0);
        if (w > 0.0)
            lit = mix(lit, cascadeShadow(cascade + 1, lightPos, lightNormal), w);
    }
    return mix(lit, 1.0, smoothstep(0.8 * uShadowDistance, uShadowDistance, depth));
}

// Debug view: red, green, blue, yellow by cascade; untinted past the shadow distance
vec3 cascadeTint(float depth) {
    if (!uShadows || depth > uShadowDistance)
        return vec3(1.0);
    const vec3 tints[MaxCascades] = vec3[](vec3(1.0, 0.35, 0.35), vec3(0.35, 1.0, 0.35),
                                           vec3(0.35, 0.5, 1.0), vec3(1.0, 1.0, 0.35));
    return tints[shadowCascade(depth)];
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
