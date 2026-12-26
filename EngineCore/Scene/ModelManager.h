#pragma once

#include "Assets/Animator.h"
#include "Renderer/Model.h"
#include "Scene/LevelData.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace fps::renderer {
class ForwardRenderer;
class MaterialManager;
}

namespace fps::scene {

class ModelManager {
public:
    void Clear();
    void SetAssetsRoot(const std::string& assetsRoot);

    // Loads or retrieves a cached .fbx / .gltf / .glb model from disk (with optional texture search directory)
    const renderer::Model* GetOrLoad(const std::string& path, const std::string& textureSearchDir = "");
    renderer::Model* GetOrLoadMutable(const std::string& path, const std::string& textureSearchDir = "");
    void Invalidate(const std::string& path, const std::string& textureSearchDir = "");

    // Advances all active entity animators (zero allocations per frame)
    void UpdateAnimations(float dt, const LevelData& level);

    // Submits skinned/static custom models for all LevelEntities with non-empty modelPath
    void SubmitDraws(renderer::ForwardRenderer& renderer,
                     const LevelData& level,
                     bool highlightSelected = false,
                     uint32_t selectedEntityId = 0,
                     int selectedModelNodeIndex = -1,
                     renderer::MaterialManager* materials = nullptr,
                     const glm::vec3& cameraPos = {0.0f, 0.0f, 0.0f},
                     bool enableLod = true,
                     bool showColliders = false,
                     const renderer::Texture* lightmap = nullptr,
                     const std::vector<renderer::Texture>* lightmapPages = nullptr);

    assets::Animator* GetAnimator(uint32_t entityId);
    std::string ResolvePath(const std::string& path, bool expectDirectory = false) const;

private:

    std::string m_assetsRoot;
    std::unordered_map<std::string, std::unique_ptr<renderer::Model>> m_models;
    std::unordered_map<uint32_t, assets::Animator> m_animators;
    std::unordered_map<uint32_t, std::string> m_entityBoundPaths;
    std::vector<glm::mat4> m_nodeWorldScratch;
    std::vector<uint8_t> m_nodeVisibleScratch;
};

} // namespace fps::scene
