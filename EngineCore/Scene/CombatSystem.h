#pragma once

#include "Physics/PhysicsWorld.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"
#include "Scene/LevelData.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <array>
#include <cstdint>
#include <vector>

namespace fps::core {
class EventBus;
}

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::nav {
class NavMesh;
}

namespace fps::scene {

struct HealthComponent {
    float health = 100.0f;
    float maxHealth = 100.0f;
    bool alive = true;
    float timeSinceDamaged = 0.0f;
    float respawnTimer = 0.0f;

    [[nodiscard]] float GetFraction() const {
        return (maxHealth > 0.0f) ? (health / maxHealth) : 0.0f;
    }
};

enum class AiState : uint8_t {
    Idle      = 0,
    Patrol    = 1,
    Engage    = 2,
    SeekCover = 3
};

struct EnemyHitboxPart {
    uint32_t bodyId = 0;
    glm::vec3 localOffset{0.0f};
    glm::vec3 size{0.2f};
    glm::vec4 baseTint{1.0f};
    physics::HitboxZone zone = physics::HitboxZone::Torso;
    float hitFlashTimer = 0.0f;
};

struct EnemyAgent {
    uint32_t entityId = 0;
    glm::vec3 spawnPos{0.0f};
    glm::vec3 position{0.0f};
    glm::vec3 patrolOffset{2.2f, 0.0f, 0.0f};
    float patrolPhase = 0.0f;
    float strafeDir = 1.0f;
    float yaw = 0.0f;

    HealthComponent health{100.0f, 100.0f, true, 0.0f, 0.0f};
    AiState state = AiState::Patrol;
    float fireCooldown = 1.2f;
    float stateTimer = 0.0f;

    // Fixed-capacity NavMesh path corridor (zero combat allocations)
    std::array<glm::vec3, 16> pathWaypoints{};
    int pathCount = 0;
    int pathIndex = 0;
    float repathTimer = 0.0f;

    std::array<EnemyHitboxPart, 6> parts{};
};

class CombatSystem {
public:
    bool InitializeResources();
    void DestroyResources();

    void SpawnFromLevel(physics::PhysicsWorld& physics, const LevelData& level);
    void Reset();

    // Applies damage to an enemy entity; publishes HitConfirmed / EntityDamaged / EntityKilled
    bool ApplyEnemyHit(physics::PhysicsWorld& physics,
                       core::EventBus& bus,
                       uint32_t entityId,
                       physics::HitboxZone zone,
                       float damage,
                       const glm::vec3& hitPoint,
                       const glm::vec3& hitNormal);

    // Advances AI state machine (Idle / Patrol / Engage / SeekCover), NavMesh steering, moving hitboxes, enemy gunfire, and player regen
    void FixedUpdate(physics::PhysicsWorld& physics,
                     core::EventBus& bus,
                     float fixedDt,
                     const glm::vec3& playerEyePos,
                     const nav::NavMesh* navMesh = nullptr);

    void SubmitDraws(renderer::ForwardRenderer& renderer) const;

    // Applies wall-occluded radial splash damage (e.g., frag grenade detonation)
    int ApplyRadialExplosion(physics::PhysicsWorld& physics,
                             core::EventBus& bus,
                             const glm::vec3& center,
                             float radius,
                             float maxDamage);

    void HealPlayer(float amount);

    [[nodiscard]] const HealthComponent& GetPlayerHealth() const { return m_playerHealth; }
    [[nodiscard]] float GetPlayerDamageFlash() const { return m_playerDamageFlash; }
    [[nodiscard]] bool ConsumePlayerRespawnRequest();

private:
    void SyncEnemyHitboxes(physics::PhysicsWorld& physics, const EnemyAgent& enemy);
    void SetEnemyHitboxesEnabled(physics::PhysicsWorld& physics, const EnemyAgent& enemy, bool enabled);
    float NextRandom(float minVal, float maxVal);

    renderer::Texture m_whiteTex;
    renderer::Mesh m_unitBoxMesh;

    std::vector<EnemyAgent> m_enemies;
    std::vector<glm::vec3> m_coverNodes;
    HealthComponent m_playerHealth{100.0f, 100.0f, true, 0.0f, 0.0f};
    float m_playerDamageFlash = 0.0f;
    bool m_playerNeedsRespawn = false;
    uint32_t m_rngState = 0x517CC1B7u;
};

} // namespace fps::scene
