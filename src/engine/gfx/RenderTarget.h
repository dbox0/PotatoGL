#pragma once

#include <glad/gl.h>

// Offscreen linear HDR scene color + sRGB display color. GL objects are created on the first resize, so it can be
// constructed before the context exists; call release() before the context is destroyed.
// At scene scale 1 both share one depth buffer. Below 1 the HDR scene has its own smaller depth
// buffer, and resolveDepth() copies it up into the display's for passes drawn over the display.
class RenderTarget
{
private:
    GLuint m_fbo = 0;     // display color + depth
    GLuint m_hdrFbo = 0;  // HDR color + scene depth
    GLuint m_hdr = 0;     // GL_R11F_G11F_B10F, linear scene radiance
    GLuint m_color = 0;      // GL_SRGB8_ALPHA8, written with GL_FRAMEBUFFER_SRGB
    GLuint m_colorView = 0;  // GL_RGBA8 view of m_color: samples the encoded bytes as-is
    GLuint m_depth = 0;
    GLuint m_sceneDepth = 0;  // 0 at scale 1: the scene uses m_depth
    int m_width = 0;
    int m_height = 0;
    int m_sceneWidth = 0;
    int m_sceneHeight = 0;
    float m_sceneScale = 1.0f;

    void createScene();
    void releaseScene();

public:
    RenderTarget() = default;
    ~RenderTarget();

    RenderTarget(const RenderTarget&) = delete;
    RenderTarget& operator=(const RenderTarget&) = delete;

    // No-op if the size is unchanged; ignores sizes <= 0
    void resize(int width, int height);
    // HDR scene size relative to the display, clamped to [0.25, 1]
    void setSceneScale(float scale);
    void release();
    void bind() const;
    void bindHdr() const;
    // Scene depth into the display's depth buffer; no-op at scale 1
    void resolveDepth() const;

    // For UI that draws to a non-sRGB framebuffer (ImGui)
    GLuint displayTexture() const { return m_colorView; }
    GLuint hdrTexture() const     { return m_hdr; }
    GLuint depthBuffer() const    { return m_depth; }
    int width() const             { return m_width; }
    int height() const            { return m_height; }
    int sceneWidth() const        { return m_sceneWidth; }
    int sceneHeight() const       { return m_sceneHeight; }
    bool valid() const            { return m_fbo != 0; }
};
