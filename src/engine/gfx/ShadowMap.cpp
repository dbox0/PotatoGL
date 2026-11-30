#include "ShadowMap.h"

ShadowMap::~ShadowMap()
{
    release();
}

void ShadowMap::release()
{
    if (m_depth == 0)
        return;
    glDeleteFramebuffers(static_cast<GLsizei>(m_fbos.size()), m_fbos.data());
    glDeleteTextures(1, &m_depth);
    m_fbos.clear();
    m_depth = 0;
    m_size = m_layers = 0;
}

void ShadowMap::resize(int size, int layers)
{
    if (size <= 0 || layers <= 0 || (size == m_size && layers == m_layers))
        return;
    release();
    m_size = size;
    m_layers = layers;

    glGenTextures(1, &m_depth);
    glBindTexture(GL_TEXTURE_2D_ARRAY, m_depth);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT16, size, size, layers);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    const GLfloat border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    glTexParameterfv(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BORDER_COLOR, border);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

    // One framebuffer per layer: switching framebuffers is cheaper than re-attaching
    m_fbos.resize(static_cast<std::size_t>(layers));
    glGenFramebuffers(layers, m_fbos.data());
    for (int layer = 0; layer < layers; ++layer) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_fbos[static_cast<std::size_t>(layer)]);
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, m_depth, 0, layer);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void ShadowMap::bind(int layer) const
{
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbos[static_cast<std::size_t>(layer)]);
}
