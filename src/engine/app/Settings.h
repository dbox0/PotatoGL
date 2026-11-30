#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

class Renderer;
struct SDL_Window;

enum class WindowMode
{
    Windowed,
    Borderless,  // fullscreen window at the desktop's resolution
    Fullscreen,  // exclusive fullscreen at width x height
};

enum class VSync
{
    Off,
    On,
    Adaptive,  // tears instead of stuttering when a frame is late; On where unsupported
};

// Sets the renderer's quality settings. Medium fits the minimum target (Intel HD 4600).
enum class QualityLevel
{
    Low,     // Shadows Low, no FXAA
    Medium,  // Shadows Medium, FXAA
    High,    // Shadows High, FXAA
    Ultra,   // Shadows Ultra, FXAA
};

// What a settings menu changes. Saved to userDataDir()/settings.json.
struct GameSettings
{
    WindowMode windowMode = WindowMode::Windowed;
    // The window's size (Windowed) or the display mode (Fullscreen), in screen coordinates
    // (pixels, unless the OS scales the desktop), as resolutions() lists them.
    // 0 = the project's window size, or the desktop's resolution in Fullscreen.
    int width = 0;
    int height = 0;
    float refreshRate = 0.0f;  // Fullscreen; 0 = the highest the display has at that size
    VSync vsync = VSync::On;
    int maxFrameRate = 0;  // frames per second; 0 = no limit (vsync still limits)
    QualityLevel quality = QualityLevel::Medium;
    float renderScale = 1.0f;  // 0.25..1 of the window's resolution for the 3D scene
    // 0..1. Stored for the game and a future audio system; the engine plays no sound yet.
    float masterVolume = 1.0f;
    float musicVolume = 1.0f;
    float effectsVolume = 1.0f;

    bool operator==(const GameSettings&) const = default;
};

struct Resolution
{
    int width = 0;
    int height = 0;
    float refreshRate = 0.0f;  // the highest at that size
};

std::string saveGameSettings(const GameSettings& settings);
// Missing or bad values keep their defaults; nullopt if text isn't a JSON object
std::optional<GameSettings> loadGameSettings(std::string_view text, std::string* error = nullptr);

const char* windowModeName(WindowMode mode);
const char* vsyncName(VSync vsync);
const char* qualityName(QualityLevel quality);

// The settings menu's backend. App puts one in the scene registry's context and applies the
// saved settings at startup; scripts reach it through ctx.settings():
//   GameSettings s = ctx.settings().current();
//   s.windowMode = WindowMode::Borderless;
//   s.quality = QualityLevel::High;
//   ctx.settings().apply(s);  // now
//   ctx.settings().save();    // to disk, for the next start
// In the editor the window keeps its size and mode (the rest applies), and the saved file
// isn't applied at startup, so the editor's own panels keep their settings.
class Settings
{
private:
    SDL_Window* m_window = nullptr;
    Renderer* m_renderer = nullptr;
    GameSettings m_current;
    int m_defaultWidth = 1280;
    int m_defaultHeight = 720;
    bool m_controlsWindow = true;

    void applyWindow();

public:
    Settings() = default;  // headless: apply() only records
    Settings(SDL_Window* window, Renderer* renderer, int defaultWidth, int defaultHeight, bool controlsWindow)
        : m_window(window), m_renderer(renderer), m_defaultWidth(defaultWidth), m_defaultHeight(defaultHeight),
          m_controlsWindow(controlsWindow) {}

    const GameSettings& current() const { return m_current; }
    // Clamps the values, then applies them to the window, vsync and renderer
    void apply(const GameSettings& settings);
    // Reads the file (defaults if missing) into current(), without applying it
    void load();
    bool save(std::string* error = nullptr) const;

    // Fullscreen sizes of the window's display, largest first
    std::vector<Resolution> resolutions() const;
    bool controlsWindow() const { return m_controlsWindow; }

    static std::string path();
    // What a quality level sets on the renderer
    static void applyQuality(Renderer& renderer, QualityLevel quality);
};
