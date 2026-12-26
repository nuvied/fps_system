#include "Shooting/Ballistics.h"
#include "Shooting/RecoilSpring.h"

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cmath>

namespace fps::shooting {

BallisticsSystem::BallisticsSystem()
    : m_projectiles(64)
    , m_impacts(32) {}

void BallisticsSystem::Reset() {
    m_projectiles.Clear();
    m_impacts.Clear();
}

float BallisticsSystem::ComputeFalloffMultiplier(const BallisticsConfig& cfg, float distance) {
    if (distance <= cfg.falloffStart || cfg.maxRange <= cfg.falloffStart) {
        return 1.0f;
    }
    const float t = std::clamp((distance - cfg.falloffStart) / (cfg.maxRange - cfg.falloffStart), 0.0f, 1.0f);
    return 1.0f + (cfg.falloffMinMultiplier - 1.0f) * t;
}

HitReport BallisticsSystem::ResolveHit(const physics::RaycastHit& rayHit, const BallisticsConfig& cfg, float totalDistance) {
    HitReport report{};
    if (!rayHit.hit) {
        return report;
    }

    report.valid = true;
    report.hitTarget = rayHit.isHitbox;
    report.entityId = rayHit.entityId;
    report.zone = rayHit.zone;
    report.surfaceType = rayHit.surfaceType;
    report.distance = totalDistance;
    report.point = rayHit.point;
    report.normal = rayHit.normal;

    if (rayHit.isHitbox) {
        float zoneMult = rayHit.damageMultiplier;
        if (rayHit.zone == physics::HitboxZone::Head) {
            zoneMult = cfg.headshotMultiplier;
        }
        report.finalDamage = cfg.damage * zoneMult * ComputeFalloffMultiplier(cfg, totalDistance);
    }

    RecordImpact(report);
    return report;
}

void BallisticsSystem::RecordImpact(const HitReport& report) {
    ImpactPoint* marker = m_impacts.Acquire();
    if (!marker) {
        return;
    }
    marker->position = report.point + report.normal * 0.02f;
    marker->isHitbox = report.hitTarget;
    marker->isHeadshot = (report.zone == physics::HitboxZone::Head);
    marker->lifetime = 4.0f;
}

HitReport BallisticsSystem::FireShot(const physics::PhysicsWorld& physics,
                                     const BallisticsConfig& cfg,
                                     const glm::vec3& origin,
                                     const glm::vec3& forward,
                                     const glm::vec3& right,
                                     const glm::vec3& up,
                                     float spreadDegrees,
                                     RecoilSpring& rng) {
    // Apply uniform disk spread cone
    const float spreadRad = glm::radians(spreadDegrees);
    const float angle = rng.NextRandomFloat(0.0f, 6.2831853f);
    const float radius = std::sqrt(rng.NextRandomFloat(0.0f, 1.0f)) * std::tan(spreadRad);

    const glm::vec3 shotDir = glm::normalize(forward + right * (std::cos(angle) * radius) + up * (std::sin(angle) * radius));

    if (cfg.type == BallisticType::Hitscan) {
        const physics::RaycastHit rayHit = physics.Raycast(origin, shotDir, cfg.maxRange, true);
        return ResolveHit(rayHit, cfg, rayHit.distance);
    }

    // Pooled projectile
    if (Projectile* proj = m_projectiles.Acquire()) {
        proj->prevPosition = origin;
        proj->position = origin;
        proj->velocity = shotDir * cfg.projectileSpeed;
        proj->gravity = cfg.projectileGravity;
        proj->distanceTraveled = 0.0f;
        proj->config = cfg;
    }
    return HitReport{};
}

int BallisticsSystem::FixedUpdate(const physics::PhysicsWorld& physics,
                                  float fixedDt,
                                  HitReport* outHits,
                                  int maxOutHits) {
    int hitCount = 0;

    m_projectiles.ForEachActive([&](Projectile& p) -> bool {
        p.prevPosition = p.position;
        p.velocity.y -= p.gravity * fixedDt;
        const glm::vec3 step = p.velocity * fixedDt;
        const float stepLen = glm::length(step);

        if (stepLen > 0.0001f) {
            const physics::RaycastHit rayHit = physics.Raycast(p.prevPosition, step / stepLen, stepLen, true);
            if (rayHit.hit) {
                const HitReport report = ResolveHit(rayHit, p.config, p.distanceTraveled + rayHit.distance);
                if (outHits && hitCount < maxOutHits) {
                    outHits[hitCount++] = report;
                }
                return false; // release projectile back to pool
            }
        }

        p.position += step;
        p.distanceTraveled += stepLen;
        return p.distanceTraveled < p.config.maxRange;
    });

    m_impacts.ForEachActive([fixedDt](ImpactPoint& imp) -> bool {
        imp.lifetime -= fixedDt;
        return imp.lifetime > 0.0f;
    });

    return hitCount;
}

} // namespace fps::shooting
