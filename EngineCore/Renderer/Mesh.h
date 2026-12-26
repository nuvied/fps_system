#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <vector>

namespace fps::renderer {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
};

class Mesh {
public:
    Mesh() = default;
    ~Mesh();

    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;
    Mesh(Mesh&& other) noexcept;
    Mesh& operator=(Mesh&& other) noexcept;

    bool Create(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices);
    void Destroy();
    void Draw() const;
    void DrawInstanced(uint32_t instanceVbo, uint32_t instanceCount, uint32_t strideBytes, size_t baseOffsetBytes = 0) const;
    [[nodiscard]] uint32_t GetIndexCount() const { return m_indexCount; }

    // Builds a box of given full extents with world-space metric UVs (1 UV unit = uvScale meters)
    static Mesh CreateBox(const glm::vec3& size, float uvScale = 1.0f);
    // Builds a UV sphere (used for Material Editor 3D preview and props)
    static Mesh CreateSphere(float radius = 1.0f, int segments = 32, int rings = 20);

private:
    uint32_t m_vao = 0;
    uint32_t m_vbo = 0;
    uint32_t m_ebo = 0;
    uint32_t m_indexCount = 0;
    mutable bool m_instAttribsEnabled = false;
};

} // namespace fps::renderer
