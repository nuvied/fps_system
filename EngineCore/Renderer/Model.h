#pragma once

#include "Assets/ModelData.h"
#include "Assets/Skeleton.h"
#include "Renderer/SkinnedMesh.h"
#include "Renderer/Texture.h"

#include <glm/vec4.hpp>
#include <string>
#include <vector>

namespace fps::renderer {

struct ModelMaterialSlot {
    std::string name;
    glm::vec4 baseColor{1.0f};
    glm::vec3 emissiveColor{0.0f};
    float metallic = 0.0f;
    float roughness = 0.65f;
    bool doubleSided = false;
    std::string sourceTextureUri;
    std::string resolvedAlbedoPath;
    std::string resolvedNormalPath;
    std::string resolvedOrmPath;
    std::string resolvedEmissivePath;
    int albedoTextureIndex = -1;
    bool hasEmbeddedTexture = false;
    std::vector<uint8_t> embeddedBytes;
    std::string embeddedExt = ".png";
    std::vector<int> subMeshIndices;
};

struct GpuSubMesh {
    std::string name;
    std::string materialName;
    std::string sourceTextureUri;
    std::string resolvedTexturePath;
    SkinnedMesh mesh;
    int textureIndex = -1; // Index into Model::m_textures (deduplicated GPU texture pool)
    int materialSlotIndex = -1; // Index into Model::m_materials
    bool hasTexture = false;
    bool doubleSided = false;
    bool isSkinned = false;
    glm::vec4 baseColor{1.0f};

    // CPU-side bounds & triangle data for Jolt Box/Mesh colliders and LOD distance checks
    glm::vec3 aabbMin{0.0f};
    glm::vec3 aabbMax{0.0f};
    std::vector<glm::vec3> collisionPositions;
    std::vector<uint32_t> collisionIndices;
};

class Model {
public:
    bool LoadFromFile(const std::string& path, const std::string& textureSearchPath = "");
    void Destroy();

    // Extracts all materials used by this model into individual .mat.json files (and embedded textures if any).
    // Returns paths relative to projectRoot (or full paths if projectRoot is empty), aligned with GetMaterials().
    bool ExtractAllMaterials(const std::string& outMaterialsDir,
                             const std::string& projectRoot,
                             std::vector<std::string>& outMaterialPaths) const;

    [[nodiscard]] const std::vector<GpuSubMesh>& GetSubMeshes() const { return m_subMeshes; }
    [[nodiscard]] const std::vector<ModelMaterialSlot>& GetMaterials() const { return m_materials; }
    [[nodiscard]] const Texture* GetTextureByIndex(int index) const {
        if (index >= 0 && index < static_cast<int>(m_textures.size())) {
            return &m_textures[index];
        }
        return nullptr;
    }
    [[nodiscard]] const Texture& GetSubMeshTexture(const GpuSubMesh& sub) const {
        if (sub.hasTexture && sub.textureIndex >= 0 && sub.textureIndex < static_cast<int>(m_textures.size())) {
            return m_textures[sub.textureIndex];
        }
        return m_fallbackWhite;
    }
    [[nodiscard]] const std::vector<assets::ModelNode>& GetNodes() const { return m_nodes; }
    [[nodiscard]] const assets::Skeleton& GetSkeleton() const { return m_skeleton; }
    [[nodiscard]] assets::Skeleton& GetMutableSkeleton() { return m_skeleton; }
    [[nodiscard]] bool HasSkinning() const { return m_hasSkinning; }
    [[nodiscard]] const Texture& GetFallbackWhiteTexture() const { return m_fallbackWhite; }
    [[nodiscard]] const std::string& GetSourcePath() const { return m_sourcePath; }
    [[nodiscard]] const std::string& GetTextureSearchDir() const { return m_textureSearchDir; }

private:
    std::string m_sourcePath;
    std::string m_textureSearchDir;
    std::vector<Texture> m_textures; // Deduplicated GPU texture pool shared by all submeshes
    std::vector<GpuSubMesh> m_subMeshes;
    std::vector<ModelMaterialSlot> m_materials;
    std::vector<assets::ModelNode> m_nodes;
    assets::Skeleton m_skeleton;
    Texture m_fallbackWhite;
    bool m_hasSkinning = false;
};

} // namespace fps::renderer
