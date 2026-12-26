#pragma once

#include "Assets/Skeleton.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::assets {

struct SkinnedVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec2 uv2{0.0f};
    glm::uvec4 boneIndices{0u, 0u, 0u, 0u};
    glm::vec4 boneWeights{1.0f, 0.0f, 0.0f, 0.0f};
};

struct SubMeshData {
    std::string name;
    std::string materialName;
    std::vector<SkinnedVertex> vertices;
    std::vector<uint32_t> indices;
    glm::vec4 baseColor{1.0f};
    glm::vec3 emissiveColor{0.0f};
    float metallic = 0.0f;
    float roughness = 0.65f;
    bool doubleSided = false;
    bool isSkinned = false;
    bool hasUv2 = false;
    std::string diffuseTexturePath;
    std::string diffuseTextureUri; // Original relative URI from glTF/FBX (e.g. "Env_texture/Windows_page1.jpg")
    std::string normalTexturePath;
    std::string normalTextureUri;
    std::string ormTexturePath;
    std::string ormTextureUri;
    std::string emissiveTexturePath;
    std::string emissiveTextureUri;
    std::vector<uint8_t> embeddedTextureBytes; // Optional embedded PNG/JPG bytes (GLB/FBX)
    std::string embeddedTextureExt = ".png";
};

struct ModelNode {
    std::string name;
    int parentIndex = -1;
    std::vector<int> children;
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f, 1.0f, 1.0f};
    glm::mat4 localMatrix{1.0f};
    std::vector<int> subMeshIndices;

    // Auto-detected from Blender naming conventions (*_LOD0/1/2, COL_*/*_COL, UCX_*/*_UCX, UBX_*/*_UBX)
    int lodLevel = -1;
    int lodGroupNodeIndex = -1; // Shared LOD group root pivot node (ensures atomic group switching)
    float lodMinDist = 0.0f;
    float lodMaxDist = 0.0f;
    bool isColliderNode = false;
    bool isBoxColliderNode = false;
};

struct ModelAsset {
    std::string sourcePath;
    std::vector<SubMeshData> subMeshes;
    std::vector<ModelNode> nodes; // Topological order (parents always precede children)
    Skeleton skeleton;
    bool hasSkinning = false;
};

} // namespace fps::assets
