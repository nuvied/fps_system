#include "Scene/ModelManager.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/LightmapBaker.h"
#include "Renderer/MaterialManager.h"

#include <SDL3/SDL_filesystem.h>
#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <filesystem>

namespace fps::scene {

namespace {

// Computes complementary screen-door dither fade encoded into tint.a:
//   returns  1.0f         -> 100% solid (no dither)
//   returns  0.0f         -> completely culled (skip draw)
//   returns +(2.0f + t)   -> fading OUT at lodMax boundary (t in 0..1)
//   returns -(2.0f + t)   -> complementary fading IN at lodMin boundary (t in 0..1)
float ComputeLodDitherAlpha(float dist, float lodMin, float lodMax) {
    if (lodMax <= 0.0f) return 1.0f;

    const bool noFarCull = (lodMax >= 9000.0f);
    const float bandMin = (lodMin > 0.0f) ? std::clamp(lodMin * 0.12f, 1.5f, 6.0f) : 0.0f;
    const float bandMax = noFarCull ? 0.0f : std::clamp(lodMax * 0.12f, 1.5f, 6.0f);

    if (lodMin > 0.0f && dist < lodMin - bandMin) return 0.0f;
    if (!noFarCull && dist >= lodMax + bandMax) return 0.0f;

    if (lodMin > 0.0f && dist < lodMin + bandMin) {
        const float t = std::clamp((dist - (lodMin - bandMin)) / (2.0f * bandMin), 0.0f, 1.0f);
        if (t <= 0.005f) return 0.0f;
        if (t >= 0.995f) return 1.0f;
        return -(2.0f + t);
    }
    if (!noFarCull && dist > lodMax - bandMax) {
        const float t = std::clamp(((lodMax + bandMax) - dist) / (2.0f * bandMax), 0.0f, 1.0f);
        if (t <= 0.005f) return 0.0f;
        if (t >= 0.995f) return 1.0f;
        return (2.0f + t);
    }
    return 1.0f;
}

} // namespace

void ModelManager::Clear() {
    m_animators.clear();
    m_entityBoundPaths.clear();
    m_models.clear();
}

void ModelManager::SetAssetsRoot(const std::string& assetsRoot) {
    if (m_assetsRoot != assetsRoot) {
        m_assetsRoot = assetsRoot;
        Clear();
    }
}

std::string ModelManager::ResolvePath(const std::string& path, bool expectDirectory) const {
    if (path.empty()) return "";
    namespace fs = std::filesystem;
    std::error_code ec;
    auto matches = [&](const fs::path& p) -> bool {
        if (p.empty() || !fs::exists(p, ec)) return false;
        if (expectDirectory) {
            // Allow either a texture folder OR a direct single texture file!
            return fs::is_directory(p, ec) || fs::is_regular_file(p, ec);
        }
        return fs::is_regular_file(p, ec);
    };

    const fs::path raw(path);
    if (matches(raw)) return raw.generic_string();

    std::string rel = path;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    const size_t assetsPos = rel.find("/Assets/");
    if (assetsPos != std::string::npos) {
        rel = rel.substr(assetsPos + 1);
        if (matches(rel)) return fs::path(rel).generic_string();
    }

    if (!m_assetsRoot.empty()) {
        const fs::path assetsDir(m_assetsRoot);
        const fs::path projRoot = assetsDir.parent_path();
        if (matches(projRoot / rel)) return (projRoot / rel).generic_string();
        if (matches(assetsDir / rel)) return (assetsDir / rel).generic_string();
        if (rel.rfind("Assets/", 0) == 0) {
            if (matches(assetsDir / rel.substr(7))) return (assetsDir / rel.substr(7)).generic_string();
        }
    }

    if (const char* base = SDL_GetBasePath()) {
        const fs::path b(base);
        if (matches(b / rel)) return (b / rel).generic_string();
        if (matches(b / ".." / ".." / ".." / rel)) return (b / ".." / ".." / ".." / rel).generic_string();
    }

    const fs::path up3 = fs::path("..") / ".." / ".." / rel;
    if (matches(up3)) return up3.generic_string();
    return path;
}

const renderer::Model* ModelManager::GetOrLoad(const std::string& path, const std::string& textureSearchDir) {
    return GetOrLoadMutable(path, textureSearchDir);
}

void ModelManager::Invalidate(const std::string& path, const std::string& textureSearchDir) {
    if (textureSearchDir.empty()) {
        m_models.erase(path);
    } else {
        m_models.erase(path + "|" + textureSearchDir);
    }
}

renderer::Model* ModelManager::GetOrLoadMutable(const std::string& path, const std::string& textureSearchDir) {
    if (path.empty()) return nullptr;

    if (textureSearchDir.empty()) {
        auto it = m_models.find(path);
        if (it != m_models.end()) {
            return it->second.get();
        }
        auto model = std::make_unique<renderer::Model>();
        const std::string resolvedModel = ResolvePath(path, false);
        if (!model->LoadFromFile(resolvedModel, "")) {
            m_models[path] = nullptr;
            return nullptr;
        }
        renderer::Model* ptr = model.get();
        m_models[path] = std::move(model);
        return ptr;
    }

    const std::string key = path + "|" + textureSearchDir;
    auto it = m_models.find(key);
    if (it != m_models.end()) {
        return it->second.get();
    }

    auto model = std::make_unique<renderer::Model>();
    const std::string resolvedModel = ResolvePath(path, false);
    const std::string resolvedTexDir = ResolvePath(textureSearchDir, true);
    if (!model->LoadFromFile(resolvedModel, resolvedTexDir)) {
        m_models[key] = nullptr; // Cache failure so we don't spam disk every frame
        return nullptr;
    }

    renderer::Model* ptr = model.get();
    m_models[key] = std::move(model);
    return ptr;
}

void ModelManager::UpdateAnimations(float dt, const LevelData& level) {
    for (const LevelEntity& e : level.entities) {
        if (e.colliderOnly || e.modelPath.empty() || e.modelSubMeshIndex >= 0) continue;
        if (!level.IsEntityEffectivelyEnabled(e)) continue;
        const renderer::Model* model = GetOrLoad(e.modelPath, e.modelTexturePath);
        if (!model || !model->HasSkinning()) continue;

        auto& anim = m_animators[e.id];
        auto& boundPath = m_entityBoundPaths[e.id];
        if (boundPath != e.modelPath) {
            boundPath = e.modelPath;
            anim.SetSkeleton(&model->GetSkeleton());
            anim.Play(e.animationClipIndex, true);
        } else if (!anim.IsUsingStateMachine() && anim.GetActiveClipIndex() != e.animationClipIndex && model->GetSkeleton().HasAnimations()) {
            anim.CrossFade(e.animationClipIndex, 0.20f, true);
        }

        anim.Update(dt);
    }
}

void ModelManager::SubmitDraws(renderer::ForwardRenderer& renderer,
                               const LevelData& level,
                               bool highlightSelected,
                               uint32_t selectedEntityId,
                               int selectedModelNodeIndex,
                               renderer::MaterialManager* materials,
                               const glm::vec3& cameraPos,
                               bool enableLod,
                               bool showColliders,
                               const renderer::Texture* lightmap,
                               const std::vector<renderer::Texture>* lightmapPages) {
    for (const LevelEntity& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e) || e.modelPath.empty()) continue;
        // Colliders are visualized as Unity-style wireframe edges in the editor overlay (never solid green fills)
        if (e.colliderOnly) continue;
        (void)showColliders;

        const renderer::Model* model = GetOrLoad(e.modelPath, e.modelTexturePath);
        if (!model) continue;

        const renderer::GpuMaterial* customMat = nullptr;
        if (materials && !e.materialPath.empty() && !e.colliderOnly) {
            customMat = materials->GetOrLoad(e.materialPath);
        }

        glm::vec4 entityTint = e.colliderOnly ? glm::vec4{0.15f, 0.95f, 0.45f, 0.55f} : e.tint;
        const bool isEntitySelected = (highlightSelected && e.id == selectedEntityId);
        if (isEntitySelected && selectedModelNodeIndex < 0) {
            entityTint = glm::mix(entityTint, glm::vec4{1.0f, 0.92f, 0.35f, 1.0f}, 0.25f);
        }

        const glm::mat4 entityWorld = level.ComputeEntityWorldMatrix(e);
        renderer::AmbientCubeProbe entityProbe{};
        if (level.lightProbes.IsValid() && e.lightmapScaleOffset.x <= 0.0f) {
            const LightProbe lp = level.lightProbes.SampleTrilinear(glm::vec3(entityWorld[3]) + glm::vec3{0.0f, 0.8f, 0.0f});
            for (int f = 0; f < 6; ++f) entityProbe.faces[f] = lp.faces[f];
            entityProbe.skyVisibility = lp.skyVisibility;
            entityProbe.valid = true;
        }
        const glm::mat4* bonePtr = nullptr;
        int boneCount = 0;
        if (model->HasSkinning()) {
            auto it = m_animators.find(e.id);
            if (it != m_animators.end()) {
                bonePtr = it->second.GetFinalBoneMatrices().data();
                boneCount = it->second.GetBoneCount();
            }
        }

        const auto& lmSet = level.lightmapBakeSettings;
        const int lmPadPx = std::clamp(lmSet.chartPaddingPx, 1, 16);
        const float lmPadFrac = std::clamp(static_cast<float>(lmPadPx) / 128.0f, 0.004f, 0.04f);
        auto ensureLightmapUv2ForSubMesh = [&](int subMeshIdx) {
            if (e.lightmapScaleOffset.x <= 0.0f || subMeshIdx < 0 ||
                subMeshIdx >= static_cast<int>(model->GetSubMeshes().size())) {
                return;
            }
            const auto& roSub = model->GetSubMeshes()[static_cast<size_t>(subMeshIdx)];
            if (roSub.isSkinned) return;
            const bool samePad = (std::abs(roSub.uv2PadFrac - lmPadFrac) < 1e-5f);
            if (roSub.uv2CheckedForLightmap && (!roSub.uv2AutoGenerated || samePad)) return;

            auto* mutModel = GetOrLoadMutable(e.modelPath, e.modelTexturePath);
            if (!mutModel || subMeshIdx >= static_cast<int>(mutModel->GetMutableSubMeshes().size())) return;
            auto& mutSub = mutModel->GetMutableSubMeshes()[static_cast<size_t>(subMeshIdx)];
            mutSub.uv2CheckedForLightmap = true;
            const bool overlap = renderer::LightmapBaker::HasOverlappingOrOutOfBoundsUV2(mutSub);
            bool needUnwrap = false;
            if (lmSet.overlapPolicy == renderer::OverlapUVPolicy::AlwaysRegenerateUV2) {
                needUnwrap = !mutSub.uv2AutoGenerated || !samePad;
            } else if (lmSet.overlapPolicy == renderer::OverlapUVPolicy::AutoFixOverlaps) {
                needUnwrap = (lmSet.autoGenerateUV2 && !mutSub.hasUv2) || overlap || (mutSub.uv2AutoGenerated && !samePad);
            } else {
                needUnwrap = (lmSet.autoGenerateUV2 && !mutSub.hasUv2);
            }
            if (needUnwrap) {
                // Never run slow xatlas synchronously during rendering! Cached xatlas UV2s are loaded
                // instantaneously from Lightmaps/<stem>_uv2.bin; uncached meshes fall back to fast box-projection.
                renderer::LightmapBaker::AutoGenerateLightmapUV2(mutSub, lmPadFrac, false);
            }
        };

        // Individual unpacked/imported child submesh entity: draw ONLY that submesh directly at entityWorld!
        if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(model->GetSubMeshes().size())) {
            const auto& sub = model->GetSubMeshes()[e.modelSubMeshIndex];
            ensureLightmapUv2ForSubMesh(e.modelSubMeshIndex);
            float effLodMin = e.lodMinDist;
            float effLodMax = e.lodMaxDist;
            const LevelEntity* lodContainer = (e.lodMaxDist > 0.0f) ? &e : nullptr;
            if (effLodMax <= 0.0f && e.parentId != 0) {
                uint32_t curId = e.parentId;
                for (int guard = 0; curId != 0 && guard < 16; ++guard) {
                    const LevelEntity* p = level.FindEntityById(curId);
                    if (!p) break;
                    if (p->lodMaxDist > 0.0f) {
                        effLodMin = p->lodMinDist;
                        effLodMax = p->lodMaxDist;
                        lodContainer = p;
                        break;
                    }
                    curId = p->parentId;
                }
            }
            float lodDitherAlpha = 1.0f;
            if (enableLod && effLodMax > 0.0f) {
                // Measure distance from shared LOD group root pivot so all meshes in LOD0/LOD1/LOD2 swap atomically!
                glm::vec3 lodPivot = glm::vec3(entityWorld * glm::vec4((sub.aabbMin + sub.aabbMax) * 0.5f, 1.0f));
                const LevelEntity* anchor = (lodContainer && lodContainer != &e)
                    ? lodContainer
                    : (e.parentId != 0 ? level.FindEntityById(e.parentId) : nullptr);
                // Step out of the *_LOD0/1/2 container up to a shared Building_01 group parent (but not root *_BlenderImport at origin)
                if (anchor && anchor->lodLevel >= 0 && anchor->parentId != 0) {
                    if (const LevelEntity* groupRoot = level.FindEntityById(anchor->parentId)) {
                        if (groupRoot->parentId != 0) {
                            anchor = groupRoot;
                        }
                    }
                }
                if (anchor && anchor->parentId != 0) {
                    lodPivot = glm::vec3(level.ComputeEntityWorldMatrix(*anchor)[3]);
                }
                const float dist = glm::length(lodPivot - cameraPos);
                lodDitherAlpha = ComputeLodDitherAlpha(dist, effLodMin, effLodMax);
                if (lodDitherAlpha == 0.0f) {
                    continue;
                }
            }

            if (e.IsMaterialSlotDeleted(sub.materialSlotIndex)) {
                continue;
            }
            const renderer::GpuMaterial* subMat = customMat;
            if (!e.colliderOnly && materials && sub.materialSlotIndex >= 0 &&
                sub.materialSlotIndex < static_cast<int>(e.materialSlotOverrides.size()) &&
                !e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)].empty()) {
                subMat = materials->GetOrLoad(e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)]);
            }

            renderer::SkinnedDrawCommand cmd{};
            cmd.modelAsset = model;
            cmd.model = entityWorld;
            cmd.tint = entityTint;
            const bool isBlendMat = (subMat && subMat->asset.alphaMode == renderer::AlphaMode::Blend);
            if (!isBlendMat && std::abs(lodDitherAlpha) > 1.5f) {
                cmd.tint.a = lodDitherAlpha;
            }
            cmd.boneMatrices = bonePtr;
            cmd.boneCount = boneCount;
            cmd.subMeshIndex = e.modelSubMeshIndex;
            cmd.materialOverride = subMat;
            cmd.lightProbe = entityProbe;
            if (e.lightmapScaleOffset.x > 0.0f) {
                const renderer::Texture* lmTex = lightmap;
                if (lightmapPages && e.lightmapIndex >= 0 && e.lightmapIndex < static_cast<int>(lightmapPages->size())) {
                    const auto& pgTex = (*lightmapPages)[static_cast<size_t>(e.lightmapIndex)];
                    if (pgTex.GetId() != 0) lmTex = &pgTex;
                }
                if (lmTex) {
                    cmd.lightmap = lmTex;
                    cmd.lightmapScaleOffset = e.lightmapScaleOffset;
                }
            }
            renderer.SubmitSkinned(cmd);
            continue;
        }

        const auto& nodes = model->GetNodes();
        if (nodes.empty()) {
            const bool singleSubLightmapped = (e.lightmapScaleOffset.x > 0.0f && model->GetSubMeshes().size() == 1);
            const renderer::Texture* singleLmTex = nullptr;
            if (singleSubLightmapped) {
                ensureLightmapUv2ForSubMesh(0);
                singleLmTex = lightmap;
                if (lightmapPages && e.lightmapIndex >= 0 && e.lightmapIndex < static_cast<int>(lightmapPages->size())) {
                    const auto& pgTex = (*lightmapPages)[static_cast<size_t>(e.lightmapIndex)];
                    if (pgTex.GetId() != 0) singleLmTex = &pgTex;
                }
            }
            if (!e.materialSlotOverrides.empty() && !e.colliderOnly) {
                const auto& subs = model->GetSubMeshes();
                for (size_t si = 0; si < subs.size(); ++si) {
                    const int slotIdx = subs[si].materialSlotIndex;
                    if (e.IsMaterialSlotDeleted(slotIdx)) {
                        continue;
                    }
                    const renderer::GpuMaterial* slotMat = customMat;
                    if (materials && slotIdx >= 0 && slotIdx < static_cast<int>(e.materialSlotOverrides.size()) &&
                        !e.materialSlotOverrides[static_cast<size_t>(slotIdx)].empty()) {
                        slotMat = materials->GetOrLoad(e.materialSlotOverrides[static_cast<size_t>(slotIdx)]);
                    }
                    renderer::SkinnedDrawCommand cmd{};
                    cmd.modelAsset = model;
                    cmd.model = entityWorld;
                    cmd.tint = entityTint;
                    cmd.boneMatrices = bonePtr;
                    cmd.boneCount = boneCount;
                    cmd.subMeshIndex = static_cast<int>(si);
                    cmd.materialOverride = slotMat;
                    cmd.lightProbe = entityProbe;
                    if (singleLmTex) {
                        cmd.lightmap = singleLmTex;
                        cmd.lightmapScaleOffset = e.lightmapScaleOffset;
                    }
                    renderer.SubmitSkinned(cmd);
                }
            } else {
                renderer::SkinnedDrawCommand cmd{};
                cmd.modelAsset = model;
                cmd.model = entityWorld;
                cmd.tint = entityTint;
                cmd.boneMatrices = bonePtr;
                cmd.boneCount = boneCount;
                cmd.subMeshIndex = -1;
                cmd.materialOverride = customMat;
                cmd.lightProbe = entityProbe;
                if (singleLmTex) {
                    cmd.lightmap = singleLmTex;
                    cmd.lightmapScaleOffset = e.lightmapScaleOffset;
                }
                renderer.SubmitSkinned(cmd);
            }
            continue;
        }

        // Reuse scratch buffers (zero heap allocation after initial warm-up)
        m_nodeWorldScratch.resize(nodes.size());
        m_nodeVisibleScratch.resize(nodes.size());

        for (size_t ni = 0; ni < nodes.size(); ++ni) {
            const auto& node = nodes[ni];
            const ModelNodeOverride* ov = e.FindNodeOverride(static_cast<int>(ni));

            const bool parentVis = (node.parentIndex >= 0 && node.parentIndex < static_cast<int>(ni))
                ? (m_nodeVisibleScratch[node.parentIndex] != 0) : true;
            const bool selfVis = ov ? ov->visible : true;
            const bool effectiveVis = parentVis && selfVis;
            m_nodeVisibleScratch[ni] = effectiveVis ? 1 : 0;

            glm::mat4 local = node.localMatrix;
            if (ov) {
                glm::mat4 delta(1.0f);
                delta = glm::translate(delta, ov->positionOffset);
                delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.y), {0.0f, 1.0f, 0.0f});
                delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.x), {1.0f, 0.0f, 0.0f});
                delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.z), {0.0f, 0.0f, 1.0f});
                delta = glm::scale(delta, ov->scaleMultiplier);
                local = local * delta;
            }

            const glm::mat4 parentWorld = (node.parentIndex >= 0 && node.parentIndex < static_cast<int>(ni))
                ? m_nodeWorldScratch[node.parentIndex] : entityWorld;
            m_nodeWorldScratch[ni] = parentWorld * local;

            if (!effectiveVis || node.subMeshIndices.empty()) {
                continue;
            }
            if (node.isColliderNode) {
                continue;
            }

            // Whole-model automatic distance-based LOD switching with complementary dithered cross-fade!
            float nodeLodDither = 1.0f;
            if (enableLod && node.lodMaxDist > 0.0f) {
                glm::vec3 lodPivot{0.0f};
                if (node.lodGroupNodeIndex >= 0 && node.lodGroupNodeIndex < static_cast<int>(m_nodeWorldScratch.size())) {
                    lodPivot = glm::vec3(m_nodeWorldScratch[node.lodGroupNodeIndex][3]);
                } else {
                    const int firstSub = node.subMeshIndices[0];
                    glm::vec3 localCenter{0.0f};
                    if (firstSub >= 0 && firstSub < static_cast<int>(model->GetSubMeshes().size())) {
                        const auto& s = model->GetSubMeshes()[firstSub];
                        localCenter = (s.aabbMin + s.aabbMax) * 0.5f;
                    }
                    lodPivot = glm::vec3(m_nodeWorldScratch[ni] * glm::vec4(localCenter, 1.0f));
                }
                const float dist = glm::length(lodPivot - cameraPos);
                nodeLodDither = ComputeLodDitherAlpha(dist, node.lodMinDist, node.lodMaxDist);
                if (nodeLodDither == 0.0f) {
                    continue;
                }
            }

            glm::vec4 nodeTint = node.isColliderNode ? glm::vec4{0.15f, 0.95f, 0.45f, 0.55f} : entityTint;
            if (isEntitySelected && static_cast<int>(ni) == selectedModelNodeIndex) {
                nodeTint = glm::mix(nodeTint, glm::vec4{1.0f, 0.90f, 0.25f, 1.0f}, 0.45f);
            }

            for (int subIdx : node.subMeshIndices) {
                const bool validSub = (subIdx >= 0 && subIdx < static_cast<int>(model->GetSubMeshes().size()));
                if (validSub && !node.isColliderNode && e.IsMaterialSlotDeleted(model->GetSubMeshes()[subIdx].materialSlotIndex)) {
                    continue;
                }
                const bool subIsSkinned = validSub && model->GetSubMeshes()[subIdx].isSkinned;
                const renderer::GpuMaterial* slotMat = customMat;
                if (!node.isColliderNode && !e.colliderOnly && materials && validSub) {
                    const int slotIdx = model->GetSubMeshes()[subIdx].materialSlotIndex;
                    if (slotIdx >= 0 && slotIdx < static_cast<int>(e.materialSlotOverrides.size()) &&
                        !e.materialSlotOverrides[static_cast<size_t>(slotIdx)].empty()) {
                        slotMat = materials->GetOrLoad(e.materialSlotOverrides[static_cast<size_t>(slotIdx)]);
                    }
                }
                renderer::SkinnedDrawCommand cmd{};
                cmd.modelAsset = model;
                // Skinned submeshes deform in skeleton space under entityWorld; static nodes use full node hierarchy!
                cmd.model = subIsSkinned ? entityWorld : m_nodeWorldScratch[ni];
                cmd.tint = nodeTint;
                const bool isBlendSlot = (slotMat && slotMat->asset.alphaMode == renderer::AlphaMode::Blend);
                if (!isBlendSlot && std::abs(nodeLodDither) > 1.5f) {
                    cmd.tint.a = nodeLodDither;
                }
                cmd.boneMatrices = bonePtr;
                cmd.boneCount = boneCount;
                cmd.subMeshIndex = subIdx;
                cmd.materialOverride = node.isColliderNode ? nullptr : slotMat;
                cmd.lightProbe = entityProbe;
                renderer.SubmitSkinned(cmd);
            }
        }
    }
}

assets::Animator* ModelManager::GetAnimator(uint32_t entityId) {
    auto it = m_animators.find(entityId);
    return (it != m_animators.end()) ? &it->second : nullptr;
}

} // namespace fps::scene
