#include "Scene/LevelScene.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/MaterialManager.h"
#include "Scene/ModelManager.h"
#include "Shooting/Ballistics.h"

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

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
    return m_lightmapTex.CreateRGBA8(width, height, rgbaPixels, false);
}

bool LevelScene::BuildPhysicsFromLevel(physics::PhysicsWorld& physics,
                                       const LevelData& level,
                                       bool spawnStaticTargets,
                                       ModelManager* models) {
    m_targetParts.clear();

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
                physics.CreateStaticBox(worldPos, worldScale, e.rotationDeg);
            } else if (models) {
                const renderer::Model* mdl = models->GetOrLoad(e.modelPath, e.modelTexturePath);
                if (!mdl) continue;
                const glm::mat4 entityWorld = level.ComputeEntityWorldMatrix(e);
                const auto& subs = mdl->GetSubMeshes();

                auto addSubCollider = [&](const renderer::GpuSubMesh& sub, const glm::mat4& worldMat, ColliderMode mode) {
                    if (mode == ColliderMode::MeshTriangles || (mode == ColliderMode::Auto && e.colliderOnly)) {
                        physics.CreateStaticMeshCollider(sub.collisionPositions, sub.collisionIndices, worldMat);
                    } else if (mode == ColliderMode::Box) {
                        const glm::vec3 localCenter = (sub.aabbMin + sub.aabbMax) * 0.5f;
                        const glm::vec3 localSize = glm::max(sub.aabbMax - sub.aabbMin, glm::vec3{0.05f});
                        const glm::vec3 worldCenter = glm::vec3(worldMat * glm::vec4(localCenter, 1.0f));
                        const glm::vec3 worldScale{
                            glm::length(glm::vec3(worldMat[0])) * localSize.x,
                            glm::length(glm::vec3(worldMat[1])) * localSize.y,
                            glm::length(glm::vec3(worldMat[2])) * localSize.z
                        };
                        physics.CreateStaticBox(worldCenter, worldScale, e.rotationDeg);
                    }
                };

                if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size())) {
                    addSubCollider(subs[e.modelSubMeshIndex], entityWorld, e.colliderMode);
                } else {
                    const auto& nodes = mdl->GetNodes();
                    std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                    for (size_t ni = 0; ni < nodes.size(); ++ni) {
                        const auto& nd = nodes[ni];
                        const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                            ? nodeWorld[nd.parentIndex] : entityWorld;
                        nodeWorld[ni] = pMat * nd.localMatrix;

                        const bool wantsCol = (e.colliderMode == ColliderMode::MeshTriangles || e.colliderMode == ColliderMode::Box)
                            || nd.isColliderNode;
                        if (!wantsCol) continue;
                        const ColliderMode effMode = nd.isColliderNode ? ColliderMode::MeshTriangles : e.colliderMode;
                        for (int subIdx : nd.subMeshIndices) {
                            if (subIdx >= 0 && subIdx < static_cast<int>(subs.size())) {
                                addSubCollider(subs[subIdx], nodeWorld[ni], effMode);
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
    return true;
}

void LevelScene::FixedUpdate(float fixedDt) {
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

void LevelScene::SubmitDraws(renderer::ForwardRenderer& renderer,
                             const LevelData& level,
                             const shooting::BallisticsSystem* ballistics,
                             bool showEditorMarkers,
                             uint32_t selectedEntityId,
                             renderer::MaterialManager* materials) const {
    renderer.SetLightmapWorldBounds(level.lightmapBounds);
    for (const LevelEntity& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e)) {
            continue;
        }
        if (!e.modelPath.empty()) {
            // Rendered as a custom FBX/glTF model via ModelManager
            continue;
        }
        if (e.type == EntityType::Empty) {
            if (showEditorMarkers && e.id == selectedEntityId) {
                const glm::mat4 world = glm::scale(level.ComputeEntityWorldMatrix(e), glm::vec3{0.35f});
                renderer.Submit({
                    .mesh = &m_unitBoxMesh,
                    .texture = &m_whiteTex,
                    .model = world,
                    .tint = {0.35f, 0.90f, 1.0f, 0.75f}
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

            renderer.Submit({
                .mesh = &m_unitBoxMesh,
                .texture = tex,
                .model = level.ComputeEntityWorldMatrix(e),
                .tint = tint,
                .lightmap = &m_lightmapTex,
                .material = customMat
            });
        } else if (e.type == EntityType::AmmoPickup) {
            glm::vec4 tint = e.tint;
            if (showEditorMarkers && e.id == selectedEntityId) {
                tint = glm::mix(tint, glm::vec4{1.0f, 1.0f, 1.0f, 1.0f}, 0.4f);
            }
            renderer.Submit({
                .mesh = &m_unitBoxMesh,
                .texture = &m_accentTex,
                .model = e.ComputeModelMatrix(),
                .tint = tint
            });
        } else if (showEditorMarkers) {
            glm::vec4 tint = e.tint;
            if (e.id == selectedEntityId) {
                tint = glm::mix(tint, glm::vec4{1.0f, 1.0f, 1.0f, 1.0f}, 0.45f);
            }
            // Offset spawn markers vertically so feet sit at e.position
            glm::mat4 model = e.ComputeModelMatrix();
            if (e.type == EntityType::PlayerSpawn || e.type == EntityType::EnemySpawn) {
                model = glm::translate(glm::mat4(1.0f), e.position + glm::vec3{0.0f, e.scale.y * 0.5f, 0.0f});
                model = glm::scale(model, e.scale);
            }
            renderer.Submit({
                .mesh = &m_unitBoxMesh,
                .texture = &m_whiteTex,
                .model = model,
                .tint = tint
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
        if (e.type == EntityType::PlayerSpawn) {
            return e.position;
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
