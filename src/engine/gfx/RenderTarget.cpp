#include "RenderTarget.h"

#include <algorithm>
#include <cmath>

RenderTarget::~RenderTarget()
{
    release();
}

void RenderTarget::release()
{
    if (m_fbo == 0)
        return;
    releaseScene();
    glDeleteFramebuffers(1, &m_fbo);
    const GLuint textures[] = {m_colorView, m_color};
    glDeleteTextures(2, textures);
    glDeleteRenderbuffers(1, &m_depth);
    m_fbo = m_color = m_colorView = m_depth = 0;
    m_width = m_height = 0;
}

void RenderTarget::releaseScene()
{
    glDeleteFramebuffers(1, &m_hdrFbo);
    glDeleteTextures(1, &m_hdr);
    glDeleteRenderbuffers(1, &m_sceneDepth);
    m_hdrFbo = m_hdr = m_sceneDepth = 0;
    m_sceneWidth = m_sceneHeight = 0;
}

void RenderTarget::resize(int width, int height)
{
    if (width <= 0 || height <= 0 || (width == m_width && height == m_height))
        return;
    release();
    m_width = width;
    m_height = height;

    // Texture views need immutable storage
    glGenTextures(1, &m_color);
    glBindTexture(GL_TEXTURE_2D, m_color);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_SRGB8_ALPHA8, width, height);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glGenTextures(1, &m_colorView);
    glTextureView(m_colorView, GL_TEXTURE_2D, m_color, GL_RGBA8, 0, 1, 0, 1);
    glBindTexture(GL_TEXTURE_2D, m_colorView);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenRenderbuffers(1, &m_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, m_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_color, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_depth);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    createScene();
}

void RenderTarget::setSceneScale(float scale)
{
    scale = std::clamp(scale, 0.25f, 1.0f);
    if (scale == m_sceneScale)
        return;
    m_sceneScale = scale;
    if (m_fbo == 0)
        return;
    releaseScene();
    createScene();
}

void RenderTarget::createScene()
{
    const bool scaled = m_sceneScale < 1.0f;
    m_sceneWidth = scaled ? std::max(1, static_cast<int>(std::lround(m_width * m_sceneScale))) : m_width;
    m_sceneHeight = scaled ? std::max(1, static_cast<int>(std::lround(m_height * m_sceneScale))) : m_height;

    // 4 bytes/pixel: half the bandwidth of RGBA16F, no alpha needed
    glGenTextures(1, &m_hdr);
    glBindTexture(GL_TEXTURE_2D, m_hdr);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R11F_G11F_B10F, m_sceneWidth, m_sceneHeight);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    GLuint depth = m_depth;
    if (scaled) {
        // Same format as m_depth: glBlitFramebuffer copies depth only between matching formats
        glGenRenderbuffers(1, &m_sceneDepth);
        glBindRenderbuffer(GL_RENDERBUFFER, m_sceneDepth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, m_sceneWidth, m_sceneHeight);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        depth = m_sceneDepth;
    }

    glGenFramebuffers(1, &m_hdrFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_hdrFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_hdr, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void RenderTarget::bind() const
{
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
}

void RenderTarget::bindHdr() const
{
    glBindFramebuffer(GL_FRAMEBUFFER, m_hdrFbo);
}

void RenderTarget::resolveDepth() const
{
    if (m_sceneDepth == 0)
        return;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_hdrFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_fbo);
    glBlitFramebuffer(0, 0, m_sceneWidth, m_sceneHeight, 0, 0, m_width, m_height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
