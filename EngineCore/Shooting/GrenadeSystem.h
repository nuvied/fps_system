#pragma once

#include "Core/ObjectPool.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"

#include <glm/vec3.hpp>
#include <array>

namespace fps::physics {
class PhysicsWorld;
}

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::shooting {

struct Grenade {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float fuseTimer = 2.2f;
    float spin = 0.0f;
    bool isEnemy = false;
};

struct GrenadeExplosion {
    glm::vec3 position{0.0f};
    float radius = 6.5f;
    float maxDamage = 140.0f;
    bool isEnemy = false;
};

class GrenadeSystem {
public:
    GrenadeSystem();

    bool InitializeResources();
    void DestroyResources();
    void Reset();

    bool ThrowGrenade(const glm::vec3& origin, const glm::vec3& forward);
    bool ThrowEnemyGrenade(const glm::vec3& origin, const glm::vec3& velocity, float fuseSec = 2.4f);

    // Returns true if an active enemy grenade is within `warnRadius` of `playerPos` (outputs closest grenade world pos)
    [[nodiscard]] bool FindNearestEnemyGrenade(const glm::vec3& playerPos, float warnRadius, glm::vec3& outPos) const;

    // Copies world positions of all active grenades into `outPositions` (for AI grenade evasion)
    int GetActiveGrenadePositions(glm::vec3* outPositions, int maxCount) const;

    // Advances pooled grenades with gravity & Jolt bounces; returns count of detonations this step
    int FixedUpdate(const physics::PhysicsWorld& physics,
                    float fixedDt,
                    GrenadeExplosion* outExplosions,
                    int maxExplosions);

    void SubmitDraws(renderer::ForwardRenderer& renderer) const;

    [[nodiscard]] int GetGrenadeCount() const { return m_grenadeCount; }
    [[nodiscard]] size_t GetActivePoolCount() const { return m_pool.GetActiveCount(); }
    [[nodiscard]] size_t GetPoolCapacity() const { return m_pool.GetCapacity(); }
    void AddGrenades(int delta) { m_grenadeCount = std::min(m_grenadeCount + delta, 5); }
    void ResetInventory() { m_grenadeCount = 3; }

private:
    core::ObjectPool<Grenade> m_pool;
    renderer::Mesh m_mesh;
    renderer::Texture m_tex;
    int m_grenadeCount = 3;
};

} // namespace fps::shooting
