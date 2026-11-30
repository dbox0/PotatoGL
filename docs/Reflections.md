# Reflections

Lit materials get their specular ambient from prefiltered cubemaps: rough surfaces see a
blurred environment, smooth ones a sharp mirror image. The diffuse ambient is still the
Skybox's hemisphere colors.

## The sky

By default every surface reflects the sky. Whatever the Skybox draws (procedural, HDRI,
custom shader or solid color) is rendered into a 128px cubemap and prefiltered (GGX, one mip
per roughness step). This happens again whenever the sky looks different: its settings, the
sun's direction or color, a reloaded HDRI or shader. Animated custom skies are captured once,
not every frame. The Skybox's `reflectionIntensity` scales the sky's reflection.

## Reflection Probes

Indoors, or anywhere the sky shouldn't show, add a **Reflection Probe** (Add Component >
Rendering) and bake it.

| Field | |
|---|---|
| `boxSize`, `boxOffset` | The influence box: axis-aligned in world space, centred on the object's position plus the offset. Rotation and scale don't apply |
| `blendDistance` | The probe fades in over this distance inside the box's faces |
| `boxProjection` | Reflections are projected onto the box's walls instead of sitting at infinity. Use it for rooms, with the box fitted to the walls |
| `importance` | Where boxes overlap, higher importance wins, then the smaller box. Probes cover what they reach and leave the rest to the next probe, then the sky |
| `intensity` | Scales the probe's reflection |
| `nearClip`, `farClip` | The bake's capture range |
| `texture` | The baked cubemap. You can also assign any panorama or cubemap strip yourself |

**Baking:** use **Lighting > Bake Reflection Probes** for all of them, or the **Bake** button
in the probe's inspector for the selected ones. Save the scene first. Each probe captures the
scene from its position at 256px per face (lights, shadows, sky and sprites; reflections come
from the sky only, no other probes) and writes `<scene folder>/<scene name>/ReflectionProbe-<id>.hdr`.
The probe's `texture` is set to that file, as one undo step. Baking again overwrites the file,
and surfaces pick it up right away.

The file is a **cubemap strip**: the six faces side by side in GL order (+X, -X, +Y, -Y, +Z,
-Z), each upright. Any `.hdr` six times as wide as it is tall is read as one, so a strip also
works as a Skybox texture.

Selected probes show their box in the Scene view, with the inner box where the blend reaches
full weight.

## Limits

- Probes are evaluated per pixel: each one costs a box test, and a cubemap read where it
  covers the pixel. A few dozen are fine.
- All cubemaps share one array at 128px per face (`Renderer::Config::reflectionSize`).
- Thumbnails still use the hemisphere colors.
- No realtime probes yet: a probe shows what it saw when it was baked.
