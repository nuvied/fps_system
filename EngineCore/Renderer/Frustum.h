#pragma once

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <array>

namespace fps::renderer {

class Frustum {
public:
    void Extract(const glm::mat4& vp) {
        // Gribb-Hartmann frustum plane extraction from column-major viewProj matrix
        const glm::vec4 row0{vp[0][0], vp[1][0], vp[2][0], vp[3][0]};
        const glm::vec4 row1{vp[0][1], vp[1][1], vp[2][1], vp[3][1]};
        const glm::vec4 row2{vp[0][2], vp[1][2], vp[2][2], vp[3][2]};
        const glm::vec4 row3{vp[0][3], vp[1][3], vp[2][3], vp[3][3]};

        m_planes[0] = NormalizePlane(row3 + row0); // Left
        m_planes[1] = NormalizePlane(row3 - row0); // Right
        m_planes[2] = NormalizePlane(row3 + row1); // Bottom
        m_planes[3] = NormalizePlane(row3 - row1); // Top
        m_planes[4] = NormalizePlane(row3 + row2); // Near
        m_planes[5] = NormalizePlane(row3 - row2); // Far
    }

    [[nodiscard]] bool IntersectsSphere(const glm::vec3& center, float radius) const {
        for (const glm::vec4& p : m_planes) {
            const float dist = p.x * center.x + p.y * center.y + p.z * center.z + p.w;
            if (dist < -radius) {
                return false;
            }
        }
        return true;
    }

private:
    static glm::vec4 NormalizePlane(const glm::vec4& p) {
        const float len = glm::length(glm::vec3{p.x, p.y, p.z});
        return (len > 0.00001f) ? (p / len) : p;
    }

    std::array<glm::vec4, 6> m_planes{};
};

} // namespace fps::renderer
