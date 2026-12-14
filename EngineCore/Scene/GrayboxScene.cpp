#include "Scene/GrayboxScene.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/ForwardRenderer.h"
#include "Shooting/Ballistics.h"

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

namespace fps::scene {

bool GrayboxScene::Build(physics::PhysicsWorld& physics) {
    Destroy();

    // Procedural metric graybox textures (1 tile = 1 meter)
    m_floorTex.CreateGrayboxGrid(256, 0x4A525EFF, 0x262B33FF, 0x39404AFF);
    m_wallTex.CreateGrayboxGrid(256, 0x7A828EFF, 0x434952FF, 0x646C78FF);
    m_accentTex.CreateGrayboxGrid(256, 0xD97B29FF, 0x753B0EFF, 0xB8621CFF);

    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_whiteTex.CreateRGBA8(1, 1, whitePx, false);

    m_projectileMesh = renderer::Mesh::CreateBox({0.04f, 0.04f, 0.35f}, 1.0f);
    m_impactMesh = renderer::Mesh::CreateBox({0.07f, 0.07f, 0.07f}, 1.0f);

    m_blocks.reserve(32);
    m_targetParts.reserve(24);

    // Room dimensions: 24m (X) x 6m (Y) x 30m (Z)
    // Floor
    AddBox(physics, {0.0f, -0.5f, -3.0f}, {24.0f, 1.0f, 30.0f}, 0);
    // Ceiling
    AddBox(physics, {0.0f, 6.5f, -3.0f}, {24.0f, 1.0f, 30.0f}, 1, {0.75f, 0.78f, 0.84f, 1.0f});

    // Outer walls
    AddBox(physics, {0.0f, 3.0f, -18.5f}, {25.0f, 6.0f, 1.0f}, 1);
    AddBox(physics, {0.0f, 3.0f,  12.5f}, {25.0f, 6.0f, 1.0f}, 1);
    AddBox(physics, {-12.5f, 3.0f, -3.0f}, {1.0f, 6.0f, 30.0f}, 1);
    AddBox(physics, { 12.5f, 3.0f, -3.0f}, {1.0f, 6.0f, 30.0f}, 1);

    // Central cover blocks & tactical pillars
    AddBox(physics, { 0.0f, 0.65f,  0.0f}, {4.0f, 1.3f, 1.2f}, 2);
    AddBox(physics, {-5.5f, 1.5f,  -2.0f}, {1.6f, 3.0f, 1.6f}, 1, {0.88f, 0.90f, 0.95f, 1.0f});
    AddBox(physics, { 5.5f, 1.5f,  -2.0f}, {1.6f, 3.0f, 1.6f}, 1, {0.88f, 0.90f, 0.95f, 1.0f});

    // Low step-up stairs to verify Jolt capsule stair stepping
    AddBox(physics, {-7.5f, 0.15f,  5.0f}, {3.0f, 0.30f, 1.0f}, 2);
    AddBox(physics, {-7.5f, 0.30f,  4.0f}, {3.0f, 0.60f, 1.0f}, 2);
    AddBox(physics, {-7.5f, 0.45f,  3.0f}, {3.0f, 0.90f, 1.0f}, 2);
    AddBox(physics, {-7.5f, 0.60f,  1.0f}, {3.0f, 1.20f, 3.0f}, 0, {0.85f, 0.88f, 0.92f, 1.0f});

    // Firing range pedestals
    AddBox(physics, {-4.5f, 0.25f, -6.5f},  {1.6f, 0.5f, 1.6f}, 2);
    AddBox(physics, { 0.0f, 0.25f, -11.5f}, {1.6f, 0.5f, 1.6f}, 2);
    AddBox(physics, { 4.5f, 0.25f, -15.5f}, {1.6f, 0.5f, 1.6f}, 2);

    // 3 Humanoid firing-range targets (Head 2.0x, Torso 1.0x, Limbs 0.75x) at close, mid, far ranges
    AddTargetDummy(physics, 1, {-4.5f, 0.5f, -6.5f});
    AddTargetDummy(physics, 2, { 0.0f, 0.5f, -11.5f});
    AddTargetDummy(physics, 3, { 4.5f, 0.5f, -15.5f});

    physics.OptimizeBroadPhase();
    return true;
}

void GrayboxScene::Destroy() {
    m_blocks.clear();
    m_targetParts.clear();
    m_projectileMesh.Destroy();
    m_impactMesh.Destroy();
    m_floorTex.Destroy();
    m_wallTex.Destroy();
    m_accentTex.Destroy();
    m_whiteTex.Destroy();
}

void GrayboxScene::FixedUpdate(float fixedDt) {
    for (TargetPart& part : m_targetParts) {
        if (part.hitFlashTimer > 0.0f) {
            part.hitFlashTimer = std::max(0.0f, part.hitFlashTimer - fixedDt);
        }
    }
}

void GrayboxScene::NotifyTargetHit(uint32_t entityId, physics::HitboxZone zone) {
    for (TargetPart& part : m_targetParts) {
        if (part.entityId == entityId && part.zone == zone) {
            part.hitFlashTimer = 0.22f;
        }
    }
}

void GrayboxScene::SubmitDraws(renderer::ForwardRenderer& renderer,
                               const shooting::BallisticsSystem* ballistics) const {
    for (const StaticBlock& block : m_blocks) {
        const renderer::Texture* tex = &m_floorTex;
        if (block.textureIndex == 1) {
            tex = &m_wallTex;
        } else if (block.textureIndex == 2) {
            tex = &m_accentTex;
        }

        renderer.Submit({
            .mesh = &block.mesh,
            .texture = tex,
            .model = block.model,
            .tint = block.tint
        });
    }

    for (const TargetPart& part : m_targetParts) {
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

void GrayboxScene::AddBox(physics::PhysicsWorld& physics,
                          const glm::vec3& center,
                          const glm::vec3& size,
                          int textureIndex,
                          const glm::vec4& tint) {
    physics.CreateStaticBox(center, size);

    StaticBlock block;
    block.mesh = renderer::Mesh::CreateBox(size, 1.0f);
    block.model = glm::translate(glm::mat4(1.0f), center);
    block.tint = tint;
    block.textureIndex = textureIndex;
    m_blocks.push_back(std::move(block));
}

void GrayboxScene::AddTargetDummy(physics::PhysicsWorld& physics, uint32_t entityId, const glm::vec3& feetPos) {
    auto addPart = [&](const glm::vec3& offset, const glm::vec3& size, physics::HitboxZone zone, const glm::vec4& color) {
        const glm::vec3 center = feetPos + offset;
        physics.CreateHitboxBox(center, size, entityId, zone);

        TargetPart part;
        part.mesh = renderer::Mesh::CreateBox(size, 1.0f);
        part.model = glm::translate(glm::mat4(1.0f), center);
        part.baseTint = color;
        part.zone = zone;
        part.entityId = entityId;
        m_targetParts.push_back(std::move(part));
    };

    // Legs (Limb 0.75x)
    addPart({-0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    addPart({ 0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    // Torso (Torso 1.0x)
    addPart({ 0.0f,  1.15f, 0.0f}, {0.50f, 0.62f, 0.26f}, physics::HitboxZone::Torso, {0.26f, 0.56f, 0.82f, 1.0f});
    // Arms (Limb 0.75x)
    addPart({-0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    addPart({ 0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f});
    // Head (Head 2.0x)
    addPart({ 0.0f,  1.62f, 0.0f}, {0.26f, 0.28f, 0.26f}, physics::HitboxZone::Head,  {0.86f, 0.26f, 0.24f, 1.0f});
}

} // namespace fps::scene
