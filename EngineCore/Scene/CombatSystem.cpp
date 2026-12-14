#include "Scene/CombatSystem.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Core/Log.h"
#include "Navigation/NavMesh.h"
#include "Renderer/ForwardRenderer.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace fps::scene {

float CombatSystem::NextRandom(float minVal, float maxVal) {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    const float u = static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    return minVal + (maxVal - minVal) * u;
}

bool CombatSystem::InitializeResources() {
    DestroyResources();
    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_whiteTex.CreateRGBA8(1, 1, whitePx, false);
    m_unitBoxMesh = renderer::Mesh::CreateBox({1.0f, 1.0f, 1.0f}, 1.0f);
    m_enemies.reserve(32);
    return true;
}

void CombatSystem::DestroyResources() {
    m_enemies.clear();
    m_unitBoxMesh.Destroy();
    m_whiteTex.Destroy();
}

void CombatSystem::Reset() {
    m_enemies.clear();
    m_coverNodes.clear();
    m_playerHealth = {100.0f, 100.0f, true, 0.0f, 0.0f};
    m_playerDamageFlash = 0.0f;
    m_playerNeedsRespawn = false;
}

void CombatSystem::SpawnFromLevel(physics::PhysicsWorld& physics, const LevelData& level) {
    Reset();

    for (const LevelEntity& e : level.entities) {
        if (e.type == EntityType::CoverNode) {
            m_coverNodes.push_back(e.position);
        }
    }

    int idx = 0;
    for (const LevelEntity& e : level.entities) {
        if (e.type != EntityType::EnemySpawn) {
            continue;
        }

        EnemyAgent agent{};
        agent.entityId = e.id;
        agent.spawnPos = e.position;
        agent.position = e.position;
        agent.patrolOffset = {(idx % 2 == 0) ? 2.4f : -2.4f, 0.0f, 0.0f};
        agent.patrolPhase = static_cast<float>(idx) * 1.4f;
        agent.strafeDir = (idx % 2 == 0) ? 1.0f : -1.0f;
        agent.state = AiState::Patrol;
        agent.fireCooldown = 1.0f + static_cast<float>(idx) * 0.35f;

        struct PartSpec {
            glm::vec3 offset;
            glm::vec3 size;
            physics::HitboxZone zone;
            glm::vec4 tint;
        };
        const PartSpec specs[6] = {
            {{-0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
            {{ 0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
            {{ 0.0f,  1.15f, 0.0f}, {0.50f, 0.62f, 0.26f}, physics::HitboxZone::Torso, {0.26f, 0.56f, 0.82f, 1.0f}},
            {{-0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
            {{ 0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
            {{ 0.0f,  1.62f, 0.0f}, {0.26f, 0.28f, 0.26f}, physics::HitboxZone::Head,  {0.86f, 0.26f, 0.24f, 1.0f}}
        };

        for (size_t i = 0; i < 6; ++i) {
            EnemyHitboxPart& p = agent.parts[i];
            p.localOffset = specs[i].offset;
            p.size = specs[i].size;
            p.zone = specs[i].zone;
            p.baseTint = specs[i].tint;
            p.bodyId = physics.CreateHitboxBox(agent.position + p.localOffset, p.size, agent.entityId, p.zone);
        }

        m_enemies.push_back(agent);
        ++idx;
    }

    physics.OptimizeBroadPhase();
}

void CombatSystem::SyncEnemyHitboxes(physics::PhysicsWorld& physics, const EnemyAgent& enemy) {
    for (const EnemyHitboxPart& p : enemy.parts) {
        physics.MoveBodyPosition(p.bodyId, enemy.position + p.localOffset);
    }
}

void CombatSystem::SetEnemyHitboxesEnabled(physics::PhysicsWorld& physics, const EnemyAgent& enemy, bool enabled) {
    for (const EnemyHitboxPart& p : enemy.parts) {
        physics.SetBodyEnabled(p.bodyId, enabled);
    }
}

bool CombatSystem::ApplyEnemyHit(physics::PhysicsWorld& physics,
                                 core::EventBus& bus,
                                 uint32_t entityId,
                                 physics::HitboxZone zone,
                                 float damage,
                                 const glm::vec3& hitPoint,
                                 const glm::vec3& hitNormal) {
    for (EnemyAgent& enemy : m_enemies) {
        if (enemy.entityId != entityId || !enemy.health.alive) {
            continue;
        }

        for (EnemyHitboxPart& p : enemy.parts) {
            if (p.zone == zone) {
                p.hitFlashTimer = 0.20f;
            }
        }

        enemy.health.health = std::max(0.0f, enemy.health.health - damage);
        enemy.health.timeSinceDamaged = 0.0f;
        enemy.state = AiState::Engage;

        const bool killed = (enemy.health.health <= 0.0f);

        bus.Publish(core::HitConfirmedEvent{
            .entityId = entityId,
            .zone = zone,
            .damage = damage,
            .hitPoint = hitPoint,
            .hitNormal = hitNormal,
            .isHitbox = true,
            .isHeadshot = (zone == physics::HitboxZone::Head),
            .isKill = killed
        });

        bus.Publish(core::EntityDamagedEvent{
            .entityId = entityId,
            .damage = damage,
            .remainingHealth = enemy.health.health,
            .maxHealth = enemy.health.maxHealth,
            .isPlayer = false,
            .worldPosition = hitPoint
        });

        if (killed) {
            enemy.health.alive = false;
            enemy.health.respawnTimer = 4.0f;
            SetEnemyHitboxesEnabled(physics, enemy, false);

            bus.Publish(core::EntityKilledEvent{
                .entityId = entityId,
                .position = enemy.position,
                .isPlayer = false
            });
            FPS_LOG_INFO("[KILL] Target #%u eliminated (%s)! Respawning in 4.0s.",
                         entityId, physics::GetHitboxZoneName(zone));
        }
        return true;
    }
    return false;
}

void CombatSystem::FixedUpdate(physics::PhysicsWorld& physics,
                               core::EventBus& bus,
                               float fixedDt,
                               const glm::vec3& playerEyePos,
                               const nav::NavMesh* navMesh) {
    // Player health regen & damage vignette fade
    m_playerDamageFlash = std::max(0.0f, m_playerDamageFlash - fixedDt * 2.8f);
    m_playerHealth.timeSinceDamaged += fixedDt;
    if (m_playerHealth.alive && m_playerHealth.health < m_playerHealth.maxHealth && m_playerHealth.timeSinceDamaged > 3.5f) {
        m_playerHealth.health = std::min(m_playerHealth.maxHealth, m_playerHealth.health + 18.0f * fixedDt);
    }

    const bool useNav = (navMesh != nullptr && navMesh->IsBuilt());

    for (size_t ei = 0; ei < m_enemies.size(); ++ei) {
        EnemyAgent& enemy = m_enemies[ei];
        for (EnemyHitboxPart& p : enemy.parts) {
            if (p.hitFlashTimer > 0.0f) {
                p.hitFlashTimer = std::max(0.0f, p.hitFlashTimer - fixedDt);
            }
        }

        if (!enemy.health.alive) {
            enemy.health.respawnTimer -= fixedDt;
            if (enemy.health.respawnTimer <= 0.0f) {
                enemy.health.alive = true;
                enemy.health.health = enemy.health.maxHealth;
                enemy.position = enemy.spawnPos;
                enemy.state = AiState::Patrol;
                enemy.pathCount = 0;
                enemy.pathIndex = 0;
                enemy.repathTimer = 0.0f;
                enemy.fireCooldown = 1.2f;
                SyncEnemyHitboxes(physics, enemy);
                SetEnemyHitboxesEnabled(physics, enemy, true);
                FPS_LOG_INFO("[SPAWN] Target #%u respawned.", enemy.entityId);
            }
            continue;
        }

        const glm::vec3 enemyEye = enemy.position + glm::vec3{0.0f, 1.55f, 0.0f};
        const glm::vec3 toPlayer = playerEyePos - enemyEye;
        const float distToPlayer = glm::length(toPlayer);

        bool hasLineOfSight = false;
        if (distToPlayer > 0.5f && distToPlayer < 26.0f) {
            const physics::RaycastHit losHit = physics.Raycast(enemyEye, toPlayer / distToPlayer, distToPlayer - 0.35f, false);
            hasLineOfSight = !losHit.hit;
        }

        // State transitions: Idle / Patrol / Engage / SeekCover
        enemy.stateTimer += fixedDt;
        if (useNav && !m_coverNodes.empty() && enemy.health.GetFraction() < 0.45f) {
            if (enemy.state != AiState::SeekCover) {
                enemy.state = AiState::SeekCover;
                enemy.repathTimer = 0.0f;
            }
        } else if (hasLineOfSight) {
            enemy.state = AiState::Engage;
        } else if (enemy.state == AiState::Engage && enemy.stateTimer > 2.5f) {
            enemy.state = AiState::Patrol;
            enemy.stateTimer = 0.0f;
        } else if (enemy.state == AiState::Idle && enemy.stateTimer > 1.8f) {
            enemy.state = AiState::Patrol;
            enemy.stateTimer = 0.0f;
        }

        // Navigation / Movement
        if (useNav) {
            enemy.repathTimer -= fixedDt;
            const bool needPath = (enemy.pathCount == 0 || enemy.pathIndex >= enemy.pathCount || enemy.repathTimer <= 0.0f);

            if (needPath) {
                glm::vec3 goal = enemy.spawnPos;
                bool hasGoal = false;

                if (enemy.state == AiState::SeekCover && !m_coverNodes.empty()) {
                    float bestDist = 1e9f;
                    for (const glm::vec3& cn : m_coverNodes) {
                        const float d = glm::length(cn - enemy.position);
                        if (d < bestDist) {
                            bestDist = d;
                            goal = cn;
                            hasGoal = true;
                        }
                    }
                    enemy.repathTimer = 2.0f;
                } else if (enemy.state == AiState::Engage) {
                    // Pick a tactical flanking point around current position / player
                    hasGoal = navMesh->FindRandomPointAround(enemy.position, 6.0f, goal);
                    enemy.repathTimer = 2.2f;
                } else {
                    hasGoal = navMesh->FindRandomPointAround(enemy.spawnPos, 8.5f, goal);
                    enemy.repathTimer = 3.5f;
                }

                if (hasGoal) {
                    if (navMesh->FindPath(enemy.position, goal, enemy.pathWaypoints.data(),
                                          static_cast<int>(enemy.pathWaypoints.size()), enemy.pathCount)) {
                        enemy.pathIndex = (enemy.pathCount > 1) ? 1 : 0;
                    }
                }
            }

            if (enemy.pathCount > 0 && enemy.pathIndex < enemy.pathCount) {
                const glm::vec3 target = enemy.pathWaypoints[enemy.pathIndex];
                glm::vec3 diff = target - enemy.position;
                const float dist = glm::length(diff);
                if (dist < 0.35f) {
                    ++enemy.pathIndex;
                } else {
                    const float moveSpeed = (enemy.state == AiState::SeekCover) ? 4.4f : (enemy.state == AiState::Engage ? 3.2f : 2.4f);
                    glm::vec3 dir = diff / dist;

                    // Local pairwise separation so agents don't stack
                    glm::vec3 sep{0.0f};
                    for (size_t oj = 0; oj < m_enemies.size(); ++oj) {
                        if (oj == ei || !m_enemies[oj].health.alive) continue;
                        const glm::vec3 away = enemy.position - m_enemies[oj].position;
                        const float d = glm::length(glm::vec2{away.x, away.z});
                        if (d > 0.001f && d < 1.3f) {
                            sep += glm::vec3{away.x / d, 0.0f, away.z / d} * (1.3f - d);
                        }
                    }
                    dir = glm::normalize(dir + sep * 0.85f);
                    enemy.position += dir * std::min(moveSpeed * fixedDt, dist);
                    SyncEnemyHitboxes(physics, enemy);
                }
            }
        } else {
            // Fallback sinusoidal patrol when no NavMesh is built
            if (enemy.state == AiState::Patrol) {
                enemy.patrolPhase += fixedDt * 1.15f;
                const float offsetFrac = std::sin(enemy.patrolPhase);
                enemy.position = enemy.spawnPos + enemy.patrolOffset * offsetFrac;
                SyncEnemyHitboxes(physics, enemy);
            } else if (enemy.state == AiState::Engage) {
                enemy.patrolPhase += fixedDt * 1.75f;
                const float strafeFrac = std::sin(enemy.patrolPhase);
                enemy.position = enemy.spawnPos + enemy.patrolOffset * (strafeFrac * 0.85f);
                SyncEnemyHitboxes(physics, enemy);
            }
        }

        // Periodic gunfire toward player when engaging with line of sight
        if ((enemy.state == AiState::Engage || enemy.state == AiState::SeekCover) && hasLineOfSight && distToPlayer > 0.5f) {
            enemy.fireCooldown -= fixedDt;
            if (enemy.fireCooldown <= 0.0f) {
                enemy.fireCooldown = NextRandom(1.15f, 1.85f);

                const glm::vec3 baseDir = toPlayer / distToPlayer;
                const glm::vec3 jitter{NextRandom(-0.06f, 0.06f), NextRandom(-0.04f, 0.04f), NextRandom(-0.06f, 0.06f)};
                const glm::vec3 shotDir = glm::normalize(baseDir + jitter);
                const glm::vec3 muzzle = enemy.position + glm::vec3{0.25f, 1.32f, 0.25f};

                const physics::RaycastHit wallHit = physics.Raycast(muzzle, shotDir, distToPlayer, false);
                const bool hitPlayer = !wallHit.hit && (NextRandom(0.0f, 1.0f) < 0.45f);
                const glm::vec3 endPt = wallHit.hit ? wallHit.point : (playerEyePos + jitter * 4.0f);

                bus.Publish(core::WeaponFiredEvent{
                    .soundKind = core::WeaponSoundKind::Enemy,
                    .origin = muzzle,
                    .direction = shotDir,
                    .hitPoint = endPt,
                    .hasHitPoint = true,
                    .isPlayer = false
                });

                if (hitPlayer && m_playerHealth.alive) {
                    const float dmg = 8.0f;
                    m_playerHealth.health = std::max(0.0f, m_playerHealth.health - dmg);
                    m_playerHealth.timeSinceDamaged = 0.0f;
                    m_playerDamageFlash = 1.0f;

                    bus.Publish(core::EntityDamagedEvent{
                        .entityId = 0,
                        .damage = dmg,
                        .remainingHealth = m_playerHealth.health,
                        .maxHealth = m_playerHealth.maxHealth,
                        .isPlayer = true,
                        .worldPosition = playerEyePos
                    });

                    if (m_playerHealth.health <= 0.0f) {
                        m_playerHealth.health = m_playerHealth.maxHealth;
                        m_playerNeedsRespawn = true;
                        bus.Publish(core::EntityKilledEvent{
                            .entityId = 0,
                            .position = playerEyePos,
                            .isPlayer = true
                        });
                        FPS_LOG_INFO("[PLAYER] Defeated! Respawning at player spawn.");
                    }
                }
            }
        }
    }
}

void CombatSystem::SubmitDraws(renderer::ForwardRenderer& renderer) const {
    for (const EnemyAgent& enemy : m_enemies) {
        if (!enemy.health.alive) {
            continue;
        }

        for (const EnemyHitboxPart& p : enemy.parts) {
            const float flash = std::clamp(p.hitFlashTimer / 0.20f, 0.0f, 1.0f);
            const glm::vec4 flashCol = (p.zone == physics::HitboxZone::Head)
                ? glm::vec4{1.0f, 0.95f, 0.25f, 1.0f}
                : glm::vec4{1.0f, 1.0f, 1.0f, 1.0f};

            glm::mat4 model = glm::translate(glm::mat4(1.0f), enemy.position + p.localOffset);
            model = glm::scale(model, p.size);
            renderer.Submit({
                .mesh = &m_unitBoxMesh,
                .texture = &m_whiteTex,
                .model = model,
                .tint = glm::mix(p.baseTint, flashCol, flash)
            });
        }

        // World-space floating health bar above enemy head
        const float hpFrac = std::clamp(enemy.health.GetFraction(), 0.0f, 1.0f);
        const glm::vec3 barPos = enemy.position + glm::vec3{0.0f, 1.98f, 0.0f};
        {
            glm::mat4 bg = glm::translate(glm::mat4(1.0f), barPos);
            bg = glm::scale(bg, {0.64f, 0.07f, 0.04f});
            renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = bg, .tint = {0.10f, 0.11f, 0.14f, 1.0f}});
        }
        if (hpFrac > 0.01f) {
            const float w = 0.60f * hpFrac;
            glm::mat4 fill = glm::translate(glm::mat4(1.0f), barPos + glm::vec3{-(0.60f - w) * 0.5f, 0.0f, 0.025f});
            fill = glm::scale(fill, {w, 0.05f, 0.02f});
            const glm::vec4 col = (enemy.state == AiState::Engage)
                ? glm::vec4{0.95f, 0.24f, 0.20f, 1.0f}
                : glm::vec4{0.95f, 0.72f, 0.20f, 1.0f};
            renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = fill, .tint = col});
        }
    }
}

bool CombatSystem::ConsumePlayerRespawnRequest() {
    const bool req = m_playerNeedsRespawn;
    m_playerNeedsRespawn = false;
    return req;
}

int CombatSystem::ApplyRadialExplosion(physics::PhysicsWorld& physics,
                                       core::EventBus& bus,
                                       const glm::vec3& center,
                                       float radius,
                                       float maxDamage) {
    int hitCount = 0;
    for (EnemyAgent& enemy : m_enemies) {
        if (!enemy.health.alive) continue;
        const glm::vec3 targetCenter = enemy.position + glm::vec3{0.0f, 1.0f, 0.0f};
        const glm::vec3 diff = targetCenter - center;
        const float dist = glm::length(diff);
        if (dist > radius) continue;

        // Occlusion check against static walls
        if (dist > 0.2f) {
            const auto wallHit = physics.Raycast(center + glm::vec3{0.0f, 0.2f, 0.0f}, diff / dist, dist - 0.15f, false);
            if (wallHit.hit) continue;
        }

        const float falloff = 1.0f - (dist / radius) * 0.75f;
        const float dmg = maxDamage * std::clamp(falloff, 0.25f, 1.0f);
        if (ApplyEnemyHit(physics, bus, enemy.entityId, physics::HitboxZone::Torso, dmg, targetCenter, {0.0f, 1.0f, 0.0f})) {
            ++hitCount;
        }
    }
    return hitCount;
}

void CombatSystem::HealPlayer(float amount) {
    if (m_playerHealth.alive && amount > 0.0f) {
        m_playerHealth.health = std::min(m_playerHealth.maxHealth, m_playerHealth.health + amount);
    }
}

} // namespace fps::scene
