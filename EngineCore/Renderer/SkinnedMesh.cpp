#include "Renderer/SkinnedMesh.h"
#include "Renderer/GLApi.h"

#include <cstddef>

namespace fps::renderer {

SkinnedMesh::~SkinnedMesh() {
    Destroy();
}

SkinnedMesh::SkinnedMesh(SkinnedMesh&& other) noexcept
    : m_vao(other.m_vao)
    , m_vbo(other.m_vbo)
    , m_ebo(other.m_ebo)
    , m_indexCount(other.m_indexCount) {
    other.m_vao = 0;
    other.m_vbo = 0;
    other.m_ebo = 0;
    other.m_indexCount = 0;
}

SkinnedMesh& SkinnedMesh::operator=(SkinnedMesh&& other) noexcept {
    if (this != &other) {
        Destroy();
        m_vao = other.m_vao;
        m_vbo = other.m_vbo;
        m_ebo = other.m_ebo;
        m_indexCount = other.m_indexCount;
        other.m_vao = 0;
        other.m_vbo = 0;
        other.m_ebo = 0;
        other.m_indexCount = 0;
    }
    return *this;
}

bool SkinnedMesh::Create(const std::vector<assets::SkinnedVertex>& vertices, const std::vector<uint32_t>& indices) {
    Destroy();
    if (vertices.empty() || indices.empty()) {
        return false;
    }

    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glGenBuffers(1, &m_ebo);

    glBindVertexArray(m_vao);

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(assets::SkinnedVertex)),
                 vertices.data(),
                 GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)),
                 indices.data(),
                 GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(assets::SkinnedVertex),
                          reinterpret_cast<void*>(offsetof(assets::SkinnedVertex, position)));

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(assets::SkinnedVertex),
                          reinterpret_cast<void*>(offsetof(assets::SkinnedVertex, normal)));

    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(assets::SkinnedVertex),
                          reinterpret_cast<void*>(offsetof(assets::SkinnedVertex, uv)));

    glEnableVertexAttribArray(3);
    glVertexAttribIPointer(3, 4, GL_UNSIGNED_INT, sizeof(assets::SkinnedVertex),
                           reinterpret_cast<void*>(offsetof(assets::SkinnedVertex, boneIndices)));

    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(assets::SkinnedVertex),
                          reinterpret_cast<void*>(offsetof(assets::SkinnedVertex, boneWeights)));

    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, sizeof(assets::SkinnedVertex),
                          reinterpret_cast<void*>(offsetof(assets::SkinnedVertex, uv2)));

    glBindVertexArray(0);

    m_indexCount = static_cast<uint32_t>(indices.size());
    return m_vao != 0;
}

void SkinnedMesh::Destroy() {
    if (m_ebo != 0) {
        glDeleteBuffers(1, &m_ebo);
        m_ebo = 0;
    }
    if (m_vbo != 0) {
        glDeleteBuffers(1, &m_vbo);
        m_vbo = 0;
    }
    if (m_vao != 0) {
        glDeleteVertexArrays(1, &m_vao);
        m_vao = 0;
    }
    m_indexCount = 0;
    m_instAttribsEnabled = false;
}

void SkinnedMesh::Draw() const {
    if (m_vao == 0 || m_indexCount == 0) {
        return;
    }
    glBindVertexArray(m_vao);
    if (m_instAttribsEnabled) {
        for (uint32_t loc = 6u; loc <= 11u; ++loc) {
            glVertexAttribDivisor(loc, 0);
            glDisableVertexAttribArray(loc);
        }
        m_instAttribsEnabled = false;
    }
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(m_indexCount), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void SkinnedMesh::DrawInstanced(uint32_t instanceVbo, uint32_t instanceCount, uint32_t stride, size_t baseOffsetBytes) const {
    if (m_vao == 0 || m_indexCount == 0 || instanceVbo == 0 || instanceCount == 0) {
        return;
    }
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo);
    const GLsizei s = static_cast<GLsizei>(stride);
    const uintptr_t base = static_cast<uintptr_t>(baseOffsetBytes);
    // Locations 6, 7, 8, 9: per-instance mat4 model; 10: vec4 tint; 11: vec4 lightmapST
    if (!m_instAttribsEnabled) {
        for (uint32_t loc = 6u; loc <= 11u; ++loc) {
            glEnableVertexAttribArray(loc);
            glVertexAttribDivisor(loc, 1);
        }
        m_instAttribsEnabled = true;
    }
    for (uint32_t col = 0; col < 4; ++col) {
        glVertexAttribPointer(6u + col, 4, GL_FLOAT, GL_FALSE, s, reinterpret_cast<void*>(base + static_cast<uintptr_t>(col * 16u)));
    }
    glVertexAttribPointer(10, 4, GL_FLOAT, GL_FALSE, s, reinterpret_cast<void*>(base + static_cast<uintptr_t>(64u)));
    glVertexAttribPointer(11, 4, GL_FLOAT, GL_FALSE, s, reinterpret_cast<void*>(base + static_cast<uintptr_t>(80u)));

    glDrawElementsInstanced(GL_TRIANGLES,
                            static_cast<GLsizei>(m_indexCount),
                            GL_UNSIGNED_INT,
                            nullptr,
                            static_cast<GLsizei>(instanceCount));
    glBindVertexArray(0);
}

} // namespace fps::renderer
