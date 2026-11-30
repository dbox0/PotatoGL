# Settings

`Settings` is the backend for a settings menu. It handles:

- window mode and resolution
- vsync and a frame rate limit
- a quality preset and render scale
- volumes

It saves to `settings.json` in the user's data folder, next to the save slots (see
[SaveGame.md](SaveGame.md)). A packaged game applies the saved file at startup.

```cpp
struct SettingsMenu
{
    int dummy = 0;

    void applyClicked(ScriptContext& ctx, int resolutionIndex, bool fullscreen)
    {
        GameSettings s = ctx.settings().current();
        const std::vector<Resolution> sizes = ctx.settings().resolutions();
        if (resolutionIndex < static_cast<int>(sizes.size())) {
            s.width = sizes[resolutionIndex].width;
            s.height = sizes[resolutionIndex].height;
        }
        s.windowMode = fullscreen ? WindowMode::Fullscreen : WindowMode::Windowed;
        s.quality = QualityLevel::High;
        s.vsync = VSync::On;
        ctx.settings().apply(s);  // takes effect now
        ctx.settings().save();    // and at the next start
    }
};
```

## GameSettings

| Field | Default | Meaning |
| --- | --- | --- |
| `windowMode` | `Windowed` | `Windowed`, `Borderless` (fullscreen at the desktop resolution), or `Fullscreen` (exclusive) |
| `width`, `height` | `0` | Window size (Windowed) or display mode (Fullscreen). `0` = the project's window size, or the desktop resolution |
| `refreshRate` | `0` | Fullscreen only. `0` = the highest rate the display has at that size |
| `vsync` | `On` | `Off`, `On`, or `Adaptive` (tears instead of stuttering when a frame is late; falls back to `On` where unsupported) |
| `maxFrameRate` | `0` | Frames per second. `0` = no limit, though vsync still limits |
| `quality` | `Medium` | `Low`, `Medium`, `High` or `Ultra`. See below |
| `renderScale` | `1` | 0.25 to 1: the fraction of the window's resolution the 3D scene renders at |
| `masterVolume`, `musicVolume`, `effectsVolume` | `1` | 0 to 1. Stored only: the engine plays no sound yet |

`apply()` clamps each value into its range. When a file is loaded, any value that is
missing or broken keeps its default.

## Quality levels

| Level | Shadows | FXAA |
| --- | --- | --- |
| `Low` | 2 cascades of 1024 px, 30 m | off |
| `Medium` | 3 cascades of 1024 px, 50 m | on |
| `High` | 4 cascades of 2048 px, 80 m, blended | on |
| `Ultra` | 4 cascades of 4096 px, 150 m, blended | on |

`Medium` is the default. It fits the minimum target, Intel HD 4600.
`Settings::applyQuality(renderer, level)` applies a level. To read the current level for
your own effects, use `ctx.settings().current().quality`.

## Other calls

| Call | Does |
| --- | --- |
| `current()` | The settings in effect |
| `apply(s)` | Applies `s` now: window, vsync, renderer |
| `save()` | Writes `current()` to disk |
| `load()` | Reads the file into `current()` without applying it |
| `resolutions()` | Fullscreen sizes of the window's display, largest first, each with its highest refresh rate |

## In the editor

Some settings behave differently in the editor:

- `apply()` leaves the editor window's size and mode alone. Vsync, quality and render
  scale do apply.
- The saved file isn't applied at startup, so the editor's Shadows and Post Processing
  panels keep their own values until a script calls `apply()`.
