#pragma once

class Renderer;

// The sun's cascaded shadow settings; opened from Window > Shadows
class ShadowsPanel
{
private:
    bool m_open = false;

public:
    static constexpr const char* WindowName = "Shadows";

    bool& open() { return m_open; }
    void draw(Renderer& renderer);
};
