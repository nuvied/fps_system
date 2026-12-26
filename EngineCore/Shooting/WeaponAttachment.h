#pragma once

#include "Shooting/WeaponConfig.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace fps::shooting {

enum class AttachmentSlot : uint8_t {
    Optic    = 0,
    Muzzle   = 1,
    Grip     = 2,
    Magazine = 3,
    Count
};

inline const char* GetAttachmentSlotName(AttachmentSlot slot) {
    switch (slot) {
        case AttachmentSlot::Optic:    return "optic";
        case AttachmentSlot::Muzzle:   return "muzzle";
        case AttachmentSlot::Grip:     return "grip";
        case AttachmentSlot::Magazine: return "magazine";
        default:                       return "optic";
    }
}

struct WeaponAttachment {
    std::string id;
    std::string name;
    AttachmentSlot slot = AttachmentSlot::Optic;

    // Additive / multiplicative stat modifiers
    float damageMult = 1.0f;
    float adsFovOffset = 0.0f;
    float adsTimeMult = 1.0f;
    float recoilPitchMult = 1.0f;
    float recoilYawMult = 1.0f;
    float hipSpreadMult = 1.0f;
    float adsSpreadMult = 1.0f;
    int magSizeBonus = 0;
    float reloadTimeMult = 1.0f;

    // Optional visual socket name in ViewmodelVisualConfig::childSockets to enable
    std::string childSocketName;
};

struct LoadoutWeaponEntry {
    std::string weaponId;
    std::vector<std::string> attachmentIds;
};

struct WeaponLoadout {
    std::string name = "Default Assault";
    std::vector<LoadoutWeaponEntry> weapons;
};

// Built-in default attachment catalog (used if attachments.json is absent)
std::vector<WeaponAttachment> CreateDefaultAttachmentsCatalog();

bool LoadAttachmentsCatalogJson(const std::string& path, std::vector<WeaponAttachment>& outCatalog);
bool SaveAttachmentsCatalogJson(const std::string& path, const std::vector<WeaponAttachment>& catalog);

bool LoadWeaponLoadoutJson(const std::string& path, WeaponLoadout& outLoadout);
bool SaveWeaponLoadoutJson(const std::string& path, const WeaponLoadout& loadout);

// Produces a modified copy of `base` with all matching attachments applied (non-mutating)
WeaponConfig ApplyAttachmentsToWeapon(const WeaponConfig& base,
                                      const std::vector<WeaponAttachment>& catalog,
                                      const std::vector<std::string>& equippedIds);

} // namespace fps::shooting
