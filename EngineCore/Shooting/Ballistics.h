#pragma once

#include "Core/ObjectPool.h"
#include "Physics/PhysicsWorld.h"
#include "Shooting/WeaponConfig.h"

#include <glm/vec3.hpp>
#include <cstdint>

namespace fps::shooting {

class RecoilSpring;

struct HitReport {
    bool valid = false;
    bool hitTarget = false;
    uint32_t entityId = 0;
    physics::HitboxZone zone = physics::HitboxZone::None;
    physics::SurfaceType surfaceType = physics::SurfaceType::Generic;
    float finalDamage = 0.0f;
    float distance = 0.0f;
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

struct Projectile {
    glm::vec3 prevPosition{0.0f};
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float gravity = 9.81f;
    float distanceTraveled = 0.0f;
    BallisticsConfig config{};
};

struct ImpactPoint {
    glm::vec3 position{0.0f};
    bool isHitbox = false;
    bool isHeadshot = false;
    float lifetime = 0.0f;
};

class BallisticsSystem {
public:
    BallisticsSystem();

    void Reset();

    // Fires a single shot (Hitscan resolves immediately; Projectile spawns into the pool)
    HitReport FireShot(const physics::PhysicsWorld& physics,
                       const BallisticsConfig& cfg,
                       const glm::vec3& origin,
                       const glm::vec3& forward,
                       const glm::vec3& right,
                       const glm::vec3& up,
                       float spreadDegrees,
                       RecoilSpring& rng);

    // Advances pooled projectiles and fades impact markers; appends hits into outHits (up to maxOutHits)
    int FixedUpdate(const physics::PhysicsWorld& physics,
                    float fixedDt,
                    HitReport* outHits,
                    int maxOutHits);

    [[nodiscard]] const core::ObjectPool<Projectile>& GetProjectiles() const { return m_projectiles; }
    [[nodiscard]] const core::ObjectPool<ImpactPoint>& GetImpacts() const { return m_impacts; }

private:
    static float ComputeFalloffMultiplier(const BallisticsConfig& cfg, float distance);
    HitReport ResolveHit(const physics::RaycastHit& rayHit, const BallisticsConfig& cfg, float totalDistance);
    void RecordImpact(const HitReport& report);

    core::ObjectPool<Projectile> m_projectiles;
    core::ObjectPool<ImpactPoint> m_impacts;
};

} // namespace fps::shooting
