#include "Navigation/NavMesh.h"
#include "Core/Log.h"
#include "Renderer/ForwardRenderer.h"
#include "Scene/LevelData.h"

#include <Recast.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fps::nav {

namespace {

// Unit cube 8 corners & 12 triangles (36 indices) matching Mesh::CreateBox
constexpr glm::vec3 kCubeCorners[8] = {
    {-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
    {-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}
};

constexpr int kCubeTris[36] = {
    4,5,6, 4,6,7, // +Z
    1,0,3, 1,3,2, // -Z
    5,1,2, 5,2,6, // +X
    0,4,7, 0,7,3, // -X
    7,6,2, 7,2,3, // +Y
    0,1,5, 0,5,4  // -Y
};

} // namespace

NavMesh::~NavMesh() {
    Destroy();
}

void NavMesh::Destroy() {
    if (m_navQuery) {
        dtFreeNavMeshQuery(m_navQuery);
        m_navQuery = nullptr;
    }
    if (m_navMesh) {
        dtFreeNavMesh(m_navMesh);
        m_navMesh = nullptr;
    }
    m_serializedData.clear();
    m_polyCount = 0;
    m_debugMesh.Destroy();
    m_debugTex.Destroy();
}

bool NavMesh::BuildFromLevel(const scene::LevelData& level, const NavBakeSettings& settings) {
    Destroy();

    // 1. Collect triangulated world geometry from all StaticMesh entities
    std::vector<float> verts;
    std::vector<int> tris;
    verts.reserve(level.entities.size() * 8 * 3);
    tris.reserve(level.entities.size() * 36);

    float bmin[3] = { 1e9f,  1e9f,  1e9f};
    float bmax[3] = {-1e9f, -1e9f, -1e9f};

    for (const scene::LevelEntity& e : level.entities) {
        if (e.type != scene::EntityType::StaticMesh) continue;
        // Skip ceiling slabs high above walkable space so Recast interior heightfield stays clean
        if (e.name == "Ceiling" || e.position.y > 5.2f) continue;

        const glm::mat4 model = e.ComputeModelMatrix();
        const int baseVert = static_cast<int>(verts.size() / 3);
        for (int i = 0; i < 8; ++i) {
            const glm::vec4 wp = model * glm::vec4(kCubeCorners[i], 1.0f);
            verts.push_back(wp.x);
            verts.push_back(wp.y);
            verts.push_back(wp.z);
            bmin[0] = std::min(bmin[0], wp.x); bmax[0] = std::max(bmax[0], wp.x);
            bmin[1] = std::min(bmin[1], wp.y); bmax[1] = std::max(bmax[1], wp.y);
            bmin[2] = std::min(bmin[2], wp.z); bmax[2] = std::max(bmax[2], wp.z);
        }
        for (int i = 0; i < 36; ++i) {
            tris.push_back(baseVert + kCubeTris[i]);
        }
    }

    const int nverts = static_cast<int>(verts.size() / 3);
    const int ntris = static_cast<int>(tris.size() / 3);
    if (nverts == 0 || ntris == 0) {
        FPS_LOG_ERROR("NavMesh::BuildFromLevel: no StaticMesh geometry found");
        return false;
    }

    // 2. Configure Recast
    rcConfig cfg{};
    cfg.cs = settings.cellSize;
    cfg.ch = settings.cellHeight;
    cfg.walkableSlopeAngle = settings.agentMaxSlopeDeg;
    cfg.walkableHeight = static_cast<int>(std::ceil(settings.agentHeight / cfg.ch));
    cfg.walkableClimb = static_cast<int>(std::floor(settings.agentMaxClimb / cfg.ch));
    cfg.walkableRadius = static_cast<int>(std::ceil(settings.agentRadius / cfg.cs));
    cfg.maxEdgeLen = static_cast<int>(12.0f / cfg.cs);
    cfg.maxSimplificationError = 1.3f;
    cfg.minRegionArea = 8;
    cfg.mergeRegionArea = 20;
    cfg.maxVertsPerPoly = 6;
    cfg.detailSampleDist = cfg.cs * 6.0f;
    cfg.detailSampleMaxError = cfg.ch * 1.0f;

    rcVcopy(cfg.bmin, bmin);
    rcVcopy(cfg.bmax, bmax);
    rcCalcGridSize(cfg.bmin, cfg.bmax, cfg.cs, &cfg.width, &cfg.height);

    rcContext ctx(false);

    rcHeightfield* solid = rcAllocHeightfield();
    if (!solid || !rcCreateHeightfield(&ctx, *solid, cfg.width, cfg.height, cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) {
        rcFreeHeightField(solid);
        return false;
    }

    std::vector<unsigned char> triAreas(static_cast<size_t>(ntris), 0);
    rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, verts.data(), nverts, tris.data(), ntris, triAreas.data());
    rcRasterizeTriangles(&ctx, verts.data(), nverts, tris.data(), triAreas.data(), ntris, *solid, cfg.walkableClimb);

    rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid);
    rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid);
    rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid);

    rcCompactHeightfield* chf = rcAllocCompactHeightfield();
    if (!chf || !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid, *chf)) {
        rcFreeHeightField(solid);
        rcFreeCompactHeightfield(chf);
        return false;
    }
    rcFreeHeightField(solid);

    rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf);
    rcBuildDistanceField(&ctx, *chf);
    rcBuildRegions(&ctx, *chf, 0, cfg.minRegionArea, cfg.mergeRegionArea);

    rcContourSet* cset = rcAllocContourSet();
    if (!cset || !rcBuildContours(&ctx, *chf, cfg.maxSimplificationError, cfg.maxEdgeLen, *cset)) {
        rcFreeCompactHeightfield(chf);
        rcFreeContourSet(cset);
        return false;
    }

    rcPolyMesh* pmesh = rcAllocPolyMesh();
    if (!pmesh || !rcBuildPolyMesh(&ctx, *cset, cfg.maxVertsPerPoly, *pmesh)) {
        rcFreeCompactHeightfield(chf);
        rcFreeContourSet(cset);
        rcFreePolyMesh(pmesh);
        return false;
    }

    rcPolyMeshDetail* dmesh = rcAllocPolyMeshDetail();
    if (!dmesh || !rcBuildPolyMeshDetail(&ctx, *pmesh, *chf, cfg.detailSampleDist, cfg.detailSampleMaxError, *dmesh)) {
        rcFreeCompactHeightfield(chf);
        rcFreeContourSet(cset);
        rcFreePolyMesh(pmesh);
        rcFreePolyMeshDetail(dmesh);
        return false;
    }

    rcFreeCompactHeightfield(chf);
    rcFreeContourSet(cset);

    for (int i = 0; i < pmesh->npolys; ++i) {
        if (pmesh->areas[i] == RC_WALKABLE_AREA) {
            pmesh->flags[i] = 1; // Walkable flag
        }
    }

    dtNavMeshCreateParams params{};
    params.verts = pmesh->verts;
    params.vertCount = pmesh->nverts;
    params.polys = pmesh->polys;
    params.polyAreas = pmesh->areas;
    params.polyFlags = pmesh->flags;
    params.polyCount = pmesh->npolys;
    params.nvp = pmesh->nvp;
    params.detailMeshes = dmesh->meshes;
    params.detailVerts = dmesh->verts;
    params.detailVertsCount = dmesh->nverts;
    params.detailTris = dmesh->tris;
    params.detailTriCount = dmesh->ntris;
    params.walkableHeight = settings.agentHeight;
    params.walkableRadius = settings.agentRadius;
    params.walkableClimb = settings.agentMaxClimb;
    rcVcopy(params.bmin, pmesh->bmin);
    rcVcopy(params.bmax, pmesh->bmax);
    params.cs = cfg.cs;
    params.ch = cfg.ch;
    params.buildBvTree = true;

    unsigned char* navData = nullptr;
    int navDataSize = 0;
    const bool built = dtCreateNavMeshData(&params, &navData, &navDataSize);

    rcFreePolyMesh(pmesh);
    rcFreePolyMeshDetail(dmesh);

    if (!built || !navData || navDataSize <= 0) {
        FPS_LOG_ERROR("dtCreateNavMeshData failed");
        return false;
    }

    std::vector<uint8_t> bytes(navData, navData + navDataSize);
    dtFree(navData);

    const bool ok = LoadFromBinary(bytes);
    if (ok) {
        FPS_LOG_INFO("NavMesh baked successfully: %d polygons (%zu bytes)", m_polyCount, m_serializedData.size());
    }
    return ok;
}

bool NavMesh::LoadFromBinary(const std::vector<uint8_t>& data) {
    Destroy();
    if (data.empty()) {
        return false;
    }

    m_navMesh = dtAllocNavMesh();
    if (!m_navMesh) {
        return false;
    }

    unsigned char* tileMem = static_cast<unsigned char*>(dtAlloc(data.size(), DT_ALLOC_PERM));
    if (!tileMem) {
        Destroy();
        return false;
    }
    std::memcpy(tileMem, data.data(), data.size());

    if (dtStatusFailed(m_navMesh->init(tileMem, static_cast<int>(data.size()), DT_TILE_FREE_DATA))) {
        dtFree(tileMem);
        Destroy();
        FPS_LOG_ERROR("dtNavMesh::init failed on binary data");
        return false;
    }

    m_navQuery = dtAllocNavMeshQuery();
    if (!m_navQuery || dtStatusFailed(m_navQuery->init(m_navMesh, 512))) {
        Destroy();
        return false;
    }

    m_serializedData = data;
    RebuildDebugMesh();
    return true;
}

void NavMesh::RebuildDebugMesh() {
    m_polyCount = 0;
    if (!m_navMesh) return;

    std::vector<renderer::Vertex> vertices;
    std::vector<uint32_t> indices;

    const dtNavMesh* cm = m_navMesh;
    const dtMeshTile* tile = cm->getTile(0);
    if (!tile || !tile->header) return;

    m_polyCount = tile->header->polyCount;
    for (int i = 0; i < tile->header->polyCount; ++i) {
        const dtPoly& poly = tile->polys[i];
        if (poly.vertCount < 3) continue;

        const uint32_t base = static_cast<uint32_t>(vertices.size());
        for (int v = 0; v < poly.vertCount; ++v) {
            const float* pt = &tile->verts[poly.verts[v] * 3];
            vertices.push_back({{pt[0], pt[1] + 0.06f, pt[2]}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}});
        }
        // Triangle fan for convex nav polygon
        for (int v = 1; v + 1 < poly.vertCount; ++v) {
            indices.push_back(base);
            indices.push_back(base + static_cast<uint32_t>(v + 1));
            indices.push_back(base + static_cast<uint32_t>(v));
        }
    }

    if (!vertices.empty() && !indices.empty()) {
        const uint8_t px[4] = {45, 200, 255, 255};
        m_debugTex.CreateRGBA8(1, 1, px, false);
        m_debugMesh.Create(vertices, indices);
    }
}

bool NavMesh::FindPath(const glm::vec3& start,
                       const glm::vec3& end,
                       glm::vec3* outWaypoints,
                       int maxWaypoints,
                       int& outCount) const {
    outCount = 0;
    if (!m_navQuery || !outWaypoints || maxWaypoints <= 0) {
        return false;
    }

    dtQueryFilter filter;
    filter.setIncludeFlags(0xFFFF);
    filter.setExcludeFlags(0);

    const float extents[3] = {2.5f, 4.0f, 2.5f};
    const float startPos[3] = {start.x, start.y, start.z};
    const float endPos[3] = {end.x, end.y, end.z};

    dtPolyRef startRef = 0;
    dtPolyRef endRef = 0;
    float nearestStart[3] = {};
    float nearestEnd[3] = {};

    m_navQuery->findNearestPoly(startPos, extents, &filter, &startRef, nearestStart);
    m_navQuery->findNearestPoly(endPos, extents, &filter, &endRef, nearestEnd);
    if (!startRef || !endRef) {
        return false;
    }

    constexpr int kMaxPolys = 64;
    dtPolyRef polyPath[kMaxPolys];
    int polyCount = 0;
    m_navQuery->findPath(startRef, endRef, nearestStart, nearestEnd, &filter, polyPath, &polyCount, kMaxPolys);
    if (polyCount <= 0) {
        return false;
    }

    constexpr int kMaxStraight = 32;
    const int cap = std::min(maxWaypoints, kMaxStraight);
    float straightPts[kMaxStraight * 3];
    unsigned char straightFlags[kMaxStraight];
    dtPolyRef straightPolys[kMaxStraight];
    int straightCount = 0;

    m_navQuery->findStraightPath(nearestStart, nearestEnd, polyPath, polyCount,
                                 straightPts, straightFlags, straightPolys, &straightCount, cap);

    for (int i = 0; i < straightCount; ++i) {
        outWaypoints[i] = {straightPts[i * 3 + 0], straightPts[i * 3 + 1], straightPts[i * 3 + 2]};
    }
    outCount = straightCount;
    return outCount > 0;
}

bool NavMesh::FindRandomPointAround(const glm::vec3& origin, float radius, glm::vec3& outPoint) const {
    if (!m_navQuery) return false;

    dtQueryFilter filter;
    filter.setIncludeFlags(0xFFFF);
    filter.setExcludeFlags(0);

    const float extents[3] = {2.5f, 4.0f, 2.5f};
    const float center[3] = {origin.x, origin.y, origin.z};
    dtPolyRef centerRef = 0;
    float nearest[3] = {};
    m_navQuery->findNearestPoly(center, extents, &filter, &centerRef, nearest);
    if (!centerRef) return false;

    // Simple stateless PRNG lambda required by Detour
    static thread_local uint32_t s_rng = 0x12345678u;
    s_rng = m_rngState;
    auto frand = []() -> float {
        uint32_t x = s_rng;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s_rng = x;
        return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    };

    dtPolyRef rndRef = 0;
    float rndPt[3] = {};
    const dtStatus st = m_navQuery->findRandomPointAroundCircle(centerRef, nearest, radius, &filter, frand, &rndRef, rndPt);
    m_rngState = s_rng;

    if (dtStatusSucceed(st) && rndRef != 0) {
        outPoint = {rndPt[0], rndPt[1], rndPt[2]};
        return true;
    }
    return false;
}

void NavMesh::SubmitDebugOverlay(renderer::ForwardRenderer& renderer) const {
    if (!IsBuilt() || m_polyCount <= 0) return;
    renderer.Submit({
        .mesh = &m_debugMesh,
        .texture = &m_debugTex,
        .model = glm::mat4(1.0f),
        .tint = {0.20f, 0.78f, 1.0f, 1.0f},
        .boundingRadius = 100.0f
    });
}

} // namespace fps::nav
