#include "Navigation/NavMesh.h"
#include "Core/Log.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/GLApi.h"
#include "Renderer/Model.h"
#include "Scene/LevelData.h"
#include "Scene/ModelManager.h"

#include <Recast.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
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
    if (m_debugEdgeVbo != 0) {
        glDeleteBuffers(1, &m_debugEdgeVbo);
        m_debugEdgeVbo = 0;
    }
    if (m_debugEdgeVao != 0) {
        glDeleteVertexArrays(1, &m_debugEdgeVao);
        m_debugEdgeVao = 0;
    }
    m_debugEdgeVertCount = 0;
    m_debugCenter = glm::vec3{0.0f};
    m_debugRadius = 100.0f;
}

bool NavMesh::BuildFromLevel(const scene::LevelData& level,
                             const NavBakeSettings& settings,
                             scene::ModelManager* models) {
    Destroy();

    // Optional Bake Area AABB
    const glm::vec3 halfBounds = glm::max(settings.boundsSize * 0.5f, glm::vec3{0.5f});
    const glm::vec3 areaMin = settings.boundsCenter - halfBounds;
    const glm::vec3 areaMax = settings.boundsCenter + halfBounds;

    auto triOverlapsArea = [&](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) -> bool {
        if (!settings.useBounds) return true;
        const glm::vec3 tMin = glm::min(a, glm::min(b, c));
        const glm::vec3 tMax = glm::max(a, glm::max(b, c));
        return !(tMax.x < areaMin.x || tMin.x > areaMax.x ||
                 tMax.y < areaMin.y || tMin.y > areaMax.y ||
                 tMax.z < areaMin.z || tMin.z > areaMax.z);
    };

    // 1. Collect triangulated world geometry from all enabled StaticMesh entities (primitives + glTF/FBX models)
    std::vector<float> verts;
    std::vector<int> tris;
    verts.reserve(16384);
    tris.reserve(16384);

    float bmin[3] = { 1e9f,  1e9f,  1e9f};
    float bmax[3] = {-1e9f, -1e9f, -1e9f};

    auto pushTri = [&](const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2) {
        if (!triOverlapsArea(p0, p1, p2)) return;
        const int base = static_cast<int>(verts.size() / 3);
        const glm::vec3 pts[3] = {p0, p1, p2};
        for (int k = 0; k < 3; ++k) {
            verts.push_back(pts[k].x);
            verts.push_back(pts[k].y);
            verts.push_back(pts[k].z);
            bmin[0] = std::min(bmin[0], pts[k].x); bmax[0] = std::max(bmax[0], pts[k].x);
            bmin[1] = std::min(bmin[1], pts[k].y); bmax[1] = std::max(bmax[1], pts[k].y);
            bmin[2] = std::min(bmin[2], pts[k].z); bmax[2] = std::max(bmax[2], pts[k].z);
        }
        tris.push_back(base);
        tris.push_back(base + 1);
        tris.push_back(base + 2);
    };

    auto appendSubMesh = [&](const renderer::GpuSubMesh& sub, const glm::mat4& worldMat) {
        if (sub.collisionPositions.empty() || sub.collisionIndices.size() < 3) return;
        const bool flipWinding = (glm::determinant(glm::mat3(worldMat)) < 0.0f);
        const size_t idxCount = sub.collisionIndices.size();
        const size_t vCount = sub.collisionPositions.size();
        for (size_t i = 0; i + 2 < idxCount; i += 3) {
            const uint32_t i0 = sub.collisionIndices[i + 0];
            const uint32_t i1 = sub.collisionIndices[flipWinding ? (i + 2) : (i + 1)];
            const uint32_t i2 = sub.collisionIndices[flipWinding ? (i + 1) : (i + 2)];
            if (i0 >= vCount || i1 >= vCount || i2 >= vCount) continue;
            const glm::vec3 p0 = glm::vec3(worldMat * glm::vec4(sub.collisionPositions[i0], 1.0f));
            const glm::vec3 p1 = glm::vec3(worldMat * glm::vec4(sub.collisionPositions[i1], 1.0f));
            const glm::vec3 p2 = glm::vec3(worldMat * glm::vec4(sub.collisionPositions[i2], 1.0f));
            pushTri(p0, p1, p2);
        }
    };

    auto appendAabbBox = [&](const glm::vec3& localMin, const glm::vec3& localMax, const glm::mat4& worldMat) {
        const glm::vec3 localCenter = (localMin + localMax) * 0.5f;
        const glm::vec3 localSize = glm::max(localMax - localMin, glm::vec3{0.05f});
        const glm::mat4 boxMat = worldMat * glm::translate(glm::mat4(1.0f), localCenter) * glm::scale(glm::mat4(1.0f), localSize);
        const bool flipWinding = (glm::determinant(glm::mat3(boxMat)) < 0.0f);
        glm::vec3 worldCorners[8];
        for (int i = 0; i < 8; ++i) {
            worldCorners[i] = glm::vec3(boxMat * glm::vec4(kCubeCorners[i], 1.0f));
        }
        for (int i = 0; i < 36; i += 3) {
            const int i0 = kCubeTris[i + 0];
            const int i1 = kCubeTris[flipWinding ? (i + 2) : (i + 1)];
            const int i2 = kCubeTris[flipWinding ? (i + 1) : (i + 2)];
            pushTri(worldCorners[i0], worldCorners[i1], worldCorners[i2]);
        }
    };

    const bool collidersOnlyMode = (settings.geometrySource == NavGeometrySource::CollidersOnly);

    for (const scene::LevelEntity& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e)) continue;
        if (e.type != scene::EntityType::StaticMesh) continue;
        if (e.colliderMode == scene::ColliderMode::None) continue;
        if (e.name == "Ceiling") continue;

        const glm::mat4 entityWorld = level.ComputeEntityWorldMatrix(e);

        if (e.modelPath.empty()) {
            // Primitive box entity always has a Jolt box collider unless ColliderMode::None
            appendAabbBox(glm::vec3{-0.5f}, glm::vec3{0.5f}, entityWorld);
        } else if (models) {
            const renderer::Model* mdl = models->GetOrLoad(e.modelPath, e.modelTexturePath);
            if (!mdl) continue;
            const auto& subs = mdl->GetSubMeshes();
            if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size())) {
                const auto& sub = subs[static_cast<size_t>(e.modelSubMeshIndex)];
                if (sub.isSkinned) continue;
                if (!e.colliderOnly && e.IsMaterialSlotDeleted(sub.materialSlotIndex)) continue;
                if (collidersOnlyMode && !e.colliderOnly && e.colliderMode == scene::ColliderMode::Auto) continue;
                if (e.colliderMode == scene::ColliderMode::Box) {
                    appendAabbBox(sub.aabbMin, sub.aabbMax, entityWorld);
                } else {
                    appendSubMesh(sub, entityWorld);
                }
            } else {
                const auto& nodes = mdl->GetNodes();
                if (nodes.empty()) {
                    if (collidersOnlyMode && !e.colliderOnly && e.colliderMode == scene::ColliderMode::Auto) continue;
                    for (const auto& sub : subs) {
                        if (sub.isSkinned) continue;
                        if (!e.colliderOnly && e.lodLevel > 0) continue;
                        if (!e.colliderOnly && e.IsMaterialSlotDeleted(sub.materialSlotIndex)) continue;
                        if (e.colliderMode == scene::ColliderMode::Box) {
                            appendAabbBox(sub.aabbMin, sub.aabbMax, entityWorld);
                        } else {
                            appendSubMesh(sub, entityWorld);
                        }
                    }
                } else {
                    bool hasExplicitColliderNodes = false;
                    for (const auto& nd : nodes) {
                        if (nd.isColliderNode) { hasExplicitColliderNodes = true; break; }
                    }
                    std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                    std::vector<uint8_t> nodeVisible(nodes.size(), 1);
                    for (size_t ni = 0; ni < nodes.size(); ++ni) {
                        const auto& nd = nodes[ni];
                        const scene::ModelNodeOverride* ov = e.FindNodeOverride(static_cast<int>(ni));
                        const bool parentVis = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                            ? (nodeVisible[nd.parentIndex] != 0) : true;
                        const bool effectiveVis = parentVis && (ov ? ov->visible : true);
                        nodeVisible[ni] = effectiveVis ? 1 : 0;

                        glm::mat4 local = nd.localMatrix;
                        if (ov) {
                            glm::mat4 delta(1.0f);
                            delta = glm::translate(delta, ov->positionOffset);
                            delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.y), {0.0f, 1.0f, 0.0f});
                            delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.x), {1.0f, 0.0f, 0.0f});
                            delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.z), {0.0f, 0.0f, 1.0f});
                            delta = glm::scale(delta, ov->scaleMultiplier);
                            local = local * delta;
                        }

                        const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                            ? nodeWorld[nd.parentIndex] : entityWorld;
                        nodeWorld[ni] = pMat * local;

                        if (!effectiveVis || nd.subMeshIndices.empty()) continue;

                        // Filter according to geometrySource
                        const bool isExplicitColEntity = e.colliderOnly ||
                                                         e.colliderMode == scene::ColliderMode::Box ||
                                                         e.colliderMode == scene::ColliderMode::MeshTriangles;
                        if (collidersOnlyMode) {
                            if (!nd.isColliderNode && !isExplicitColEntity) continue;
                        } else {
                            if (hasExplicitColliderNodes && !nd.isColliderNode && e.colliderMode == scene::ColliderMode::Auto) continue;
                        }
                        if (!nd.isColliderNode && nd.lodLevel > 0) continue;

                        const bool useBox = (nd.isColliderNode && nd.isBoxColliderNode) ||
                                            (!nd.isColliderNode && e.colliderMode == scene::ColliderMode::Box);
                        for (int si : nd.subMeshIndices) {
                            if (si < 0 || si >= static_cast<int>(subs.size())) continue;
                            const auto& sub = subs[static_cast<size_t>(si)];
                            if (sub.isSkinned) continue;
                            if (!e.colliderOnly && !nd.isColliderNode && e.IsMaterialSlotDeleted(sub.materialSlotIndex)) continue;
                            if (useBox) {
                                appendAabbBox(sub.aabbMin, sub.aabbMax, nodeWorld[ni]);
                            } else {
                                appendSubMesh(sub, nodeWorld[ni]);
                            }
                        }
                    }
                }
            }
        }
    }

    const int nverts = static_cast<int>(verts.size() / 3);
    const int ntris = static_cast<int>(tris.size() / 3);
    if (nverts == 0 || ntris == 0) {
        FPS_LOG_ERROR("NavMesh::BuildFromLevel: no StaticMesh geometry found%s",
                      settings.useBounds ? " inside Bake Area bounds" : "");
        return false;
    }

    if (settings.useBounds) {
        bmin[0] = areaMin.x; bmin[1] = areaMin.y; bmin[2] = areaMin.z;
        bmax[0] = areaMax.x; bmax[1] = areaMax.y; bmax[2] = areaMax.z;
    }

    // 2. Configure Recast (auto-guard cellSize on huge unbounded maps so grid stays within memory limits)
    float effCellSize = std::max(settings.cellSize, 0.05f);
    const float spanX = std::max(0.5f, bmax[0] - bmin[0]);
    const float spanZ = std::max(0.5f, bmax[2] - bmin[2]);
    const float maxSpan = std::max(spanX, spanZ);
    if (maxSpan / effCellSize > 1600.0f) {
        effCellSize = maxSpan / 1600.0f;
        FPS_LOG_WARN("NavMesh: map span %.1fm too large for cellSize %.2f; clamping to %.2f (tip: enable Bake Area Bounds!)",
                     maxSpan, settings.cellSize, effCellSize);
    }

    rcConfig cfg{};
    cfg.cs = effCellSize;
    cfg.ch = std::max(settings.cellHeight, 0.05f);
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
    FPS_LOG_INFO("NavMesh baking %d tris (%d verts), grid %dx%d (cs=%.2f, bounds=[%.1f..%.1f, %.1f..%.1f, %.1f..%.1f])",
                 ntris, nverts, cfg.width, cfg.height, cfg.cs, bmin[0], bmax[0], bmin[1], bmax[1], bmin[2], bmax[2]);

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
    if (m_debugEdgeVbo != 0) {
        glDeleteBuffers(1, &m_debugEdgeVbo);
        m_debugEdgeVbo = 0;
    }
    if (m_debugEdgeVao != 0) {
        glDeleteVertexArrays(1, &m_debugEdgeVao);
        m_debugEdgeVao = 0;
    }
    m_debugEdgeVertCount = 0;
    m_debugCenter = glm::vec3{0.0f};
    m_debugRadius = 100.0f;
    if (!m_navMesh) return;

    std::vector<renderer::Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<glm::vec3> edgeVerts;

    glm::vec3 bMin{ 1e9f,  1e9f,  1e9f};
    glm::vec3 bMax{-1e9f, -1e9f, -1e9f};

    constexpr float kFillLiftY = 0.12f;
    constexpr float kEdgeLiftY = 0.15f;

    const dtNavMesh* cm = m_navMesh;
    const int maxTiles = cm->getMaxTiles();
    for (int ti = 0; ti < maxTiles; ++ti) {
        const dtMeshTile* tile = cm->getTile(ti);
        if (!tile || !tile->header) continue;

        m_polyCount += tile->header->polyCount;
        for (int i = 0; i < tile->header->polyCount; ++i) {
            const dtPoly& poly = tile->polys[i];
            if (poly.vertCount < 3 || poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION) continue;

            // Collect crisp polygon outline edges
            for (int v = 0; v < poly.vertCount; ++v) {
                const int vn = (v + 1) % poly.vertCount;
                const float* pA = &tile->verts[poly.verts[v] * 3];
                const float* pB = &tile->verts[poly.verts[vn] * 3];
                edgeVerts.push_back({pA[0], pA[1] + kEdgeLiftY, pA[2]});
                edgeVerts.push_back({pB[0], pB[1] + kEdgeLiftY, pB[2]});
            }

            // Use Recast detail triangles when available so surface heights match slopes/floors accurately
            bool emittedDetail = false;
            if (tile->detailMeshes && tile->detailTris && i < tile->header->detailMeshCount) {
                const dtPolyDetail& pd = tile->detailMeshes[i];
                if (pd.triCount > 0) {
                    emittedDetail = true;
                    auto getDetailVert = [&](unsigned int idx) -> glm::vec3 {
                        if (idx < poly.vertCount) {
                            const float* pt = &tile->verts[poly.verts[idx] * 3];
                            return {pt[0], pt[1] + kFillLiftY, pt[2]};
                        }
                        const unsigned int dIdx = pd.vertBase + (idx - poly.vertCount);
                        if (tile->detailVerts && static_cast<int>(dIdx) < tile->header->detailVertCount) {
                            const float* pt = &tile->detailVerts[dIdx * 3];
                            return {pt[0], pt[1] + kFillLiftY, pt[2]};
                        }
                        const float* pt = &tile->verts[poly.verts[0] * 3];
                        return {pt[0], pt[1] + kFillLiftY, pt[2]};
                    };

                    for (int t = 0; t < pd.triCount; ++t) {
                        const unsigned char* tri = &tile->detailTris[(pd.triBase + t) * 4];
                        const glm::vec3 p0 = getDetailVert(tri[0]);
                        const glm::vec3 p1 = getDetailVert(tri[1]);
                        const glm::vec3 p2 = getDetailVert(tri[2]);
                        bMin = glm::min(bMin, glm::min(p0, glm::min(p1, p2)));
                        bMax = glm::max(bMax, glm::max(p0, glm::max(p1, p2)));

                        const uint32_t base = static_cast<uint32_t>(vertices.size());
                        vertices.push_back({p0, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}});
                        vertices.push_back({p1, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}});
                        vertices.push_back({p2, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}});
                        const glm::vec3 n = glm::cross(p1 - p0, p2 - p0);
                        if (n.y >= 0.0f) {
                            indices.push_back(base);
                            indices.push_back(base + 1);
                            indices.push_back(base + 2);
                        } else {
                            indices.push_back(base);
                            indices.push_back(base + 2);
                            indices.push_back(base + 1);
                        }
                    }
                }
            }

            if (!emittedDetail) {
                const uint32_t base = static_cast<uint32_t>(vertices.size());
                for (int v = 0; v < poly.vertCount; ++v) {
                    const float* pt = &tile->verts[poly.verts[v] * 3];
                    const glm::vec3 wp{pt[0], pt[1] + kFillLiftY, pt[2]};
                    bMin = glm::min(bMin, wp);
                    bMax = glm::max(bMax, wp);
                    vertices.push_back({wp, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}});
                }
                const glm::vec3 p0 = vertices[base].position;
                for (int v = 1; v + 1 < poly.vertCount; ++v) {
                    const uint32_t i1 = base + static_cast<uint32_t>(v);
                    const uint32_t i2 = base + static_cast<uint32_t>(v + 1);
                    const glm::vec3 n = glm::cross(vertices[i1].position - p0, vertices[i2].position - p0);
                    if (n.y >= 0.0f) {
                        indices.push_back(base);
                        indices.push_back(i1);
                        indices.push_back(i2);
                    } else {
                        indices.push_back(base);
                        indices.push_back(i2);
                        indices.push_back(i1);
                    }
                }
            }
        }
    }

    if (!vertices.empty() && !indices.empty()) {
        m_debugCenter = (bMin + bMax) * 0.5f;
        m_debugRadius = std::max(glm::length(bMax - bMin) * 0.5f, 1.0f);
        const uint8_t px[4] = {45, 220, 255, 255};
        m_debugTex.CreateRGBA8(1, 1, px, false);
        m_debugMesh.Create(vertices, indices);
    }

    if (!edgeVerts.empty()) {
        glGenVertexArrays(1, &m_debugEdgeVao);
        glGenBuffers(1, &m_debugEdgeVbo);
        glBindVertexArray(m_debugEdgeVao);
        glBindBuffer(GL_ARRAY_BUFFER, m_debugEdgeVbo);
        glBufferData(GL_ARRAY_BUFFER,
                     static_cast<GLsizeiptr>(edgeVerts.size() * sizeof(glm::vec3)),
                     edgeVerts.data(),
                     GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);
        glBindVertexArray(0);
        m_debugEdgeVertCount = static_cast<int>(edgeVerts.size());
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
    if (!HasDebugOverlay()) return;
    const float worldBoundsRadiusFromOrigin = glm::length(m_debugCenter) + m_debugRadius + 10.0f;
    renderer.Submit({
        .mesh = &m_debugMesh,
        .texture = &m_debugTex,
        .model = glm::mat4(1.0f),
        .tint = {0.20f, 0.85f, 1.0f, 0.40f},
        .boundingRadius = worldBoundsRadiusFromOrigin
    });
}

void NavMesh::DrawDebugEdges() const {
    if (!HasDebugEdges()) return;
    glBindVertexArray(m_debugEdgeVao);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(m_debugEdgeVertCount));
    glBindVertexArray(0);
}

} // namespace fps::nav
