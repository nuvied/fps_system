#pragma once

#include "Physics/PhysicsWorld.h"

#include <glm/vec3.hpp>
#include <cstdint>

namespace fps::core {

enum class WeaponSoundKind : uint8_t {
    Pistol = 0,
    Rifle  = 1,
    Sniper = 2,
    Enemy  = 3
};

struct WeaponFiredEvent {
    WeaponSoundKind soundKind = WeaponSoundKind::Rifle;
    glm::vec3 origin{0.0f};
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
    glm::vec3 hitPoint{0.0f};
    bool hasHitPoint = false;
    bool isPlayer = true;
};

struct WeaponReloadedEvent {
    int ammoInMag = 0;
    int magSize = 0;
    bool started = true; // true = reload started, false = reload finished
};

struct HitConfirmedEvent {
    uint32_t entityId = 0;
    physics::HitboxZone zone = physics::HitboxZone::None;
    float damage = 0.0f;
    glm::vec3 hitPoint{0.0f};
    glm::vec3 hitNormal{0.0f, 1.0f, 0.0f};
    bool isHitbox = false;
    bool isHeadshot = false;
    bool isKill = false;
};

struct EntityDamagedEvent {
    uint32_t entityId = 0;
    float damage = 0.0f;
    float remainingHealth = 0.0f;
    float maxHealth = 100.0f;
    bool isPlayer = false;
    glm::vec3 worldPosition{0.0f};
};

struct EntityKilledEvent {
    uint32_t entityId = 0;
    glm::vec3 position{0.0f};
    bool isPlayer = false;
};

} // namespace fps::core
