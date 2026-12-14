#include "Shooting/WeaponConfig.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <fstream>

namespace fps::shooting {

bool LoadWeaponConfigFromFile(const std::string& path, WeaponConfig& outConfig) {
    std::ifstream file(path);
    if (!file.is_open()) {
        FPS_LOG_ERROR("Failed to open weapon config: %s", path.c_str());
        return false;
    }

    nlohmann::json j;
    try {
        file >> j;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("JSON parse error in %s: %s", path.c_str(), e.what());
        return false;
    }

    WeaponConfig cfg{};
    cfg.id = j.value("id", "unknown_weapon");
    cfg.name = j.value("name", cfg.id);

    const std::string modeStr = j.value("fire_mode", "auto");
    cfg.fireMode = (modeStr == "semi") ? FireMode::Semi : FireMode::Auto;

    if (j.contains("ballistics") && j["ballistics"].is_object()) {
        const auto& b = j["ballistics"];
        const std::string typeStr = b.value("type", "hitscan");
        cfg.ballistics.type = (typeStr == "projectile") ? BallisticType::Projectile : BallisticType::Hitscan;
        cfg.ballistics.damage = b.value("damage", cfg.ballistics.damage);
        cfg.ballistics.headshotMultiplier = b.value("headshot_multiplier", cfg.ballistics.headshotMultiplier);
        cfg.ballistics.maxRange = b.value("max_range", cfg.ballistics.maxRange);
        cfg.ballistics.falloffStart = b.value("falloff_start", cfg.ballistics.falloffStart);
        cfg.ballistics.falloffMinMultiplier = b.value("falloff_min_multiplier", cfg.ballistics.falloffMinMultiplier);
        cfg.ballistics.rpm = b.value("rpm", cfg.ballistics.rpm);
        cfg.ballistics.projectileSpeed = b.value("projectile_speed", cfg.ballistics.projectileSpeed);
        cfg.ballistics.projectileGravity = b.value("projectile_gravity", cfg.ballistics.projectileGravity);
    }

    if (j.contains("ammo") && j["ammo"].is_object()) {
        const auto& a = j["ammo"];
        cfg.ammo.magSize = a.value("mag_size", cfg.ammo.magSize);
        cfg.ammo.tacticalReloadSec = a.value("tactical_reload_sec", cfg.ammo.tacticalReloadSec);
        cfg.ammo.emptyReloadSec = a.value("empty_reload_sec", cfg.ammo.emptyReloadSec);
    }

    if (j.contains("handling") && j["handling"].is_object()) {
        const auto& h = j["handling"];
        cfg.handling.adsTimeSec = h.value("ads_time_sec", cfg.handling.adsTimeSec);
        cfg.handling.adsFov = h.value("ads_fov", cfg.handling.adsFov);
        cfg.handling.moveSpeedMultiplier = h.value("move_speed_multiplier", cfg.handling.moveSpeedMultiplier);
        if (h.contains("viewmodel_offset") && h["viewmodel_offset"].is_array() && h["viewmodel_offset"].size() == 3) {
            cfg.handling.viewmodelOffset = {
                h["viewmodel_offset"][0].get<float>(),
                h["viewmodel_offset"][1].get<float>(),
                h["viewmodel_offset"][2].get<float>()
            };
        }
        cfg.handling.equipTimeSec = h.value("equip_time_sec", cfg.handling.equipTimeSec);
        cfg.handling.unequipTimeSec = h.value("unequip_time_sec", cfg.handling.unequipTimeSec);
    }

    if (j.contains("recoil") && j["recoil"].is_object()) {
        const auto& r = j["recoil"];
        cfg.recoil.pitchKick = r.value("pitch_kick", cfg.recoil.pitchKick);
        if (r.contains("yaw_kick_range") && r["yaw_kick_range"].is_array() && r["yaw_kick_range"].size() == 2) {
            cfg.recoil.yawKickRange = {
                r["yaw_kick_range"][0].get<float>(),
                r["yaw_kick_range"][1].get<float>()
            };
        }
        cfg.recoil.recoverySpeed = r.value("recovery_speed", cfg.recoil.recoverySpeed);
        cfg.recoil.hipSpreadDeg = r.value("hip_spread_deg", cfg.recoil.hipSpreadDeg);
        cfg.recoil.adsSpreadDeg = r.value("ads_spread_deg", cfg.recoil.adsSpreadDeg);
        cfg.recoil.bloomPerShot = r.value("bloom_per_shot", cfg.recoil.bloomPerShot);
    }

    if (j.contains("viewmodel") && j["viewmodel"].is_object()) {
        const auto& vm = j["viewmodel"];
        cfg.viewmodel.modelPath = vm.value("model_path", "");
        cfg.viewmodel.materialPath = vm.value("material_path", "");
        cfg.viewmodel.textureDir = vm.value("texture_dir", "");
        if (vm.contains("ads_offset") && vm["ads_offset"].is_array() && vm["ads_offset"].size() == 3) {
            cfg.viewmodel.adsOffset = {vm["ads_offset"][0].get<float>(), vm["ads_offset"][1].get<float>(), vm["ads_offset"][2].get<float>()};
        } else {
            cfg.viewmodel.adsOffset = {0.0f, -0.105f, cfg.handling.viewmodelOffset.z + 0.08f};
        }
        if (vm.contains("rotation_deg") && vm["rotation_deg"].is_array() && vm["rotation_deg"].size() == 3) {
            cfg.viewmodel.rotationDeg = {vm["rotation_deg"][0].get<float>(), vm["rotation_deg"][1].get<float>(), vm["rotation_deg"][2].get<float>()};
        }
        cfg.viewmodel.scale = vm.value("scale", cfg.viewmodel.scale);
        cfg.viewmodel.idleClipIndex = vm.value("idle_clip", cfg.viewmodel.idleClipIndex);
        cfg.viewmodel.fireClipIndex = vm.value("fire_clip", cfg.viewmodel.fireClipIndex);
        cfg.viewmodel.reloadClipIndex = vm.value("reload_clip", cfg.viewmodel.reloadClipIndex);
        cfg.viewmodel.equipClipIndex = vm.value("equip_clip", cfg.viewmodel.equipClipIndex);
        cfg.viewmodel.animSpeed = vm.value("anim_speed", cfg.viewmodel.animSpeed);
    } else {
        cfg.viewmodel.adsOffset = {0.0f, -0.105f, cfg.handling.viewmodelOffset.z + 0.08f};
    }

    outConfig = std::move(cfg);
    FPS_LOG_INFO("Loaded weapon config: %s (%s)", outConfig.name.c_str(), outConfig.id.c_str());
    return true;
}

bool SaveWeaponConfigToFile(const std::string& path, const WeaponConfig& config) {
    nlohmann::json j;
    j["id"] = config.id;
    j["name"] = config.name;
    j["fire_mode"] = (config.fireMode == FireMode::Semi) ? "semi" : "auto";

    j["ballistics"] = {
        {"type", (config.ballistics.type == BallisticType::Projectile) ? "projectile" : "hitscan"},
        {"damage", config.ballistics.damage},
        {"headshot_multiplier", config.ballistics.headshotMultiplier},
        {"max_range", config.ballistics.maxRange},
        {"falloff_start", config.ballistics.falloffStart},
        {"falloff_min_multiplier", config.ballistics.falloffMinMultiplier},
        {"rpm", config.ballistics.rpm}
    };
    if (config.ballistics.type == BallisticType::Projectile) {
        j["ballistics"]["projectile_speed"] = config.ballistics.projectileSpeed;
        j["ballistics"]["projectile_gravity"] = config.ballistics.projectileGravity;
    }

    j["ammo"] = {
        {"mag_size", config.ammo.magSize},
        {"tactical_reload_sec", config.ammo.tacticalReloadSec},
        {"empty_reload_sec", config.ammo.emptyReloadSec}
    };

    j["handling"] = {
        {"ads_time_sec", config.handling.adsTimeSec},
        {"ads_fov", config.handling.adsFov},
        {"move_speed_multiplier", config.handling.moveSpeedMultiplier},
        {"viewmodel_offset", {config.handling.viewmodelOffset.x, config.handling.viewmodelOffset.y, config.handling.viewmodelOffset.z}}
    };

    j["recoil"] = {
        {"pitch_kick", config.recoil.pitchKick},
        {"yaw_kick_range", {config.recoil.yawKickRange.x, config.recoil.yawKickRange.y}},
        {"recovery_speed", config.recoil.recoverySpeed},
        {"hip_spread_deg", config.recoil.hipSpreadDeg},
        {"ads_spread_deg", config.recoil.adsSpreadDeg},
        {"bloom_per_shot", config.recoil.bloomPerShot}
    };

    j["viewmodel"] = {
        {"model_path", config.viewmodel.modelPath},
        {"material_path", config.viewmodel.materialPath},
        {"texture_dir", config.viewmodel.textureDir},
        {"ads_offset", {config.viewmodel.adsOffset.x, config.viewmodel.adsOffset.y, config.viewmodel.adsOffset.z}},
        {"rotation_deg", {config.viewmodel.rotationDeg.x, config.viewmodel.rotationDeg.y, config.viewmodel.rotationDeg.z}},
        {"scale", config.viewmodel.scale},
        {"idle_clip", config.viewmodel.idleClipIndex},
        {"fire_clip", config.viewmodel.fireClipIndex},
        {"reload_clip", config.viewmodel.reloadClipIndex},
        {"equip_clip", config.viewmodel.equipClipIndex},
        {"anim_speed", config.viewmodel.animSpeed}
    };

    std::ofstream file(path);
    if (!file.is_open()) {
        FPS_LOG_ERROR("Failed to save weapon config: %s", path.c_str());
        return false;
    }
    file << j.dump(2);
    FPS_LOG_INFO("Saved weapon config: %s", path.c_str());
    return true;
}

} // namespace fps::shooting
