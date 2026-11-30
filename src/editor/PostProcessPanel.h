#pragma once

class Renderer;

// Renderer post-processing settings; opened from Window > Post Processing
class PostProcessPanel
{
private:
    bool m_open = false;

public:
    static constexpr const char* WindowName = "Post Processing";

    bool& open() { return m_open; }
    void draw(Renderer& renderer);
};
