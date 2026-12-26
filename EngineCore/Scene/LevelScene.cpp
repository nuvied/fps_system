#include "Scene/LevelScene.h"
#include "Core/Log.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/MaterialManager.h"
#include "Scene/ModelManager.h"
#include "Shooting/Ballistics.h"

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace fps::scene {

bool LevelScene::InitializeResources() {
    DestroyResources();

    m_floorTex.CreateGrayboxGrid(256, 0x4A525EFF, 0x262B33FF, 0x39404AFF);
    m_wallTex.CreateGrayboxGrid(256, 0x7A828EFF, 0x434952FF, 0x646C78FF);
    m_accentTex.CreateGrayboxGrid(256, 0xD97B29FF, 0x753B0EFF, 0xB8621CFF);
    m_lightmapTex.CreateBakedLightmap(64);

    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_whiteTex.CreateRGBA8(1, 1, whitePx, false);

    m_unitBoxMesh = renderer::Mesh::CreateBox({1.0f, 1.0f, 1.0f}, 1.0f);
    m_projectileMesh = renderer::Mesh::CreateBox({0.04f, 0.04f, 0.35f}, 1.0f);
    m_impactMesh = renderer::Mesh::CreateBox({0.07f, 0.07f, 0.07f}, 1.0f);

    m_targetParts.reserve(64);
    return true;
}

void LevelScene::DestroyResources() {
    m_targetParts.clear();
    m_unitBoxMesh.Destroy();
    m_projectileMesh.Destroy();
    m_impactMesh.Destroy();
    m_floorTex.Destroy();
    m_wallTex.Destroy();
    m_accentTex.Destroy();
    m_lightmapTex.Destroy();
    m_lightmapPages.clear();
    m_whiteTex.Destroy();
}

void LevelScene::ApplyPackedTextures(const LevelData& level) {
#if defined(FPS_USE_GLES3)
    const auto& src = !level.packedTexturesMobile.empty() ? level.packedTexturesMobile : level.packedTexturesPC;
#else
    const auto& src = !level.packedTexturesPC.empty() ? level.packedTexturesPC : level.packedTexturesMobile;
#endif
    if (src.size() >= 3) {
        m_floorTex.CreateCompressed(src[0]);
        m_wallTex.CreateCompressed(src[1]);
        m_accentTex.CreateCompressed(src[2]);
    }
    if (src.size() >= 4) {
        m_lightmapTex.CreateCompressed(src[3]);
    }
}

bool LevelScene::UploadBakedLightmap(int width, int height, const uint8_t* rgbaPixels) {
    if (width <= 0 || height <= 0 || !rgbaPixels) {
        return false;
    }
    m_lightmapPages.clear();
    return m_lightmapTex.CreateRGBA8(width, height, rgbaPixels, false);
}

bool LevelScene::UploadBakedLightmapPages(const std::vector<LevelData::BakedLightmapPage>& pages) {
    m_lightmapPages.clear();
    if (pages.empty()) return false;
    m_lightmapPages.resize(pages.size());
    bool anyOk = false;
    for (size_t i = 0; i < pages.size(); ++i) {
        const auto& pg = pages[i];
        if (pg.size > 0 && pg.rgbaPixels.size() >= static_cast<size_t>(pg.size) * static_cast<size_t>(pg.size) * 4u) {
            if (m_lightmapPages[i].CreateRGBA8(static_cast<int>(pg.size), static_cast<int>(pg.size), pg.rgbaPixels.data(), false)) {
                anyOk = true;
            }
        }
    }
    if (anyOk && pages[0].size > 0 && !pages[0].rgbaPixels.empty()) {
        m_lightmapTex.CreateRGBA8(static_cast<int>(pages[0].size), static_cast<int>(pages[0].size), pages[0].rgbaPixels.data(), false);
    }
    return anyOk;
}

void LevelScene::ClearBakedLightmaps() {
    m_lightmapPages.clear();
    m_lightmapTex.Destroy();
}

const renderer::Texture& LevelScene::GetLightmapTexture(int pageIndex) const {
    if (pageIndex >= 0 && pageIndex < static_cast<int>(m_lightmapPages.size()) && m_lightmapPages[pageIndex].GetId() != 0) {
        return m_lightmapPages[pageIndex];
    }
    return m_lightmapTex;
}

bool LevelScene::BuildPhysicsFromLevel(physics::PhysicsWorld& physics,
                                       const LevelData& level,
                                       bool spawnStaticTargets,
                                       ModelManager* models) {
    m_targetParts.clear();
    m_entityStaticBodyIds.clear();
    int boxColliderCount = 0;
    int meshColliderCount = 0;

    for (const LevelEntity& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e)) continue;
        if (e.type == EntityType::StaticMesh) {
            if (e.colliderMode == ColliderMode::None) {
                continue;
            }
            if (e.modelPath.empty()) {
                const glm::mat4 world = level.ComputeEntityWorldMatrix(e);
                const glm::vec3 worldPos = glm::vec3(world[3]);
                const glm::vec3 worldScale{
                    glm::length(glm::vec3(world[0])),
                    glm::length(glm::vec3(world[1])),
                    glm::length(glm::vec3(world[2]))
                };
                const physics::SurfaceType surf = physics::GuessSurfaceTypeFromName(
                    !e.materialPath.empty() ? e.materialPath : e.name);
                const uint32_t bid = physics.CreateStaticBox(worldPos, worldScale, e.rotationDeg, surf);
                if (bid != 0) {
                    m_entityStaticBodyIds[e.id].push_back(bid);
                    ++boxColliderCount;
                }
            } else if (models) {
                const renderer::Model* mdl = models->GetOrLoad(e.modelPath, e.modelTexturePath);
                if (!mdl) continue;
                const glm::mat4 entityWorld = level.ComputeEntityWorldMatrix(e);
                const auto& subs = mdl->GetSubMeshes();

                auto addSubCollider = [&](const renderer::GpuSubMesh& sub, const glm::mat4& worldMat, ColliderMode mode) {
                    if (!e.colliderOnly && e.IsMaterialSlotDeleted(sub.materialSlotIndex)) {
                        return;
                    }
                    const bool autoMesh = (mode == ColliderMode::Auto) && (e.colliderOnly || (!sub.isSkinned && e.lodLevel <= 0));
                    auto resolveSubSurface = [&]() -> physics::SurfaceType {
                        if (sub.materialSlotIndex >= 0 &&
                            sub.materialSlotIndex < static_cast<int>(e.materialSlotOverrides.size()) &&
                            !e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)].empty()) {
                            const auto st = physics::GuessSurfaceTypeFromName(e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)]);
                            if (st != physics::SurfaceType::Generic) return st;
                        }
                        if (!e.materialPath.empty()) {
                            const auto st = physics::GuessSurfaceTypeFromName(e.materialPath);
                            if (st != physics::SurfaceType::Generic) return st;
                        }
                        if (!sub.materialName.empty()) {
                            const auto st = physics::GuessSurfaceTypeFromName(sub.materialName);
                            if (st != physics::SurfaceType::Generic) return st;
                        }
                        const auto st = physics::GuessSurfaceTypeFromName(e.name);
                        return (st != physics::SurfaceType::Generic) ? st : physics::SurfaceType::Concrete;
                    };
                    const physics::SurfaceType subSurf = resolveSubSurface();
                    if (mode == ColliderMode::MeshTriangles || autoMesh) {
                        const uint32_t bid = physics.CreateStaticMeshCollider(sub.collisionPositions, sub.collisionIndices, worldMat, subSurf);
                        if (bid != 0) {
                            m_entityStaticBodyIds[e.id].push_back(bid);
                            ++meshColliderCount;
                        }
                    } else if (mode == ColliderMode::Box) {
                        const glm::vec3 localCenter = (sub.aabbMin + sub.aabbMax) * 0.5f;
                        const glm::vec3 localSize = glm::max(sub.aabbMax - sub.aabbMin, glm::vec3{0.05f});
                        const glm::vec3 worldCenter = glm::vec3(worldMat * glm::vec4(localCenter, 1.0f));
                        glm::vec3 worldPosTmp, worldRotDeg, worldScaleTmp;
                        LevelEntity::DecomposeMatrixYXZ(worldMat, worldPosTmp, worldRotDeg, worldScaleTmp);
                        const glm::vec3 worldScale{
                            std::abs(worldScaleTmp.x) * localSize.x,
                            std::abs(worldScaleTmp.y) * localSize.y,
                            std::abs(worldScaleTmp.z) * localSize.z
                        };
                        const uint32_t bid = physics.CreateStaticBox(worldCenter, worldScale, worldRotDeg, subSurf);
                        if (bid != 0) {
                            m_entityStaticBodyIds[e.id].push_back(bid);
                            ++boxColliderCount;
                        }
                    }
                };

                if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size())) {
                    addSubCollider(subs[e.modelSubMeshIndex], entityWorld, e.colliderMode);
                } else {
                    const auto& nodes = mdl->GetNodes();
                    if (nodes.empty()) {
                        for (const auto& sub : subs) {
                            addSubCollider(sub, entityWorld, e.colliderMode);
                        }
                    } else {
                        bool hasExplicitColliderNodes = false;
                        for (const auto& nd : nodes) {
                            if (nd.isColliderNode) {
                                hasExplicitColliderNodes = true;
                                break;
                            }
                        }

                        std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                        std::vector<uint8_t> nodeVisible(nodes.size(), 1);
                        for (size_t ni = 0; ni < nodes.size(); ++ni) {
                            const auto& nd = nodes[ni];
                            const ModelNodeOverride* ov = e.FindNodeOverride(static_cast<int>(ni));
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

                            bool wantsCol = false;
                            ColliderMode effMode = e.colliderMode;
                            if (nd.isColliderNode) {
                                wantsCol = true;
                                effMode = nd.isBoxColliderNode ? ColliderMode::Box : ColliderMode::MeshTriangles;
                            } else if (e.colliderMode == ColliderMode::MeshTriangles || e.colliderMode == ColliderMode::Box) {
                                wantsCol = (nd.lodLevel <= 0);
                            } else if (e.colliderMode == ColliderMode::Auto) {
                                // Use explicit COL_/UCX_ nodes when present; otherwise collide non-skinned LOD0/non-LOD visuals
                                wantsCol = !hasExplicitColliderNodes && (nd.lodLevel <= 0);
                            }

                            if (!wantsCol) continue;
                            for (int subIdx : nd.subMeshIndices) {
                                if (subIdx >= 0 && subIdx < static_cast<int>(subs.size())) {
                                    addSubCollider(subs[subIdx], nodeWorld[ni], effMode);
                                }
                            }
                        }
                    }
                }
            }
        } else if (spawnStaticTargets && e.type == EntityType::EnemySpawn) {
            AddTargetDummy(physics, e.id, e.position);
        }
    }

    physics.OptimizeBroadPhase();
    FPS_LOG_INFO("Built physics for level '%s': %d static boxes, %d triangle-mesh colliders",
                 level.name.c_str(), boxColliderCount, meshColliderCount);
    return true;
}

void LevelScene::FixedUpdate(float fixedDt) {
    m_elapsedTime += fixedDt;
    for (RuntimeTargetPart& part : m_targetParts) {
        if (part.hitFlashTimer > 0.0f) {
            part.hitFlashTimer = std::max(0.0f, part.hitFlashTimer - fixedDt);
        }
    }
}

void LevelScene::NotifyTargetHit(uint32_t entityId, physics::HitboxZone zone) {
    for (RuntimeTargetPart& part : m_targetParts) {
        if (part.entityId == entityId && part.zone == zone) {
            part.hitFlashTimer = 0.22f;
        }
    }
}

void LevelScene::SetEntityCollidersEnabled(physics::PhysicsWorld& physics, uint32_t entityId, bool enabled) {
    auto it = m_entityStaticBodyIds.find(entityId);
    if (it == m_entityStaticBodyIds.end()) return;
    for (uint32_t bid : it->second) {
        physics.SetBodyEnabled(bid, enabled);
    }
}

void LevelScene::SubmitDraws(renderer::ForwardRenderer& renderer,
                             const LevelData& level,
                             const shooting::BallisticsSystem* ballistics,
                             bool showEditorMarkers,
                             uint32_t selectedEntityId,
                             renderer::MaterialManager* materials) const {
    renderer.SetLightmapWorldBounds(level.lightmapBounds);
    for (const LevelEntity& e : level.entities) {
        if (!e.modelPath.empty()) {
            // Rendered as a custom FBX/glTF model via ModelManager
            continue;
        }
        if (!level.IsEntityEffectivelyEnabled(e)) {
            continue;
        }
        if (e.type == EntityType::Empty) {
            if (showEditorMarkers && e.id == selectedEntityId) {
                const glm::mat4 world = glm::scale(level.ComputeEntityWorldMatrix(e), glm::vec3{0.35f});
                renderer.Submit({
                    .mesh = &m_unitBoxMesh,
                    .texture = &m_whiteTex,
                    .model = world,
                    .tint = {0.35f, 0.90f, 1.0f, 0.75f},
                    .castShadow = false
                });
            }
            continue;
        }
        if (e.type == EntityType::Light) {
            const glm::mat4 world = level.ComputeEntityWorldMatrix(e);
            const glm::vec3 worldPos = glm::vec3(world[3]);

            if (e.lightMode != LightBakeMode::BakedOnly) {
                float intensity = e.lightIntensity;
                if (e.lightFlickerAmplitude > 0.001f && e.lightFlickerSpeed > 0.01f) {
                    const float phase = static_cast<float>(e.id) * 1.6180339f;
                    const float t = m_elapsedTime * e.lightFlickerSpeed + phase;
                    const float wave = 0.65f * std::sin(t * 6.2831853f) + 0.35f * std::sin(t * 14.87f + 1.3f);
                    intensity = std::max(0.0f, intensity * (1.0f + wave * e.lightFlickerAmplitude));
                }

                renderer::SceneLight sl{};
                sl.position = worldPos;
                const glm::vec3 fwd = -glm::vec3(world[2]);
                const float fwdLen = glm::length(fwd);
                sl.direction = (fwdLen > 1e-5f) ? (fwd / fwdLen) : glm::vec3{0.0f, -1.0f, 0.0f};
                sl.color = e.lightColor;
                sl.intensity = intensity;
                sl.range = e.lightRange;
                if (e.lightKind == LightKind::Spot) {
                    const float innerRad = glm::radians(std::clamp(e.lightSpotInnerDeg, 1.0f, 89.0f));
                    const float outerRad = glm::radians(std::clamp(std::max(e.lightSpotOuterDeg, e.lightSpotInnerDeg + 1.0f), 2.0f, 89.5f));
                    sl.cosInner = std::cos(innerRad);
                    sl.cosOuter = std::cos(outerRad);
                } else {
                    sl.cosInner = -2.0f;
                    sl.cosOuter = -2.0f;
                }
                sl.vertexOnly = (e.lightMode == LightBakeMode::Vertex);
                sl.dynamicOnly = (e.lightMode == LightBakeMode::Mixed);
                renderer.SubmitLight(sl);
            }

            if (showEditorMarkers) {
                glm::vec4 markerTint{e.lightColor.r, e.lightColor.g, e.lightColor.b, 0.95f};
                if (e.id == selectedEntityId) {
                    markerTint = glm::mix(markerTint, glm::vec4{1.0f, 1.0f, 1.0f, 1.0f}, 0.5f);
                }
                glm::mat4 bulb = glm::translate(glm::mat4(1.0f), worldPos);
                bulb = glm::scale(bulb, glm::vec3{0.35f});
                renderer.Submit({
                    .mesh = &m_unitBoxMesh,
                    .texture = &m_whiteTex,
                    .model = bulb,
                    .tint = markerTint,
                    .castShadow = false
                });
            }
            continue;
        }
        if (e.type == EntityType::StaticMesh) {
            const renderer::Texture* tex = &m_floorTex;
            if (e.textureIndex == 1) tex = &m_wallTex;
            else if (e.textureIndex == 2) tex = &m_accentTex;

            const renderer::GpuMaterial* customMat = nullptr;
            if (materials && !e.materialPath.empty()) {
                customMat = materials->GetOrLoad(e.materialPath);
            }

            glm::vec4 tint = e.tint;
            if (showEditorMarkers && e.id == selectedEntityId) {
                tint = glm::mix(tint, glm::vec4{1.0f, 0.92f, 0.35f, 1.0f}, 0.35f);
            }

            const bool hasBakedLm = (!level.bakedLightmapPages.empty() || !level.bakedLightmapRGBA.empty() ||
                                     e.lightmapScaleOffset.x > 0.0f || level.lightmapBounds.z > 0.0f);
            const renderer::Texture& lmTex = GetLightmapTexture(e.lightmapIndex);
            renderer.Submit({
                .mesh = &m_unitBoxMesh,
                .texture = tex,
                .model = level.ComputeEntityWorldMatrix(e),
                .tint = tint,
                .lightmap = (hasBakedLm && lmTex.GetId() != 0) ? &lmTex : nullptr,
                .material = customMat
            });
        } else if (e.type == EntityType::AmmoPickup) {
            glm::vec4 tint = e.tint;
            if (e.pickupKind == PickupType::Medkit)           tint = {0.22f, 0.95f, 0.42f, 1.0f};
            else if (e.pickupKind == PickupType::ArmorPlate)  tint = {0.24f, 0.82f, 1.0f, 1.0f};
            else if (e.pickupKind == PickupType::AmmoBox)     tint = {1.0f, 0.86f, 0.25f, 1.0f};
            else if (e.pickupKind == PickupType::GrenadePack) tint = {0.62f, 0.82f, 0.30f, 1.0f};
            if (showEditorMarkers && e.id == selectedEntityId) {
                tint = glm::mix(tint, glm::vec4{1.0f, 1.0f, 1.0f, 1.0f}, 0.4f);
            }
            renderer.Submit({
                .mesh = &m_unitBoxMesh,
                .texture = &m_accentTex,
                .model = level.ComputeEntityWorldMatrix(e),
                .tint = tint
            });
        } else if (showEditorMarkers) {
            if (e.type == EntityType::TriggerVolume) {
                continue; // Rendered as dedicated unlit semi-transparent volume + wireframe in EditorApp
            }
            glm::vec4 tint = e.tint;
            if (e.id == selectedEntityId) {
                tint = glm::mix(tint, glm::vec4{1.0f, 1.0f, 1.0f, 1.0f}, 0.45f);
            }
            // Offset spawn markers vertically so feet sit at entity origin (supporting parent hierarchies)
            glm::mat4 model = level.ComputeEntityWorldMatrix(e);
            if (e.type == EntityType::PlayerSpawn || e.type == EntityType::EnemySpawn ||
                e.type == EntityType::ExplosiveBarrel || e.type == EntityType::LevelEnd ||
                e.type == EntityType::InteractionPoint) {
                model = glm::translate(model, glm::vec3{0.0f, 0.5f, 0.0f});
            }
            renderer.Submit({
                .mesh = &m_unitBoxMesh,
                .texture = &m_whiteTex,
                .model = model,
                .tint = tint,
                .castShadow = false
            });
        }
    }

    // Draw built target dummies (during Runtime / PIE)
    if (!showEditorMarkers) {
        for (const RuntimeTargetPart& part : m_targetParts) {
            const float flash = std::clamp(part.hitFlashTimer / 0.22f, 0.0f, 1.0f);
            const glm::vec4 flashCol = (part.zone == physics::HitboxZone::Head)
                ? glm::vec4{1.0f, 0.95f, 0.25f, 1.0f}
                : glm::vec4{1.0f, 1.0f, 1.0f, 1.0f};
            renderer.Submit({
                .mesh = &part.mesh,
                .texture = &m_whiteTex,
                .model = part.model,
                .tint = glm::mix(part.baseTint, flashCol, flash)
            });
        }
    }

    if (ballistics) {
        ballistics->GetProjectiles().ForEachActiveConst([&](const shooting::Projectile& p) {
            renderer.Submit({
                .mesh = &m_projectileMesh,
                .texture = &m_whiteTex,
                .model = glm::translate(glm::mat4(1.0f), p.position),
                .tint = {1.0f, 0.85f, 0.25f, 1.0f}
            });
        });

        ballistics->GetImpacts().ForEachActiveConst([&](const shooting::ImpactPoint& imp) {
            const glm::vec4 col = imp.isHeadshot
                ? glm::vec4{1.0f, 0.15f, 0.15f, 1.0f}
                : (imp.isHitbox ? glm::vec4{1.0f, 0.65f, 0.15f, 1.0f} : glm::vec4{0.88f, 0.90f, 0.94f, 1.0f});
            renderer.Submit({
                .mesh = &m_impactMesh,
                .texture = &m_whiteTex,
                .model = glm::translate(glm::mat4(1.0f), imp.position),
                .tint = col
            });
        });
    }
}

glm::vec3 LevelScene::FindPlayerSpawn(const LevelData& level) const {
    for (const LevelEntity& e : level.entities) {
        if (e.type == EntityType::PlayerSpawn && level.IsEntityEffectivelyEnabled(e)) {
            return glm::vec3(level.ComputeEntityWorldMatrix(e)[3]);
        }
    }
    return {0.0f, 0.05f, 8.0f};
}

void LevelScene::AddTargetDummy(physics::PhysicsWorld& physics, uint32_t entityId, const glm::vec3& feetPos) {
    auto addPart = [&](const glm::vec3& offset, const glm::vec3& size, physics::HitboxZone zone, const glm::vec4& color) {
        const glm::vec3 center = feetPos + offset;
        physics.CreateHitboxBox(center, size, entityId, zone);

        RuntimeTargetPart part;
        part.mesh = renderer::Mesh::CreateBox(size, 1.0f);
        part.model = glm::translate(glm::mat4(1.0f), center);
        part.baseTint = color;
        part.zone = zone;
        part.entityId = entityId;
        m_targetParts.push_back(std::move(part));
    };

    addPart({-0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    addPart({ 0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    addPart({ 0.0f,  1.15f, 0.0f}, {0.50f, 0.62f, 0.26f}, physics::HitboxZone::Torso, {0.26f, 0.56f, 0.82f, 1.0f});
    addPart({-0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    addPart({ 0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    addPart({ 0.0f,  1.62f, 0.0f}, {0.26f, 0.28f, 0.26f}, physics::HitboxZone::Head,  {0.86f, 0.26f, 0.24f, 1.0f});
}

} // namespace fps::scene
