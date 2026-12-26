#include "Shooting/GrenadeSystem.h"
#include "Core/Log.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/ForwardRenderer.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>

namespace fps::shooting {

GrenadeSystem::GrenadeSystem() : m_pool(16) {}

bool GrenadeSystem::InitializeResources() {
    DestroyResources();
    const uint8_t px[4] = {90, 125, 80, 255};
    m_tex.CreateRGBA8(1, 1, px, false);
    m_mesh = renderer::Mesh::CreateBox({0.14f, 0.18f, 0.14f}, 1.0f);
    return true;
}

void GrenadeSystem::DestroyResources() {
    m_pool.Clear();
    m_mesh.Destroy();
    m_tex.Destroy();
}

void GrenadeSystem::Reset() {
    m_pool.Clear();
    m_grenadeCount = 3;
}

bool GrenadeSystem::ThrowGrenade(const glm::vec3& origin, const glm::vec3& forward) {
    if (m_grenadeCount <= 0) {
        return false;
    }
    Grenade* g = m_pool.Acquire();
    if (!g) {
        return false;
    }
    --m_grenadeCount;
    g->position = origin + forward * 0.45f;
    g->velocity = glm::normalize(forward + glm::vec3{0.0f, 0.24f, 0.0f}) * 15.5f;
    g->fuseTimer = 2.2f;
    g->spin = 0.0f;
    g->isEnemy = false;
    FPS_LOG_INFO("Threw frag grenade (%d remaining)", m_grenadeCount);
    return true;
}

bool GrenadeSystem::ThrowEnemyGrenade(const glm::vec3& origin, const glm::vec3& velocity, float fuseSec) {
    Grenade* g = m_pool.Acquire();
    if (!g) {
        return false;
    }
    g->position = origin;
    g->velocity = velocity;
    g->fuseTimer = std::max(0.8f, fuseSec);
    g->spin = 0.0f;
    g->isEnemy = true;
    FPS_LOG_INFO("[AI] Enemy threw frag grenade!");
    return true;
}

bool GrenadeSystem::FindNearestEnemyGrenade(const glm::vec3& playerPos, float warnRadius, glm::vec3& outPos) const {
    float bestDistSq = warnRadius * warnRadius;
    bool found = false;
    m_pool.ForEachActiveConst([&](const Grenade& g) {
        if (!g.isEnemy) return;
        const glm::vec3 d = g.position - playerPos;
        const float dSq = glm::dot(d, d);
        if (dSq < bestDistSq) {
            bestDistSq = dSq;
            outPos = g.position;
            found = true;
        }
    });
    return found;
}

int GrenadeSystem::GetActiveGrenadePositions(glm::vec3* outPositions, int maxCount) const {
    if (!outPositions || maxCount <= 0) return 0;
    int count = 0;
    m_pool.ForEachActiveConst([&](const Grenade& g) {
        if (count < maxCount) {
            outPositions[count++] = g.position;
        }
    });
    return count;
}

int GrenadeSystem::FixedUpdate(const physics::PhysicsWorld& physics,
                               float fixedDt,
                               GrenadeExplosion* outExplosions,
                               int maxExplosions) {
    int expCount = 0;

    m_pool.ForEachActive([&](Grenade& g) -> bool {
        g.fuseTimer -= fixedDt;
        g.velocity.y -= 18.0f * fixedDt;
        const glm::vec3 step = g.velocity * fixedDt;
        const float stepLen = glm::length(step);

        if (stepLen > 0.0005f) {
            const auto hit = physics.Raycast(g.position, step / stepLen, stepLen + 0.10f, false);
            if (hit.hit) {
                g.position = hit.point + hit.normal * 0.11f;
                const glm::vec3 reflected = glm::reflect(g.velocity, hit.normal);
                g.velocity = reflected * 0.45f;
                if (glm::length(g.velocity) < 0.6f) {
                    g.velocity = {0.0f, 0.0f, 0.0f};
                }
            } else {
                g.position += step;
            }
        }
        g.spin += 7.0f * fixedDt;

        if (g.fuseTimer <= 0.0f) {
            if (outExplosions && expCount < maxExplosions) {
                outExplosions[expCount++] = {g.position, 6.5f, g.isEnemy ? 65.0f : 140.0f, g.isEnemy};
            }
            return false; // release back to pool
        }
        return true;
    });

    return expCount;
}

void GrenadeSystem::SubmitDraws(renderer::ForwardRenderer& renderer) const {
    m_pool.ForEachActiveConst([&](const Grenade& g) {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), g.position);
        m = glm::rotate(m, g.spin, glm::vec3{1.0f, 0.7f, 0.2f});
        const bool blink = (g.fuseTimer < 0.85f || g.isEnemy) && (static_cast<int>(g.fuseTimer * 16.0f) % 2 == 0);
        const glm::vec4 baseCol = g.isEnemy ? glm::vec4{0.95f, 0.35f, 0.22f, 1.0f} : glm::vec4{0.85f, 0.95f, 0.80f, 1.0f};
        renderer.Submit({
            .mesh = &m_mesh,
            .texture = &m_tex,
            .model = m,
            .tint = blink ? glm::vec4{1.0f, 0.18f, 0.10f, 1.0f} : baseCol
        });
    });
}

} // namespace fps::shooting
