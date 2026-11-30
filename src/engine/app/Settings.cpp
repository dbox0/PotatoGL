#include "Settings.h"

#include "engine/core/Paths.h"
#include "engine/render/Renderer.h"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

using json = nlohmann::ordered_json;

static constexpr int SettingsVersion = 1;

namespace
{
template<typename E, std::size_t N>
std::optional<E> enumFrom(const json& j, const char* const (&names)[N])
{
    if (!j.is_string())
        return std::nullopt;
    for (std::size_t i = 0; i < N; ++i)
        if (j.get<std::string>() == names[i])
            return static_cast<E>(i);
    return std::nullopt;
}

constexpr const char* WindowModeNames[] = {"Windowed", "Borderless", "Fullscreen"};
constexpr const char* VSyncNames[] = {"Off", "On", "Adaptive"};
constexpr const char* QualityNames[] = {"Low", "Medium", "High", "Ultra"};

float volume(float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f; }

GameSettings clamped(GameSettings s)
{
    s.width = std::max(s.width, 0);
    s.height = std::max(s.height, 0);
    if (s.width == 0 || s.height == 0)
        s.width = s.height = 0;
    s.refreshRate = std::isfinite(s.refreshRate) ? std::max(s.refreshRate, 0.0f) : 0.0f;
    s.maxFrameRate = std::clamp(s.maxFrameRate, 0, 1000);
    s.renderScale = std::isfinite(s.renderScale) ? std::clamp(s.renderScale, 0.25f, 1.0f) : 1.0f;
    s.masterVolume = volume(s.masterVolume);
    s.musicVolume = volume(s.musicVolume);
    s.effectsVolume = volume(s.effectsVolume);
    return s;
}
}  // namespace

const char* windowModeName(WindowMode mode) { return WindowModeNames[static_cast<int>(mode)]; }
const char* vsyncName(VSync vsync) { return VSyncNames[static_cast<int>(vsync)]; }
const char* qualityName(QualityLevel quality) { return QualityNames[static_cast<int>(quality)]; }

std::string saveGameSettings(const GameSettings& s)
{
    json j = json::object();
    j["version"] = SettingsVersion;
    j["windowMode"] = windowModeName(s.windowMode);
    j["width"] = s.width;
    j["height"] = s.height;
    j["refreshRate"] = s.refreshRate;
    j["vsync"] = vsyncName(s.vsync);
    j["maxFrameRate"] = s.maxFrameRate;
    j["quality"] = qualityName(s.quality);
    j["renderScale"] = s.renderScale;
    j["masterVolume"] = s.masterVolume;
    j["musicVolume"] = s.musicVolume;
    j["effectsVolume"] = s.effectsVolume;
    return j.dump(2);
}

std::optional<GameSettings> loadGameSettings(std::string_view text, std::string* error)
{
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) {
        if (error)
            *error = "not a JSON object";
        return std::nullopt;
    }
    GameSettings s;
    const auto number = [&](const char* key, auto& out) {
        if (const auto it = j.find(key); it != j.end() && it->is_number())
            out = it->get<std::remove_reference_t<decltype(out)>>();
    };
    if (const auto it = j.find("windowMode"); it != j.end())
        s.windowMode = enumFrom<WindowMode>(*it, WindowModeNames).value_or(s.windowMode);
    if (const auto it = j.find("vsync"); it != j.end())
        s.vsync = enumFrom<VSync>(*it, VSyncNames).value_or(s.vsync);
    if (const auto it = j.find("quality"); it != j.end())
        s.quality = enumFrom<QualityLevel>(*it, QualityNames).value_or(s.quality);
    number("width", s.width);
    number("height", s.height);
    number("refreshRate", s.refreshRate);
    number("maxFrameRate", s.maxFrameRate);
    number("renderScale", s.renderScale);
    number("masterVolume", s.masterVolume);
    number("musicVolume", s.musicVolume);
    number("effectsVolume", s.effectsVolume);
    return clamped(s);
}

std::string Settings::path()
{
    return userDataDir() + "settings.json";
}

void Settings::load()
{
    std::string text;
    m_current = GameSettings{};
    if (!readFile(path(), text))
        return;
    std::string error;
    if (std::optional<GameSettings> loaded = loadGameSettings(text, &error))
        m_current = *loaded;
    else
        SDL_Log("Settings: %s: %s, using the defaults", path().c_str(), error.c_str());
}

bool Settings::save(std::string* error) const
{
    return writeFileAtomic(path(), saveGameSettings(m_current) + "\n", error);
}

void Settings::applyQuality(Renderer& renderer, QualityLevel quality)
{
    const auto shadows = static_cast<Renderer::ShadowQuality>(static_cast<int>(quality));
    const bool showCascades = renderer.shadowSettings().showCascades;
    renderer.shadowSettings() = Renderer::ShadowSettings::preset(shadows);
    renderer.shadowSettings().showCascades = showCascades;
    renderer.postProcess().fxaa = quality != QualityLevel::Low;
}

void Settings::apply(const GameSettings& settings)
{
    m_current = clamped(settings);
    if (m_window && m_controlsWindow)
        applyWindow();
    if (m_window) {
        // VSync needs the window's GL context current, which it is on the main thread
        bool ok = false;
        if (m_current.vsync == VSync::Adaptive)
            ok = SDL_GL_SetSwapInterval(-1);
        if (!ok)
            SDL_GL_SetSwapInterval(m_current.vsync == VSync::Off ? 0 : 1);
    }
    if (m_renderer) {
        applyQuality(*m_renderer, m_current.quality);
        m_renderer->setRenderScale(m_current.renderScale);
    }
}

void Settings::applyWindow()
{
    const SDL_DisplayID display = SDL_GetDisplayForWindow(m_window);
    switch (m_current.windowMode) {
    case WindowMode::Windowed: {
        SDL_SetWindowFullscreen(m_window, false);
        const int w = m_current.width > 0 ? m_current.width : m_defaultWidth;
        const int h = m_current.height > 0 ? m_current.height : m_defaultHeight;
        SDL_SetWindowSize(m_window, w, h);
        SDL_SetWindowPosition(m_window, SDL_WINDOWPOS_CENTERED_DISPLAY(display), SDL_WINDOWPOS_CENTERED_DISPLAY(display));
        break;
    }
    case WindowMode::Borderless:
        SDL_SetWindowFullscreenMode(m_window, nullptr);
        SDL_SetWindowFullscreen(m_window, true);
        break;
    case WindowMode::Fullscreen: {
        SDL_DisplayMode mode{};
        bool found = false;
        if (m_current.width > 0)
            found = SDL_GetClosestFullscreenDisplayMode(display, m_current.width, m_current.height,
                                                        m_current.refreshRate, false, &mode);
        if (!found) {
            if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display)) {
                mode = *desktop;
                found = true;
            }
        }
        SDL_SetWindowFullscreenMode(m_window, found ? &mode : nullptr);
        SDL_SetWindowFullscreen(m_window, true);
        break;
    }
    }
    SDL_SyncWindow(m_window);
}

std::vector<Resolution> Settings::resolutions() const
{
    std::vector<Resolution> out;
    if (!m_window)
        return out;
    int count = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(m_window), &count);
    if (!modes)
        return out;
    for (int i = 0; i < count; ++i) {
        const SDL_DisplayMode& m = *modes[i];
        auto it = std::find_if(out.begin(), out.end(), [&](const Resolution& r) { return r.width == m.w && r.height == m.h; });
        if (it == out.end())
            out.push_back({m.w, m.h, m.refresh_rate});
        else
            it->refreshRate = std::max(it->refreshRate, m.refresh_rate);
    }
    SDL_free(modes);
    std::sort(out.begin(), out.end(), [](const Resolution& a, const Resolution& b) {
        return a.width != b.width ? a.width > b.width : a.height > b.height;
    });
    return out;
}
