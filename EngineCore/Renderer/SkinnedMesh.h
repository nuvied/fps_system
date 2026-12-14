#pragma once

#include "Assets/ModelData.h"

#include <cstdint>
#include <vector>

namespace fps::renderer {

class SkinnedMesh {
public:
    SkinnedMesh() = default;
    ~SkinnedMesh();

    SkinnedMesh(const SkinnedMesh&) = delete;
    SkinnedMesh& operator=(const SkinnedMesh&) = delete;
    SkinnedMesh(SkinnedMesh&& other) noexcept;
    SkinnedMesh& operator=(SkinnedMesh&& other) noexcept;

    bool Create(const std::vector<assets::SkinnedVertex>& vertices, const std::vector<uint32_t>& indices);
    void Destroy();
    void Draw() const;

private:
    uint32_t m_vao = 0;
    uint32_t m_vbo = 0;
    uint32_t m_ebo = 0;
    uint32_t m_indexCount = 0;
};

} // namespace fps::renderer
