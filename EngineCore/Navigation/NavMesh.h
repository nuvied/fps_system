#pragma once

#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"

#include <glm/vec3.hpp>
#include <cstdint>
#include <vector>

class dtNavMesh;
class dtNavMeshQuery;

namespace fps::scene {
struct LevelData;
}

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::nav {

struct NavBakeSettings {
    float cellSize = 0.25f;
    float cellHeight = 0.20f;
    float agentRadius = 0.45f;
    float agentHeight = 1.80f;
    float agentMaxClimb = 0.45f;
    float agentMaxSlopeDeg = 45.0f;
};

class NavMesh {
public:
    NavMesh() = default;
    ~NavMesh();

    NavMesh(const NavMesh&) = delete;
    NavMesh& operator=(const NavMesh&) = delete;

    // Bakes a Recast/Detour NavMesh from all StaticMesh entities in `level`
    bool BuildFromLevel(const scene::LevelData& level, const NavBakeSettings& settings = {});

    // Loads pre-baked Detour tile bytes directly (instant runtime startup, zero baking)
    bool LoadFromBinary(const std::vector<uint8_t>& data);

    void Destroy();

    // Zero-allocation A* + funnel straight-path query
    bool FindPath(const glm::vec3& start,
                  const glm::vec3& end,
                  glm::vec3* outWaypoints,
                  int maxWaypoints,
                  int& outCount) const;

    // Finds a reachable random point on the NavMesh near `origin`
    bool FindRandomPointAround(const glm::vec3& origin, float radius, glm::vec3& outPoint) const;

    // Renders walkable NavMesh polygons as a translucent cyan overlay (Editor debug view)
    void SubmitDebugOverlay(renderer::ForwardRenderer& renderer) const;

    [[nodiscard]] bool IsBuilt() const { return m_navMesh != nullptr && m_navQuery != nullptr; }
    [[nodiscard]] const std::vector<uint8_t>& GetSerializedData() const { return m_serializedData; }
    [[nodiscard]] int GetPolyCount() const { return m_polyCount; }

private:
    void RebuildDebugMesh();

    dtNavMesh* m_navMesh = nullptr;
    dtNavMeshQuery* m_navQuery = nullptr;
    std::vector<uint8_t> m_serializedData;
    int m_polyCount = 0;

    renderer::Mesh m_debugMesh;
    renderer::Texture m_debugTex;
    mutable uint32_t m_rngState = 0x7F4A7C15u;
};

} // namespace fps::nav
