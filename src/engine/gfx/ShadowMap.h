#pragma once

#include <glad/gl.h>

#include <vector>

// Depth-only texture array, one layer per shadow cascade, sampled with hardware comparison
// (sampler2DArrayShadow), so each bilinear lookup is 2x2 PCF. Outside a layer it reads as lit.
// Call release() before the context is destroyed.
class ShadowMap
{
private:
    std::vector<GLuint> m_fbos;  // one per layer
    GLuint m_depth = 0;  // GL_DEPTH_COMPONENT16: half the bandwidth of 24-bit, enough for an orthographic range
    int m_size = 0;
    int m_layers = 0;

public:
    ShadowMap() = default;
    ~ShadowMap();

    ShadowMap(const ShadowMap&) = delete;
    ShadowMap& operator=(const ShadowMap&) = delete;

    // No-op if unchanged; ignores sizes or layer counts <= 0
    void resize(int size, int layers);
    void release();
    void bind(int layer) const;

    GLuint texture() const { return m_depth; }  // GL_TEXTURE_2D_ARRAY
    int size() const       { return m_size; }
    int layers() const     { return m_layers; }
    bool valid() const     { return m_depth != 0; }
};
