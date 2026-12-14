#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <string>

namespace fps::shooting {

enum class FireMode {
    Semi,
    Auto
};

enum class BallisticType {
    Hitscan,
    Projectile
};

struct BallisticsConfig {
    BallisticType type = BallisticType::Hitscan;
    float damage = 28.0f;
    float headshotMultiplier = 2.0f;
    float maxRange = 150.0f;
    float falloffStart = 40.0f;
    float falloffMinMultiplier = 0.6f;
    float rpm = 750.0f;
    float projectileSpeed = 120.0f;
    float projectileGravity = 9.81f;
};

struct AmmoConfig {
    int magSize = 30;
    float tacticalReloadSec = 1.8f;
    float emptyReloadSec = 2.3f;
};

struct HandlingConfig {
    float adsTimeSec = 0.22f;
    float adsFov = 55.0f;
    float moveSpeedMultiplier = 0.92f;
    glm::vec3 viewmodelOffset{0.15f, -0.18f, -0.35f};
    float equipTimeSec = 0.24f;
    float unequipTimeSec = 0.18f;
};

struct RecoilConfig {
    float pitchKick = 1.4f;               // degrees per shot
    glm::vec2 yawKickRange{-0.45f, 0.45f}; // degrees min/max
    float recoverySpeed = 12.0f;
    float hipSpreadDeg = 2.5f;
    float adsSpreadDeg = 0.25f;
    float bloomPerShot = 0.35f;
};

struct ViewmodelVisualConfig {
    std::string modelPath;        // Optional custom .fbx / .gltf / .glb viewmodel (empty = procedural graybox)
    std::string materialPath;     // Optional .mat.json PBR material override
    std::string textureDir;       // Optional textures folder override for FBX/glTF
    glm::vec3 adsOffset{0.0f, -0.105f, -0.27f};
    glm::vec3 rotationDeg{0.0f, 180.0f, 0.0f};
    float scale = 1.0f;
    int idleClipIndex = 0;
    int fireClipIndex = -1;       // -1 = procedural kickback only
    int reloadClipIndex = -1;     // -1 = procedural tilt reload
    int equipClipIndex = -1;      // -1 = procedural equip
    float animSpeed = 1.0f;
};

struct WeaponConfig {
    std::string id;
    std::string name;
    FireMode fireMode = FireMode::Auto;
    BallisticsConfig ballistics{};
    AmmoConfig ammo{};
    HandlingConfig handling{};
    RecoilConfig recoil{};
    ViewmodelVisualConfig viewmodel{};
};

bool LoadWeaponConfigFromFile(const std::string& path, WeaponConfig& outConfig);
bool SaveWeaponConfigToFile(const std::string& path, const WeaponConfig& config);

} // namespace fps::shooting
