#include "Renderer/Mesh.h"
#include "Renderer/GLApi.h"

#include <cmath>
#include <cstddef>

namespace fps::renderer {

Mesh::~Mesh() {
    Destroy();
}

Mesh::Mesh(Mesh&& other) noexcept
    : m_vao(other.m_vao)
    , m_vbo(other.m_vbo)
    , m_ebo(other.m_ebo)
    , m_indexCount(other.m_indexCount) {
    other.m_vao = 0;
    other.m_vbo = 0;
    other.m_ebo = 0;
    other.m_indexCount = 0;
}

Mesh& Mesh::operator=(Mesh&& other) noexcept {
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

bool Mesh::Create(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
    Destroy();

    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glGenBuffers(1, &m_ebo);

    glBindVertexArray(m_vao);

    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)),
                 vertices.data(),
                 GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)),
                 indices.data(),
                 GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, position)));

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, normal)));

    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, uv)));

    glBindVertexArray(0);

    m_indexCount = static_cast<uint32_t>(indices.size());
    return m_vao != 0;
}

void Mesh::Destroy() {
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

void Mesh::Draw() const {
    if (m_vao == 0 || m_indexCount == 0) {
        return;
    }
    glBindVertexArray(m_vao);
    if (m_instAttribsEnabled) {
        for (uint32_t loc = 3u; loc <= 7u; ++loc) {
            glVertexAttribDivisor(loc, 0);
            glDisableVertexAttribArray(loc);
        }
        m_instAttribsEnabled = false;
    }
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(m_indexCount), GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void Mesh::DrawInstanced(uint32_t instanceVbo, uint32_t instanceCount, uint32_t strideBytes, size_t baseOffsetBytes) const {
    if (m_vao == 0 || m_indexCount == 0 || instanceCount == 0) {
        return;
    }
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo);
    const uintptr_t base = static_cast<uintptr_t>(baseOffsetBytes);

    // locations 3..6 = mat4 model (4 x vec4), location 7 = vec4 tint
    if (!m_instAttribsEnabled) {
        for (uint32_t loc = 3u; loc <= 7u; ++loc) {
            glEnableVertexAttribArray(loc);
            glVertexAttribDivisor(loc, 1);
        }
        m_instAttribsEnabled = true;
    }
    for (uint32_t col = 0; col < 4; ++col) {
        glVertexAttribPointer(3u + col, 4, GL_FLOAT, GL_FALSE, static_cast<GLsizei>(strideBytes),
                              reinterpret_cast<void*>(base + static_cast<uintptr_t>(col * 16u)));
    }
    glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, static_cast<GLsizei>(strideBytes),
                          reinterpret_cast<void*>(base + static_cast<uintptr_t>(64u)));

    glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(m_indexCount), GL_UNSIGNED_INT, nullptr,
                            static_cast<GLsizei>(instanceCount));
    glBindVertexArray(0);
}

Mesh Mesh::CreateBox(const glm::vec3& size, float uvScale) {
    const float hx = size.x * 0.5f;
    const float hy = size.y * 0.5f;
    const float hz = size.z * 0.5f;

    const float ux = size.x / uvScale;
    const float uy = size.y / uvScale;
    const float uz = size.z / uvScale;

    std::vector<Vertex> vertices;
    vertices.reserve(24);
    std::vector<uint32_t> indices;
    indices.reserve(36);

    auto addFace = [&](const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3,
                       const glm::vec3& n, float uLen, float vLen) {
        const uint32_t base = static_cast<uint32_t>(vertices.size());
        vertices.push_back({p0, n, {0.0f, 0.0f}});
        vertices.push_back({p1, n, {uLen, 0.0f}});
        vertices.push_back({p2, n, {uLen, vLen}});
        vertices.push_back({p3, n, {0.0f, vLen}});
        indices.push_back(base + 0);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
        indices.push_back(base + 0);
        indices.push_back(base + 2);
        indices.push_back(base + 3);
    };

    // +Z (front)
    addFace({-hx, -hy,  hz}, { hx, -hy,  hz}, { hx,  hy,  hz}, {-hx,  hy,  hz}, { 0,  0,  1}, ux, uy);
    // -Z (back)
    addFace({ hx, -hy, -hz}, {-hx, -hy, -hz}, {-hx,  hy, -hz}, { hx,  hy, -hz}, { 0,  0, -1}, ux, uy);
    // +X (right)
    addFace({ hx, -hy,  hz}, { hx, -hy, -hz}, { hx,  hy, -hz}, { hx,  hy,  hz}, { 1,  0,  0}, uz, uy);
    // -X (left)
    addFace({-hx, -hy, -hz}, {-hx, -hy,  hz}, {-hx,  hy,  hz}, {-hx,  hy, -hz}, {-1,  0,  0}, uz, uy);
    // +Y (top)
    addFace({-hx,  hy,  hz}, { hx,  hy,  hz}, { hx,  hy, -hz}, {-hx,  hy, -hz}, { 0,  1,  0}, ux, uz);
    // -Y (bottom)
    addFace({-hx, -hy, -hz}, { hx, -hy, -hz}, { hx, -hy,  hz}, {-hx, -hy,  hz}, { 0, -1,  0}, ux, uz);

    Mesh mesh;
    mesh.Create(vertices, indices);
    return mesh;
}

Mesh Mesh::CreateSphere(float radius, int segments, int rings) {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    vertices.reserve(static_cast<size_t>((rings + 1) * (segments + 1)));
    indices.reserve(static_cast<size_t>(rings * segments * 6));

    constexpr float kPi = 3.14159265359f;
    for (int r = 0; r <= rings; ++r) {
        const float v = static_cast<float>(r) / static_cast<float>(rings);
        const float phi = v * kPi;
        const float sinPhi = std::sin(phi);
        const float cosPhi = std::cos(phi);

        for (int s = 0; s <= segments; ++s) {
            const float u = static_cast<float>(s) / static_cast<float>(segments);
            const float theta = u * 2.0f * kPi;
            const glm::vec3 n{sinPhi * std::cos(theta), cosPhi, sinPhi * std::sin(theta)};
            vertices.push_back({n * radius, n, {u * 2.0f, v}});
        }
    }

    const int stride = segments + 1;
    for (int r = 0; r < rings; ++r) {
        for (int s = 0; s < segments; ++s) {
            const uint32_t a = static_cast<uint32_t>(r * stride + s);
            const uint32_t b = a + static_cast<uint32_t>(stride);
            indices.push_back(a);
            indices.push_back(b);
            indices.push_back(a + 1);
            indices.push_back(a + 1);
            indices.push_back(b);
            indices.push_back(b + 1);
        }
    }

    Mesh mesh;
    mesh.Create(vertices, indices);
    return mesh;
}

} // namespace fps::renderer
