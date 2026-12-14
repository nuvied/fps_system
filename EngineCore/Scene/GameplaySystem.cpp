#include "Scene/GameplaySystem.h"
#include "Core/Log.h"
#include "Renderer/ForwardRenderer.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace fps::scene {

bool GameplaySystem::InitializeResources() {
    DestroyResources();
    m_crateTex.CreateGrayboxGrid(64, 0xE5C130FF, 0x6A550EFF, 0xB8981EFF);
    m_crateMesh = renderer::Mesh::CreateBox({0.65f, 0.45f, 0.65f}, 1.0f);
    return true;
}

void GameplaySystem::DestroyResources() {
    Reset();
    m_crateMesh.Destroy();
    m_crateTex.Destroy();
}

void GameplaySystem::Reset() {
    m_pickups.clear();
    m_triggers.clear();
}

void GameplaySystem::BuildFromLevel(const LevelData& level) {
    Reset();
    for (const LevelEntity& e : level.entities) {
        if (e.type == EntityType::AmmoPickup) {
            PickupNode p;
            p.entityId = e.id;
            p.position = e.position;
            p.available = true;
            m_pickups.push_back(p);
        } else if (e.type == EntityType::TriggerVolume) {
            TriggerZone tz;
            tz.entityId = e.id;
            tz.name = e.name;
            tz.targetSceneName = e.targetSceneName;
            tz.center = e.position;
            tz.halfExtents = glm::max(e.scale * 0.5f, glm::vec3{0.25f});
            m_triggers.push_back(std::move(tz));
        }
    }
}

GameplayStepEvents GameplaySystem::FixedUpdate(float fixedDt, const glm::vec3& playerPos) {
    GameplayStepEvents ev{};

    for (PickupNode& p : m_pickups) {
        p.animPhase += fixedDt * 2.2f;
        if (!p.available) {
            p.respawnTimer -= fixedDt;
            if (p.respawnTimer <= 0.0f) {
                p.available = true;
                FPS_LOG_INFO("[PICKUP] Supply crate #%u respawned.", p.entityId);
            }
            continue;
        }

        const float dist = glm::length(playerPos - p.position);
        if (dist < 1.65f) {
            p.available = false;
            p.respawnTimer = 12.0f;
            ev.pickedUpSupply = true;
            FPS_LOG_INFO("[PICKUP] Collected supply crate #%u (+Ammo, +1 Grenade, +35 HP)", p.entityId);
        }
    }

    for (TriggerZone& tz : m_triggers) {
        const glm::vec3 d = glm::abs(playerPos - tz.center);
        const bool inside = (d.x <= tz.halfExtents.x && d.y <= tz.halfExtents.y + 1.0f && d.z <= tz.halfExtents.z);
        if (inside && !tz.playerInside) {
            tz.triggeredOnce = true;
            ev.enteredTrigger = true;
            ev.triggeredName = tz.name.c_str();
            ev.targetSceneName = tz.targetSceneName.empty() ? nullptr : tz.targetSceneName.c_str();
            FPS_LOG_INFO("[TRIGGER] Entered zone '%s'", tz.name.c_str());
        }
        tz.playerInside = inside;
    }

    return ev;
}

void GameplaySystem::SubmitDraws(renderer::ForwardRenderer& renderer) const {
    for (const PickupNode& p : m_pickups) {
        if (!p.available) continue;
        const float bob = std::sin(p.animPhase) * 0.09f;
        glm::mat4 m = glm::translate(glm::mat4(1.0f), p.position + glm::vec3{0.0f, 0.25f + bob, 0.0f});
        m = glm::rotate(m, p.animPhase * 0.7f, glm::vec3{0.0f, 1.0f, 0.0f});
        renderer.Submit({
            .mesh = &m_crateMesh,
            .texture = &m_crateTex,
            .model = m,
            .tint = {1.0f, 0.92f, 0.35f, 1.0f}
        });
    }
}

} // namespace fps::scene
