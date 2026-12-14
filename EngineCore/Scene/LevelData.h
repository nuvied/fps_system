#pragma once

#include "Renderer/CompressedTexture.h"
#include "Renderer/Material.h"
#include "Shooting/WeaponConfig.h"
#include "UI/UILayout.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::scene {

enum class EntityType : uint8_t {
    StaticMesh    = 0,
    PlayerSpawn   = 1,
    EnemySpawn    = 2,
    CoverNode     = 3,
    AmmoPickup    = 4,
    TriggerVolume = 5,
    Empty         = 6
};

inline const char* GetEntityTypeName(EntityType type) {
    switch (type) {
        case EntityType::StaticMesh:    return "StaticMesh";
        case EntityType::PlayerSpawn:   return "PlayerSpawn";
        case EntityType::EnemySpawn:    return "EnemySpawn";
        case EntityType::CoverNode:     return "CoverNode";
        case EntityType::AmmoPickup:    return "AmmoPickup";
        case EntityType::TriggerVolume: return "TriggerVolume";
        case EntityType::Empty:         return "Empty";
    }
    return "Unknown";
}

enum class ColliderMode : uint8_t {
    Auto          = 0, // Primitive boxes = Box; custom models = None unless colliderOnly
    None          = 1, // Purely visual (no physics collider)
    Box           = 2, // Jolt static box collider (fitted to entity scale or submesh AABB)
    MeshTriangles = 3  // Jolt exact triangle-mesh collider from model submesh geometry
};

inline const char* GetColliderModeName(ColliderMode mode) {
    switch (mode) {
        case ColliderMode::Auto:          return "Auto";
        case ColliderMode::None:          return "None";
        case ColliderMode::Box:           return "Box";
        case ColliderMode::MeshTriangles: return "MeshTriangles";
    }
    return "Auto";
}

struct ModelNodeOverride {
    int nodeIndex = -1;
    bool visible = true;
    glm::vec3 positionOffset{0.0f, 0.0f, 0.0f};
    glm::vec3 rotationOffsetDeg{0.0f, 0.0f, 0.0f};
    glm::vec3 scaleMultiplier{1.0f, 1.0f, 1.0f};
};

struct LevelEntity {
    uint32_t id = 0;
    uint32_t parentId = 0; // 0 = root entity; >0 = child of parentId
    bool enabled = true;   // Toggle visibility & participation in scene
    std::string name = "Entity";
    EntityType type = EntityType::StaticMesh;
    glm::vec3 position{0.0f, 0.0f, 0.0f};
    glm::vec3 rotationDeg{0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f, 1.0f, 1.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    int textureIndex = 0; // 0 = floor, 1 = wall, 2 = accent
    std::string modelPath; // Optional custom .fbx / .gltf / .glb asset path
    std::string modelTexturePath; // Optional textures folder override for imported glTF/FBX
    int modelSubMeshIndex = -1; // -1 = render full model, >= 0 = render only that specific submesh
    int animationClipIndex = 0;
    std::string materialPath; // Optional custom .mat.json PBR-lite material path
    std::string targetSceneName; // Optional scene name/next for TriggerVolume transitions
    ColliderMode colliderMode = ColliderMode::Auto;
    bool colliderOnly = false; // Invisible at runtime (Blender COL_ / UCX_ collider)
    int lodLevel = -1;         // -1 = always visible, 0/1/2 = LOD tier
    float lodMinDist = 0.0f;
    float lodMaxDist = 0.0f;   // > 0 enables distance-based LOD visibility [lodMinDist, lodMaxDist)
    std::vector<ModelNodeOverride> nodeOverrides; // Per-child node visibility & transform edits

    [[nodiscard]] glm::mat4 ComputeModelMatrix() const;
    static void DecomposeMatrixYXZ(const glm::mat4& m, glm::vec3& outPos, glm::vec3& outRotDeg, glm::vec3& outScale);
    [[nodiscard]] const ModelNodeOverride* FindNodeOverride(int nodeIndex) const {
        for (const auto& ov : nodeOverrides) {
            if (ov.nodeIndex == nodeIndex) return &ov;
        }
        return nullptr;
    }
    ModelNodeOverride& GetOrCreateNodeOverride(int nodeIndex) {
        for (auto& ov : nodeOverrides) {
            if (ov.nodeIndex == nodeIndex) return ov;
        }
        ModelNodeOverride ov;
        ov.nodeIndex = nodeIndex;
        nodeOverrides.push_back(ov);
        return nodeOverrides.back();
    }
};

enum class PackTextureProfile : uint8_t {
    Universal = 0, // Packs both PC (BC1/DXT1) and Mobile (ASTC 4x4) compressed textures
    PC_BC     = 1, // Packs PC (BC1/DXT1) only
    Mobile_ASTC = 2 // Packs Mobile (ASTC 4x4) only
};

struct LevelData {
    std::string name = "Untitled Level";
    std::vector<LevelEntity> entities;
    std::vector<shooting::WeaponConfig> weapons;

    // Optional packed compressed textures (index 0=floor, 1=wall, 2=accent, 3=baked lightmap)
    std::vector<renderer::PackedTextureAsset> packedTexturesPC;
    std::vector<renderer::PackedTextureAsset> packedTexturesMobile;

    // Optional packed PBR-lite material definitions (keyPath -> MaterialAsset)
    std::vector<std::pair<std::string, renderer::MaterialAsset>> materials;

    // Anchored runtime HUD layout (PC + Mobile)
    ui::UILayout hudLayout;
    bool hasPackedHudLayout = false;

    // Pre-baked Detour NavMesh binary tile bytes
    std::vector<uint8_t> packedNavMesh;

    // CPU-baked world-space lightmap (optional; if empty, auto-baked during PackBinaryArchive)
    glm::vec4 lightmapBounds{0.0f, 0.0f, 0.0f, 0.0f};
    uint32_t bakedLightmapSize = 0;
    std::vector<uint8_t> bakedLightmapRGBA;

    uint32_t AllocateEntityId() const;
    [[nodiscard]] const LevelEntity* FindEntityById(uint32_t id) const;
    [[nodiscard]] glm::mat4 ComputeEntityWorldMatrix(const LevelEntity& e) const;
    [[nodiscard]] bool IsEntityEffectivelyEnabled(const LevelEntity& e) const;
};

LevelData CreateDefaultGrayboxLevel();
LevelData CreateMinimalNewLevel();

bool SaveLevelJson(const std::string& path, const LevelData& level);
bool LoadLevelJson(const std::string& path, LevelData& outLevel);

// Compact binary archive ("FPSB" v2) containing level entities, weapon configs, baked lightmap, and compressed textures
bool PackBinaryArchive(const std::string& path,
                       const LevelData& level,
                       PackTextureProfile profile = PackTextureProfile::Universal,
                       bool includeLightmap = true);
bool LoadBinaryArchive(const std::string& path, LevelData& outLevel);

} // namespace fps::scene
