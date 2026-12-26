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
class ModelManager;
}

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::nav {

enum class NavGeometrySource : uint8_t {
    AutoVisualAndColliders = 0, // Uses COL_/UCX_ nodes when present, else LOD0 visual meshes + primitives
    CollidersOnly          = 1  // Builds strictly from physics colliders (COL_/UCX_/UBX_, colliderOnly, Box/MeshTriangles)
};

struct NavBakeSettings {
    float cellSize = 0.25f;
    float cellHeight = 0.20f;
    float agentRadius = 0.45f;
    float agentHeight = 1.80f;
    float agentMaxClimb = 0.45f;
    float agentMaxSlopeDeg = 45.0f;
    NavGeometrySource geometrySource = NavGeometrySource::AutoVisualAndColliders;

    // Optional Bake Area volume (restricts NavMesh generation to a defined world AABB)
    bool useBounds = false;
    glm::vec3 boundsCenter{0.0f, 0.0f, 0.0f};
    glm::vec3 boundsSize{40.0f, 16.0f, 40.0f};
};

class NavMesh {
public:
    NavMesh() = default;
    ~NavMesh();

    NavMesh(const NavMesh&) = delete;
    NavMesh& operator=(const NavMesh&) = delete;

    // Bakes a Recast/Detour NavMesh from all StaticMesh entities (including custom glTF/FBX models) in `level`
    bool BuildFromLevel(const scene::LevelData& level,
                        const NavBakeSettings& settings = {},
                        scene::ModelManager* models = nullptr);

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
    void DrawDebugEdges() const;
    [[nodiscard]] const renderer::Mesh& GetDebugMesh() const { return m_debugMesh; }
    [[nodiscard]] bool HasDebugOverlay() const { return IsBuilt() && m_polyCount > 0 && m_debugMesh.GetIndexCount() > 0; }
    [[nodiscard]] bool HasDebugEdges() const { return m_debugEdgeVao != 0 && m_debugEdgeVertCount > 0; }
    [[nodiscard]] const glm::vec3& GetDebugCenter() const { return m_debugCenter; }
    [[nodiscard]] float GetDebugRadius() const { return m_debugRadius; }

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
    uint32_t m_debugEdgeVao = 0;
    uint32_t m_debugEdgeVbo = 0;
    int m_debugEdgeVertCount = 0;
    glm::vec3 m_debugCenter{0.0f};
    float m_debugRadius = 100.0f;
    mutable uint32_t m_rngState = 0x7F4A7C15u;
};

} // namespace fps::nav
