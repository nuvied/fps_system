#pragma once

#include "Physics/PhysicsWorld.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <vector>

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::shooting {
class BallisticsSystem;
}

namespace fps::scene {

struct StaticBlock {
    renderer::Mesh mesh;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f};
    int textureIndex = 0; // 0 = floor, 1 = wall, 2 = cover/accent
};

struct TargetPart {
    renderer::Mesh mesh;
    glm::mat4 model{1.0f};
    glm::vec4 baseTint{1.0f};
    physics::HitboxZone zone = physics::HitboxZone::Torso;
    uint32_t entityId = 0;
    float hitFlashTimer = 0.0f;
};

class GrayboxScene {
public:
    bool Build(physics::PhysicsWorld& physics);
    void Destroy();

    void FixedUpdate(float fixedDt);
    void NotifyTargetHit(uint32_t entityId, physics::HitboxZone zone);

    void SubmitDraws(renderer::ForwardRenderer& renderer,
                     const shooting::BallisticsSystem* ballistics = nullptr) const;

    [[nodiscard]] glm::vec3 GetPlayerSpawn() const { return {0.0f, 0.05f, 8.0f}; }

private:
    void AddBox(physics::PhysicsWorld& physics,
                const glm::vec3& center,
                const glm::vec3& size,
                int textureIndex,
                const glm::vec4& tint = {1.0f, 1.0f, 1.0f, 1.0f});

    void AddTargetDummy(physics::PhysicsWorld& physics, uint32_t entityId, const glm::vec3& feetPos);

    renderer::Texture m_floorTex;
    renderer::Texture m_wallTex;
    renderer::Texture m_accentTex;
    renderer::Texture m_whiteTex;

    renderer::Mesh m_projectileMesh;
    renderer::Mesh m_impactMesh;

    std::vector<StaticBlock> m_blocks;
    std::vector<TargetPart> m_targetParts;
};

} // namespace fps::scene
