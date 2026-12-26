#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <string>
#include <vector>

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
    float adsRecoilMultiplier = 0.55f;    // Recoil kick scale while ADS (0.0 = fully suppressed, 1.0 = full hip recoil)
};

struct WeaponChildSocket {
    std::string name = "Attachment";
    glm::vec3 position{0.0f, 0.0f, 0.0f};
    glm::vec3 rotationDeg{0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f, 1.0f, 1.0f};
    std::string modelPath;
    std::string materialPath;
    bool visible = true;
};

struct ViewmodelVisualConfig {
    static constexpr const char* kDeletedMaterialSlot = "__DELETED__";

    std::string modelPath;        // Optional custom .fbx / .gltf / .glb viewmodel (empty = procedural graybox)
    std::string materialPath;     // Optional whole-model .mat.json PBR material override
    std::string textureDir;       // Optional textures folder override for FBX/glTF
    std::vector<std::string> materialSlotOverrides; // Per-slot .mat.json overrides for multi-material weapons

    // Optional separate FPS hands model (with its own multi-material slot overrides & transform)
    std::string handsModelPath;
    std::string handsTextureDir;
    std::string handsMaterialPath;
    std::vector<std::string> handsMaterialSlotOverrides;
    glm::vec3 handsOffset{0.0f, 0.0f, 0.0f};
    glm::vec3 handsRotationDeg{0.0f, 0.0f, 0.0f};
    float handsScale = 1.0f;

    // Weapon child attach points (in weapon viewmodel root space: +X right, +Y up, -Z forward)
    glm::vec3 bulletSpawnOffset{0.0f, 0.015f, -0.45f};
    glm::vec3 shellEjectOffset{0.04f, 0.02f, -0.05f};
    glm::vec3 shellEjectDir{1.0f, 0.55f, 0.15f};
    glm::vec3 scopeAimOffset{0.0f, 0.06f, -0.08f};
    std::vector<WeaponChildSocket> childSockets;

    glm::vec3 adsOffset{0.0f, -0.105f, -0.27f};
    glm::vec3 runOffset{-0.035f, -0.030f, 0.015f};
    glm::vec3 runRotationDeg{-8.0f, 12.6f, 6.9f};
    glm::vec3 crouchOffset{-0.025f, -0.020f, 0.010f};
    glm::vec3 crouchRotationDeg{0.0f, 0.0f, -6.0f};
    glm::vec3 rotationDeg{0.0f, 180.0f, 0.0f};
    float scale = 1.0f;
    int idleClipIndex = 0;
    int fireClipIndex = -1;       // -1 = procedural kickback only
    int reloadClipIndex = -1;     // -1 = procedural tilt reload
    int chargeClipIndex = -1;     // Optional separate bolt-charge / slide-rack clip played after reload when mag was empty
    int equipClipIndex = -1;      // -1 = procedural equip
    glm::vec2 idleRange{0.0f, 0.0f};   // Optional [start, end] sec sub-range inside idleClipIndex
    glm::vec2 fireRange{0.0f, 0.0f};   // Optional [start, end] sec sub-range inside fireClipIndex
    glm::vec2 reloadRange{0.0f, 0.0f}; // Optional [start, end] sec sub-range inside reloadClipIndex
    glm::vec2 chargeRange{0.0f, 0.0f}; // Optional [start, end] sec sub-range inside chargeClipIndex
    glm::vec2 equipRange{0.0f, 0.0f};  // Optional [start, end] sec sub-range inside equipClipIndex
    float animSpeed = 1.0f;

    [[nodiscard]] bool IsMaterialSlotDeleted(int slotIndex) const {
        return slotIndex >= 0 &&
               slotIndex < static_cast<int>(materialSlotOverrides.size()) &&
               materialSlotOverrides[static_cast<size_t>(slotIndex)] == kDeletedMaterialSlot;
    }
    void SetMaterialSlotDeleted(int slotIndex, bool deleted) {
        if (slotIndex < 0) return;
        if (deleted) {
            if (materialSlotOverrides.size() <= static_cast<size_t>(slotIndex)) {
                materialSlotOverrides.resize(static_cast<size_t>(slotIndex) + 1);
            }
            materialSlotOverrides[static_cast<size_t>(slotIndex)] = kDeletedMaterialSlot;
        } else if (slotIndex < static_cast<int>(materialSlotOverrides.size()) &&
                   materialSlotOverrides[static_cast<size_t>(slotIndex)] == kDeletedMaterialSlot) {
            materialSlotOverrides[static_cast<size_t>(slotIndex)].clear();
        }
    }

    [[nodiscard]] bool IsHandsMaterialSlotDeleted(int slotIndex) const {
        return slotIndex >= 0 &&
               slotIndex < static_cast<int>(handsMaterialSlotOverrides.size()) &&
               handsMaterialSlotOverrides[static_cast<size_t>(slotIndex)] == kDeletedMaterialSlot;
    }
    void SetHandsMaterialSlotDeleted(int slotIndex, bool deleted) {
        if (slotIndex < 0) return;
        if (deleted) {
            if (handsMaterialSlotOverrides.size() <= static_cast<size_t>(slotIndex)) {
                handsMaterialSlotOverrides.resize(static_cast<size_t>(slotIndex) + 1);
            }
            handsMaterialSlotOverrides[static_cast<size_t>(slotIndex)] = kDeletedMaterialSlot;
        } else if (slotIndex < static_cast<int>(handsMaterialSlotOverrides.size()) &&
                   handsMaterialSlotOverrides[static_cast<size_t>(slotIndex)] == kDeletedMaterialSlot) {
            handsMaterialSlotOverrides[static_cast<size_t>(slotIndex)].clear();
        }
    }
};

struct WeaponAudioConfig {
    std::string fireSound;        // Optional per-weapon fire clip (e.g. "Sounds/Ak47-T.wav")
    std::string dryFireSound;     // Optional empty-mag click clip
    std::string equipSound;       // Optional equip/draw clip
    std::string reloadStartSound; // Optional reload start / mag-out clip
    std::string reloadMidSound;   // Optional reload mid / mag-in clip
    std::string reloadEndSound;   // Optional reload end / bolt-charge clip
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
    WeaponAudioConfig audio{};
    bool isSuppressed = false;
};

bool LoadWeaponConfigFromFile(const std::string& path, WeaponConfig& outConfig);
bool SaveWeaponConfigToFile(const std::string& path, const WeaponConfig& config);

} // namespace fps::shooting
