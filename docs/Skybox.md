# Skybox

The background is drawn after the opaque scene, wherever nothing else covered the far plane,
so it costs one fullscreen triangle over the visible sky only.

Add a **Skybox** component (Add Component > Rendering) to any object. The first enabled one in
the scene is used; without one the default procedural sky is drawn.

| Type | What it draws |
|---|---|
| Procedural | Zenith/horizon gradient, ground color below the horizon, a sun disk at the Directional Light |
| Cubemap (HDRI) | `texture`: an equirectangular (2:1) panorama, `.hdr` or an 8-bit image, converted to a cubemap on load and hot reloaded |
| Custom Shader | `shader`: your fragment shader. `texture` is optional and bound as `uSkybox` |
| Solid Color | `color`; no sky pass |

`tint`, `intensity` and `rotation` (degrees about +Y) apply to every type. With
`ambientFromSky` the hemisphere ambient follows the sky: the panorama's averaged upper and
lower halves, or the procedural colors. Turn it off to set `ambientSky` / `ambientGround`
yourself. All colors are linear.

The sky is also what surfaces reflect, wherever no Reflection Probe covers them;
`reflectionIntensity` scales it. See [Reflections](Reflections.md).

## Custom skybox shaders

A skybox shader is a fragment shader in your assets. The engine supplies the vertex shader
(`shaders/skybox.vert`). Shaders hot reload; compile errors show in the Debug panel, and the
procedural sky stands in until the shader compiles.

```glsl
#version 430 core
in vec3 vDirection;   // world-space view ray, rotated by the Skybox's rotation; not normalized
out vec4 FragColor;   // linear HDR radiance; exposure and tonemapping come later

// Declare only what you use; the renderer sets these when present
layout(binding = 0) uniform samplerCube uSkybox;  // the Skybox's texture, if any
uniform vec3 uZenithColor;
uniform vec3 uHorizonColor;
uniform vec3 uGroundColor;
uniform vec3 uSunDirection;  // towards the sun, same space as vDirection
uniform vec3 uSunRadiance;   // 0 without a Directional Light
uniform float uSunSize;
uniform vec3 uTint;
uniform float uIntensity;
uniform float uTime;         // seconds since startup

void main() {
    vec3 d = normalize(vDirection);
    // A slowly turning two-tone sky
    float bands = 0.5 + 0.5 * sin(atan(d.z, d.x) * 6.0 + uTime * 0.2);
    vec3 sky = mix(uHorizonColor, uZenithColor, max(d.y, 0.0)) * mix(0.8, 1.0, bands);
    FragColor = vec4(mix(sky, uGroundColor, step(d.y, 0.0)) * uTint * uIntensity, 1.0);
}
```

`shaders/skybox/procedural.frag` and `shaders/skybox/cubemap.frag` are the built-in ones and
follow the same contract.
