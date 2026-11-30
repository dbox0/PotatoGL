#version 430 core
// Default sky: zenith-to-horizon gradient, ground below, sun disk and halo.
//
// Skybox shader contract (custom skybox shaders follow it too, see docs/Skybox.md):
//   in vec3 vDirection: world-space view ray, not normalized (rotated by the Skybox's rotation)
//   out vec4 FragColor: linear HDR radiance; exposure and tonemapping come later
// Uniforms the renderer sets when a shader declares them:
//   samplerCube uSkybox (binding 0), vec3 uZenithColor, uHorizonColor, uGroundColor,
//   vec3 uSunDirection (towards the sun, same space as vDirection), vec3 uSunRadiance (0: no sun),
//   float uSunSize, vec3 uTint, float uIntensity, float uTime (seconds since startup)
in vec3 vDirection;
out vec4 FragColor;

uniform vec3 uZenithColor;
uniform vec3 uHorizonColor;
uniform vec3 uGroundColor;
uniform vec3 uSunDirection;
uniform vec3 uSunRadiance;
uniform float uSunSize;
uniform vec3 uTint;
uniform float uIntensity;

void main() {
    vec3 d = normalize(vDirection);
    float h = d.y;

    vec3 sky = mix(uHorizonColor, uZenithColor, sqrt(max(h, 0.0)));
    vec3 color = mix(sky, uGroundColor, 1.0 - smoothstep(-0.03, 0.0, h));

    if (uSunSize > 0.0) {
        float c = dot(d, normalize(uSunDirection));
        // 1 - cos(angle) ~ angle^2 / 2; the disk is ~1 degree across at size 1
        float r = 0.0087 * uSunSize;
        float disk = 1.0 - smoothstep(0.5 * r * r * 0.7, 0.5 * r * r, 1.0 - c);
        float halo = pow(max(c, 0.0), 600.0 / uSunSize) * 0.6 + pow(max(c, 0.0), 12.0) * 0.06;
        color += uSunRadiance * (disk * 40.0 + halo) * smoothstep(-0.02, 0.01, h);
    }
    FragColor = vec4(color * uTint * uIntensity, 1.0);
}
