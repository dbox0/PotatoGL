# Shadows

The sun (the Directional Light) casts cascaded shadow maps. Point and spot lights don't cast
shadows. Opaque meshes cast and receive; transparent meshes and sprites only receive.

## Cascades

The first `distance` metres of the view are split into up to 4 slices, each with its own
`size` x `size` depth map (layers of one texture array). Slices near the camera are short,
so close-up shadows get most of the texels. Past `distance` shadows fade out over the last 20%.

Each cascade's map covers the bounding sphere of its slice. The sphere doesn't change size as
the camera turns, and its center snaps to whole texels, so shadow edges don't shimmer while
the camera moves. A pixel picks its cascade by view depth. With `cascadeBlend` above 0 the far
end of each cascade fades into the next one, which hides the seam; pixels in that band sample
two cascades.

## Settings

`Renderer::shadowSettings()`, edited under **Debug > Renderer**:

| Field | |
|---|---|
| `enabled` | Off skips the shadow passes entirely |
| `size` | Per cascade: 512 to 4096 |
| `cascades` | 1 to 4. Each one is another depth pass over the casters in its box |
| `distance` | How far from the camera shadows reach |
| `splitLambda` | 0: equal slices; 1: logarithmic. Around 0.8 suits most scenes |
| `cascadeBlend` | Fraction of each cascade faded into the next; 0 = hard switch |
| `filter` | Tent filter built from hardware-PCF taps: 3x3 (4 taps), 5x5 (9), 7x7 (16). Wider is softer and costs more per pixel |
| `showCascades` | Tints pixels red, green, blue, yellow by cascade |

### Presets

`ShadowSettings::preset(ShadowQuality)`, also in the panel's **Shadow preset** menu:

| Preset | Cascades | Size | Filter | Distance | Blend |
|---|---|---|---|---|---|
| Low | 2 | 1024 | 3x3 | 30 m | off |
| Medium (default) | 3 | 1024 | 3x3 | 50 m | off |
| High | 4 | 2048 | 5x5 | 80 m | 0.1 |
| Ultra | 4 | 4096 | 7x7 | 150 m | 0.1 |

Medium is the default and targets the minimum hardware (Intel HD 4600): 6 MB of shadow maps
and 4 shadow taps per pixel. Ultra uses 128 MB.

## Acne and peter-panning

Receivers sample the map from a point pushed along their normal by 1.5 to 2.5 texels of their
cascade (more for wider filters), plus a small slope-scaled depth bias in the shadow pass.
Thin casters, like a single-sided plane seen edge-on by the sun, can still leak light at large
cascade texel sizes. Lower `distance` or raise `size` to shrink the texels.
