#pragma once

#include <string>

struct OverlayContext;

// Frame time, editor camera, renderer and animation stats; opened from Window > Debug
class DebugPanel
{
private:
    bool m_open = false;
    bool m_showDemo = false;
    bool m_vsync = true;
    std::string m_glVersion;
    std::string m_glRenderer;

public:
    static constexpr const char* WindowName = "Debug";

    bool& open() { return m_open; }
    void init();
    void draw(const OverlayContext& context);
};
