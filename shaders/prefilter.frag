#version 430 core
// One face of one mip of a reflection cubemap: the source radiance convolved with the GGX lobe
// for this mip's roughness, assuming n = v = r (Karis 2013). Drawn with skybox.vert, whose
// uRayBasis maps the face's NDC to its cube directions. Filtered importance sampling (Krivanek
// and Colbert 2008): each sample reads a source mip as wide as its share of the lobe, so few
// samples give a smooth result without fireflies from small bright spots like the sun.
in vec3 vDirection;
out vec4 FragColor;

layout(binding = 0) uniform samplerCube uSource;  // mipmapped
uniform float uRoughness;   // perceptual; 0 = mirror
uniform float uSourceSize;  // face size of the source's mip 0
uniform float uTargetSize;  // face size being written

const float PI = 3.14159265;
const uint SampleCount = 64u;

vec2 hammersley(uint i, uint count) {
    uint bits = bitfieldReverse(i);
    return vec2(float(i) / float(count), float(bits) * 2.3283064365386963e-10);
}

void main() {
    vec3 n = normalize(vDirection);
    // Mirror: a resample, from the source mip nearest the target's texel size
    float baseLod = max(log2(uSourceSize / uTargetSize), 0.0);
    if (uRoughness <= 0.0) {
        FragColor = vec4(textureLod(uSource, n, baseLod).rgb, 1.0);
        return;
    }

    float a = uRoughness * uRoughness;
    float a2 = a * a;
    vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tx = normalize(cross(up, n));
    vec3 ty = cross(n, tx);
    float texelSolidAngle = 4.0 * PI / (6.0 * uSourceSize * uSourceSize);

    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (uint i = 0u; i < SampleCount; ++i) {
        vec2 xi = hammersley(i, SampleCount);
        float phi = 2.0 * PI * xi.x;
        float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (a2 - 1.0) * xi.y));
        float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
        vec3 h = tx * (cos(phi) * sinTheta) + ty * (sin(phi) * sinTheta) + n * cosTheta;
        vec3 l = 2.0 * dot(n, h) * h - n;
        float nl = dot(n, l);
        if (nl <= 0.0)
            continue;
        // pdf of l = D(h) * nh / (4 vh), and vh = nh here
        float nh = cosTheta;
        float d = (nh * a2 - nh) * nh + 1.0;
        float pdf = a2 / (PI * d * d) * 0.25;
        float sampleSolidAngle = 1.0 / (float(SampleCount) * pdf + 1e-6);
        float lod = max(0.5 * log2(sampleSolidAngle / texelSolidAngle) + 1.0, baseLod);
        sum += textureLod(uSource, l, lod).rgb * nl;
        weight += nl;
    }
    FragColor = vec4(sum / max(weight, 1e-4), 1.0);
}
