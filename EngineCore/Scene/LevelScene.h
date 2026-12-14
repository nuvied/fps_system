#pragma once

#include "Physics/PhysicsWorld.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"
#include "Scene/LevelData.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <vector>

namespace fps::renderer {
class ForwardRenderer;
class MaterialManager;
}

namespace fps::shooting {
class BallisticsSystem;
}

namespace fps::scene {

class ModelManager;

struct RuntimeTargetPart {
    renderer::Mesh mesh;
    glm::mat4 model{1.0f};
    glm::vec4 baseTint{1.0f};
    physics::HitboxZone zone = physics::HitboxZone::Torso;
    uint32_t entityId = 0;
    float hitFlashTimer = 0.0f;
};

class LevelScene {
public:
    bool InitializeResources();
    void DestroyResources();

    // Builds Jolt static world colliders (boxes + Blender COL_/UCX_ triangle-mesh colliders)
    bool BuildPhysicsFromLevel(physics::PhysicsWorld& physics,
                               const LevelData& level,
                               bool spawnStaticTargets = false,
                               ModelManager* models = nullptr);

    // Uploads platform-appropriate compressed textures (ASTC on mobile, BC1/DXT1 on PC) if present in LevelData
    void ApplyPackedTextures(const LevelData& level);

    // Uploads a newly CPU-baked lightmap directly to the GPU texture
    bool UploadBakedLightmap(int width, int height, const uint8_t* rgbaPixels);
    [[nodiscard]] const renderer::Texture& GetLightmapTexture() const { return m_lightmapTex; }

    void FixedUpdate(float fixedDt);
    void NotifyTargetHit(uint32_t entityId, physics::HitboxZone zone);

    // Renders directly from LevelData (live-editable in Editor, or loaded from binary in Runtime)
    void SubmitDraws(renderer::ForwardRenderer& renderer,
                     const LevelData& level,
                     const shooting::BallisticsSystem* ballistics = nullptr,
                     bool showEditorMarkers = false,
                     uint32_t selectedEntityId = 0,
                     renderer::MaterialManager* materials = nullptr) const;

    [[nodiscard]] glm::vec3 FindPlayerSpawn(const LevelData& level) const;

private:
    void AddTargetDummy(physics::PhysicsWorld& physics, uint32_t entityId, const glm::vec3& feetPos);

    renderer::Texture m_floorTex;
    renderer::Texture m_wallTex;
    renderer::Texture m_accentTex;
    renderer::Texture m_lightmapTex;
    renderer::Texture m_whiteTex;

    renderer::Mesh m_unitBoxMesh;
    renderer::Mesh m_projectileMesh;
    renderer::Mesh m_impactMesh;

    std::vector<RuntimeTargetPart> m_targetParts;
};

} // namespace fps::scene
