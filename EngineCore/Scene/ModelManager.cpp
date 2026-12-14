#include "Scene/ModelManager.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/MaterialManager.h"

#include <SDL3/SDL_filesystem.h>
#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <filesystem>

namespace fps::scene {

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

    if (!m_assetsRoot.empty()) {
        const fs::path assetsDir(m_assetsRoot);
        const fs::path projRoot = assetsDir.parent_path();
        if (matches(projRoot / raw)) return (projRoot / raw).generic_string();
        if (matches(assetsDir / raw)) return (assetsDir / raw).generic_string();
        if (path.rfind("Assets/", 0) == 0 || path.rfind("Assets\\", 0) == 0) {
            if (matches(assetsDir / path.substr(7))) return (assetsDir / path.substr(7)).generic_string();
        }
    }

    if (const char* base = SDL_GetBasePath()) {
        const fs::path b(base);
        if (matches(b / raw)) return (b / raw).generic_string();
        if (matches(b / ".." / ".." / ".." / raw)) return (b / ".." / ".." / ".." / raw).generic_string();
    }

    const fs::path up3 = fs::path("..") / ".." / ".." / raw;
    if (matches(up3)) return up3.generic_string();
    return path;
}

const renderer::Model* ModelManager::GetOrLoad(const std::string& path, const std::string& textureSearchDir) {
    return GetOrLoadMutable(path, textureSearchDir);
}

void ModelManager::Invalidate(const std::string& path, const std::string& textureSearchDir) {
    const std::string key = path + "|" + textureSearchDir;
    m_models.erase(key);
}

renderer::Model* ModelManager::GetOrLoadMutable(const std::string& path, const std::string& textureSearchDir) {
    if (path.empty()) return nullptr;

    const std::string key = path + "|" + textureSearchDir;
    auto it = m_models.find(key);
    if (it != m_models.end()) {
        return it->second.get();
    }

    auto model = std::make_unique<renderer::Model>();
    const std::string resolvedModel = ResolvePath(path, false);
    const std::string resolvedTexDir = textureSearchDir.empty() ? "" : ResolvePath(textureSearchDir, true);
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
        if (!level.IsEntityEffectivelyEnabled(e) || e.modelPath.empty()) continue;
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
                               bool showColliders) {
    for (const LevelEntity& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e) || e.modelPath.empty()) continue;
        if (e.colliderOnly && !showColliders) continue;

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
        const glm::mat4* bonePtr = nullptr;
        int boneCount = 0;
        if (model->HasSkinning()) {
            auto it = m_animators.find(e.id);
            if (it != m_animators.end()) {
                bonePtr = it->second.GetFinalBoneMatrices().data();
                boneCount = it->second.GetBoneCount();
            }
        }

        // Individual unpacked/imported child submesh entity: draw ONLY that submesh directly at entityWorld!
        if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(model->GetSubMeshes().size())) {
            const auto& sub = model->GetSubMeshes()[e.modelSubMeshIndex];
            if (enableLod && e.lodMaxDist > 0.0f) {
                // Measure distance from shared LOD group root pivot so all meshes in LOD0/LOD1/LOD2 swap atomically!
                glm::vec3 lodPivot = glm::vec3(entityWorld * glm::vec4((sub.aabbMin + sub.aabbMax) * 0.5f, 1.0f));
                if (e.parentId != 0) {
                    const LevelEntity* anchor = level.FindEntityById(e.parentId);
                    // Step out of the *_LOD0/1/2 container up to the shared Building_01 group parent if present
                    if (anchor && anchor->lodLevel >= 0 && anchor->parentId != 0) {
                        if (const LevelEntity* groupRoot = level.FindEntityById(anchor->parentId)) {
                            anchor = groupRoot;
                        }
                    }
                    if (anchor) {
                        lodPivot = glm::vec3(level.ComputeEntityWorldMatrix(*anchor)[3]);
                    }
                }
                const float dist = glm::length(lodPivot - cameraPos);
                if (dist < e.lodMinDist || dist >= e.lodMaxDist) {
                    continue;
                }
            }

            renderer::SkinnedDrawCommand cmd{};
            cmd.modelAsset = model;
            cmd.model = entityWorld;
            cmd.tint = entityTint;
            cmd.boneMatrices = bonePtr;
            cmd.boneCount = boneCount;
            cmd.subMeshIndex = e.modelSubMeshIndex;
            cmd.materialOverride = customMat;
            renderer.SubmitSkinned(cmd);
            continue;
        }

        const auto& nodes = model->GetNodes();
        if (nodes.empty()) {
            renderer::SkinnedDrawCommand cmd{};
            cmd.modelAsset = model;
            cmd.model = entityWorld;
            cmd.tint = entityTint;
            cmd.boneMatrices = bonePtr;
            cmd.boneCount = boneCount;
            cmd.subMeshIndex = -1;
            cmd.materialOverride = customMat;
            renderer.SubmitSkinned(cmd);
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
            if (node.isColliderNode && !showColliders) {
                continue;
            }

            // Whole-model automatic distance-based LOD switching (atomic per LOD group pivot!)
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
                if (dist < node.lodMinDist || dist >= node.lodMaxDist) {
                    continue;
                }
            }

            glm::vec4 nodeTint = node.isColliderNode ? glm::vec4{0.15f, 0.95f, 0.45f, 0.55f} : entityTint;
            if (isEntitySelected && static_cast<int>(ni) == selectedModelNodeIndex) {
                nodeTint = glm::mix(nodeTint, glm::vec4{1.0f, 0.90f, 0.25f, 1.0f}, 0.45f);
            }

            for (int subIdx : node.subMeshIndices) {
                const bool subIsSkinned = (subIdx >= 0 && subIdx < static_cast<int>(model->GetSubMeshes().size()))
                    && model->GetSubMeshes()[subIdx].isSkinned;
                renderer::SkinnedDrawCommand cmd{};
                cmd.modelAsset = model;
                // Skinned submeshes deform in skeleton space under entityWorld; static nodes use full node hierarchy!
                cmd.model = subIsSkinned ? entityWorld : m_nodeWorldScratch[ni];
                cmd.tint = nodeTint;
                cmd.boneMatrices = bonePtr;
                cmd.boneCount = boneCount;
                cmd.subMeshIndex = subIdx;
                cmd.materialOverride = node.isColliderNode ? nullptr : customMat;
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
