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
    bool isSuppressed = false;

    // Optional weapon-socket-driven muzzle & shell ejection coordinates
    bool hasCustomMuzzle = false;
    glm::vec3 muzzleWorldPos{0.0f};
    glm::vec3 muzzleViewPos{0.10f, -0.09f, -0.52f};
    bool hasCustomShellEject = false;
    glm::vec3 shellEjectWorldPos{0.0f};
    glm::vec3 shellEjectWorldDir{1.0f, 0.5f, 0.0f};
    const char* customFireSoundPath = nullptr;
};

struct WeaponReloadedEvent {
    int ammoInMag = 0;
    int magSize = 0;
    bool started = true; // true = reload started, false = reload finished
    float reloadDuration = 1.8f;
    const char* customStartSoundPath = nullptr;
    const char* customMidSoundPath = nullptr;
    const char* customEndSoundPath = nullptr;
};

struct HitConfirmedEvent {
    uint32_t entityId = 0;
    physics::HitboxZone zone = physics::HitboxZone::None;
    physics::SurfaceType surfaceType = physics::SurfaceType::Generic;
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
    bool isMelee = false;
    glm::vec3 impulseDir{0.0f};
};

struct EntityKilledEvent {
    uint32_t entityId = 0;
    glm::vec3 position{0.0f};
    bool isPlayer = false;
    bool isFriendly = false;
    bool killedByAlly = false;
};

} // namespace fps::core
