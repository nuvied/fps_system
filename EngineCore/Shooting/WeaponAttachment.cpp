#include "Shooting/WeaponAttachment.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>

namespace fps::shooting {

namespace {

AttachmentSlot ParseSlot(const std::string& s) {
    if (s == "muzzle")   return AttachmentSlot::Muzzle;
    if (s == "grip")     return AttachmentSlot::Grip;
    if (s == "magazine") return AttachmentSlot::Magazine;
    return AttachmentSlot::Optic;
}

} // namespace

std::vector<WeaponAttachment> CreateDefaultAttachmentsCatalog() {
    return {
        {
            .id = "red_dot",
            .name = "Reflex Red Dot",
            .slot = AttachmentSlot::Optic,
            .adsFovOffset = -6.0f,
            .adsTimeMult = 0.90f,
            .adsSpreadMult = 0.80f,
            .childSocketName = "Optic_RedDot"
        },
        {
            .id = "acog_2x",
            .name = "Tactical 2x Optic",
            .slot = AttachmentSlot::Optic,
            .adsFovOffset = -14.0f,
            .adsTimeMult = 1.12f,
            .adsSpreadMult = 0.65f,
            .childSocketName = "Optic_2x"
        },
        {
            .id = "compensator",
            .name = "Muzzle Compensator",
            .slot = AttachmentSlot::Muzzle,
            .recoilPitchMult = 0.82f,
            .recoilYawMult = 0.85f,
            .childSocketName = "Muzzle_Comp"
        },
        {
            .id = "suppressor",
            .name = "Tactical Suppressor",
            .slot = AttachmentSlot::Muzzle,
            .damageMult = 0.94f,
            .recoilPitchMult = 0.90f,
            .adsSpreadMult = 0.90f,
            .childSocketName = "Muzzle_Suppressor"
        },
        {
            .id = "vertical_grip",
            .name = "Vertical Foregrip",
            .slot = AttachmentSlot::Grip,
            .adsTimeMult = 0.94f,
            .recoilPitchMult = 0.86f,
            .hipSpreadMult = 0.82f,
            .childSocketName = "Grip_Vertical"
        },
        {
            .id = "extended_mag",
            .name = "Extended Magazine",
            .slot = AttachmentSlot::Magazine,
            .magSizeBonus = 10,
            .reloadTimeMult = 1.12f,
            .childSocketName = "Mag_Extended"
        }
    };
}

bool LoadAttachmentsCatalogJson(const std::string& path, std::vector<WeaponAttachment>& outCatalog) {
    std::ifstream is(path);
    if (!is.is_open()) return false;
    nlohmann::json j;
    try {
        is >> j;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("Attachments JSON parse error (%s): %s", path.c_str(), e.what());
        return false;
    }
    if (!j.contains("attachments") || !j["attachments"].is_array()) return false;

    std::vector<WeaponAttachment> list;
    for (const auto& item : j["attachments"]) {
        if (!item.is_object()) continue;
        WeaponAttachment a{};
        a.id = item.value("id", "");
        if (a.id.empty()) continue;
        a.name = item.value("name", a.id);
        a.slot = ParseSlot(item.value("slot", "optic"));
        a.damageMult = item.value("damage_mult", 1.0f);
        a.adsFovOffset = item.value("ads_fov_offset", 0.0f);
        a.adsTimeMult = item.value("ads_time_mult", 1.0f);
        a.recoilPitchMult = item.value("recoil_pitch_mult", 1.0f);
        a.recoilYawMult = item.value("recoil_yaw_mult", 1.0f);
        a.hipSpreadMult = item.value("hip_spread_mult", 1.0f);
        a.adsSpreadMult = item.value("ads_spread_mult", 1.0f);
        a.magSizeBonus = item.value("mag_size_bonus", 0);
        a.reloadTimeMult = item.value("reload_time_mult", 1.0f);
        a.childSocketName = item.value("child_socket", "");
        list.push_back(std::move(a));
    }
    if (list.empty()) return false;
    outCatalog = std::move(list);
    return true;
}

bool SaveAttachmentsCatalogJson(const std::string& path, const std::vector<WeaponAttachment>& catalog) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& a : catalog) {
        arr.push_back({
            {"id", a.id},
            {"name", a.name},
            {"slot", GetAttachmentSlotName(a.slot)},
            {"damage_mult", a.damageMult},
            {"ads_fov_offset", a.adsFovOffset},
            {"ads_time_mult", a.adsTimeMult},
            {"recoil_pitch_mult", a.recoilPitchMult},
            {"recoil_yaw_mult", a.recoilYawMult},
            {"hip_spread_mult", a.hipSpreadMult},
            {"ads_spread_mult", a.adsSpreadMult},
            {"mag_size_bonus", a.magSizeBonus},
            {"reload_time_mult", a.reloadTimeMult},
            {"child_socket", a.childSocketName}
        });
    }
    nlohmann::json j = {{"attachments", std::move(arr)}};
    std::ofstream os(path);
    if (!os.is_open()) return false;
    os << j.dump(2);
    return true;
}

bool LoadWeaponLoadoutJson(const std::string& path, WeaponLoadout& outLoadout) {
    std::ifstream is(path);
    if (!is.is_open()) return false;
    nlohmann::json j;
    try {
        is >> j;
    } catch (...) {
        return false;
    }
    WeaponLoadout lo{};
    lo.name = j.value("name", "Custom Loadout");
    if (j.contains("weapons") && j["weapons"].is_array()) {
        for (const auto& w : j["weapons"]) {
            if (!w.is_object()) continue;
            LoadoutWeaponEntry e{};
            e.weaponId = w.value("weapon_id", "");
            if (e.weaponId.empty()) continue;
            if (w.contains("attachments") && w["attachments"].is_array()) {
                for (const auto& aid : w["attachments"]) {
                    if (aid.is_string()) e.attachmentIds.push_back(aid.get<std::string>());
                }
            }
            lo.weapons.push_back(std::move(e));
        }
    }
    outLoadout = std::move(lo);
    return !outLoadout.weapons.empty();
}

bool SaveWeaponLoadoutJson(const std::string& path, const WeaponLoadout& loadout) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& w : loadout.weapons) {
        arr.push_back({{"weapon_id", w.weaponId}, {"attachments", w.attachmentIds}});
    }
    nlohmann::json j = {{"name", loadout.name}, {"weapons", std::move(arr)}};
    std::ofstream os(path);
    if (!os.is_open()) return false;
    os << j.dump(2);
    return true;
}

WeaponConfig ApplyAttachmentsToWeapon(const WeaponConfig& base,
                                      const std::vector<WeaponAttachment>& catalog,
                                      const std::vector<std::string>& equippedIds) {
    WeaponConfig out = base;
    for (const std::string& eqId : equippedIds) {
        const auto it = std::find_if(catalog.begin(), catalog.end(),
                                     [&](const WeaponAttachment& a) { return a.id == eqId; });
        if (it == catalog.end()) continue;
        const WeaponAttachment& a = *it;

        out.ballistics.damage = std::max(1.0f, out.ballistics.damage * a.damageMult);
        out.handling.adsFov = std::clamp(out.handling.adsFov + a.adsFovOffset, 20.0f, 85.0f);
        out.handling.adsTimeSec = std::max(0.05f, out.handling.adsTimeSec * a.adsTimeMult);
        out.recoil.pitchKick = std::max(0.05f, out.recoil.pitchKick * a.recoilPitchMult);
        out.recoil.yawKickRange *= a.recoilYawMult;
        out.recoil.hipSpreadDeg = std::max(0.05f, out.recoil.hipSpreadDeg * a.hipSpreadMult);
        out.recoil.adsSpreadDeg = std::max(0.02f, out.recoil.adsSpreadDeg * a.adsSpreadMult);
        out.ammo.magSize = std::max(1, out.ammo.magSize + a.magSizeBonus);
        out.ammo.tacticalReloadSec = std::max(0.25f, out.ammo.tacticalReloadSec * a.reloadTimeMult);
        out.ammo.emptyReloadSec = std::max(0.25f, out.ammo.emptyReloadSec * a.reloadTimeMult);

        if (a.slot == AttachmentSlot::Muzzle) {
            std::string lowerId = a.id;
            std::string lowerName = a.name;
            for (char& c : lowerId) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            for (char& c : lowerName) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            if (lowerId.find("suppress") != std::string::npos || lowerId.find("silenc") != std::string::npos ||
                lowerName.find("suppress") != std::string::npos || lowerName.find("silenc") != std::string::npos) {
                out.isSuppressed = true;
            }
        }

        if (!a.childSocketName.empty()) {
            for (auto& sock : out.viewmodel.childSockets) {
                if (sock.name == a.childSocketName) {
                    sock.visible = true;
                }
            }
        }
    }
    return out;
}

} // namespace fps::shooting
