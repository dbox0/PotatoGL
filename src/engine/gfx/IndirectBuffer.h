#pragma once

#include "DrawCommand.h"

#include <vector>

class IndirectBuffer
{
private:
    GLuint m_buffer = 0;
    GLsizeiptr m_capacity = 0;
    GLsizei m_uploadedCount = 0;
    std::vector<DrawElementsIndirectCommand> m_commands;

public:
    explicit IndirectBuffer(GLsizeiptr capacity);
    ~IndirectBuffer();

    IndirectBuffer(const IndirectBuffer&) = delete;
    IndirectBuffer& operator=(const IndirectBuffer&) = delete;

    void clear();
    // baseInstance = first SSBO slot of the group; drawId = baseInstance + gl_InstanceID
    void add(const MeshRange& mesh, GLuint instanceCount, GLuint baseInstance);
    void upload();  // grows the GPU buffer if needed

    // Draws what was last uploaded; GeometryBuffer must be bound
    void draw() const;

    GLsizei size() const { return m_uploadedCount; }
    GLuint buffer() const { return m_buffer; }  // for compute shaders that fill in instance counts
    GLsizeiptr capacity() const { return m_capacity; }
};
