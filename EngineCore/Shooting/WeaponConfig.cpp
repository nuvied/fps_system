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
        cfg.recoil.adsRecoilMultiplier = r.value("ads_recoil_multiplier", cfg.recoil.adsRecoilMultiplier);
    }

    if (j.contains("viewmodel") && j["viewmodel"].is_object()) {
        const auto& vm = j["viewmodel"];
        cfg.viewmodel.modelPath = vm.value("model_path", "");
        cfg.viewmodel.materialPath = vm.value("material_path", "");
        cfg.viewmodel.textureDir = vm.value("texture_dir", "");
        if (vm.contains("material_slot_overrides") && vm["material_slot_overrides"].is_array()) {
            cfg.viewmodel.materialSlotOverrides.clear();
            for (const auto& s : vm["material_slot_overrides"]) {
                cfg.viewmodel.materialSlotOverrides.push_back(s.is_string() ? s.get<std::string>() : "");
            }
        }

        cfg.viewmodel.handsModelPath = vm.value("hands_model_path", "");
        cfg.viewmodel.handsTextureDir = vm.value("hands_texture_dir", "");
        cfg.viewmodel.handsMaterialPath = vm.value("hands_material_path", "");
        if (vm.contains("hands_material_slot_overrides") && vm["hands_material_slot_overrides"].is_array()) {
            cfg.viewmodel.handsMaterialSlotOverrides.clear();
            for (const auto& s : vm["hands_material_slot_overrides"]) {
                cfg.viewmodel.handsMaterialSlotOverrides.push_back(s.is_string() ? s.get<std::string>() : "");
            }
        }
        auto readVec3 = [&](const nlohmann::json& obj, const char* key, glm::vec3& dst) {
            if (obj.contains(key) && obj[key].is_array() && obj[key].size() == 3) {
                dst = {obj[key][0].get<float>(), obj[key][1].get<float>(), obj[key][2].get<float>()};
            }
        };
        readVec3(vm, "hands_offset", cfg.viewmodel.handsOffset);
        readVec3(vm, "hands_rotation_deg", cfg.viewmodel.handsRotationDeg);
        cfg.viewmodel.handsScale = vm.value("hands_scale", cfg.viewmodel.handsScale);

        readVec3(vm, "bullet_spawn_offset", cfg.viewmodel.bulletSpawnOffset);
        readVec3(vm, "shell_eject_offset", cfg.viewmodel.shellEjectOffset);
        readVec3(vm, "shell_eject_dir", cfg.viewmodel.shellEjectDir);
        readVec3(vm, "scope_aim_offset", cfg.viewmodel.scopeAimOffset);

        if (vm.contains("child_sockets") && vm["child_sockets"].is_array()) {
            cfg.viewmodel.childSockets.clear();
            for (const auto& cj : vm["child_sockets"]) {
                if (!cj.is_object()) continue;
                WeaponChildSocket sock{};
                sock.name = cj.value("name", "Attachment");
                readVec3(cj, "position", sock.position);
                readVec3(cj, "rotation_deg", sock.rotationDeg);
                readVec3(cj, "scale", sock.scale);
                sock.modelPath = cj.value("model_path", "");
                sock.materialPath = cj.value("material_path", "");
                sock.visible = cj.value("visible", true);
                cfg.viewmodel.childSockets.push_back(std::move(sock));
            }
        }

        if (vm.contains("ads_offset") && vm["ads_offset"].is_array() && vm["ads_offset"].size() == 3) {
            cfg.viewmodel.adsOffset = {vm["ads_offset"][0].get<float>(), vm["ads_offset"][1].get<float>(), vm["ads_offset"][2].get<float>()};
        } else {
            cfg.viewmodel.adsOffset = {0.0f, -0.105f, cfg.handling.viewmodelOffset.z + 0.08f};
        }
        readVec3(vm, "run_offset", cfg.viewmodel.runOffset);
        readVec3(vm, "run_rotation_deg", cfg.viewmodel.runRotationDeg);
        readVec3(vm, "crouch_offset", cfg.viewmodel.crouchOffset);
        readVec3(vm, "crouch_rotation_deg", cfg.viewmodel.crouchRotationDeg);
        if (vm.contains("rotation_deg") && vm["rotation_deg"].is_array() && vm["rotation_deg"].size() == 3) {
            cfg.viewmodel.rotationDeg = {vm["rotation_deg"][0].get<float>(), vm["rotation_deg"][1].get<float>(), vm["rotation_deg"][2].get<float>()};
        }
        cfg.viewmodel.scale = vm.value("scale", cfg.viewmodel.scale);
        cfg.viewmodel.idleClipIndex = vm.value("idle_clip", cfg.viewmodel.idleClipIndex);
        cfg.viewmodel.fireClipIndex = vm.value("fire_clip", cfg.viewmodel.fireClipIndex);
        cfg.viewmodel.reloadClipIndex = vm.value("reload_clip", cfg.viewmodel.reloadClipIndex);
        cfg.viewmodel.chargeClipIndex = vm.value("charge_clip", cfg.viewmodel.chargeClipIndex);
        cfg.viewmodel.equipClipIndex = vm.value("equip_clip", cfg.viewmodel.equipClipIndex);
        auto readRange = [&](const char* key, glm::vec2& dst) {
            if (vm.contains(key) && vm[key].is_array() && vm[key].size() == 2) {
                dst = {vm[key][0].get<float>(), vm[key][1].get<float>()};
            }
        };
        readRange("idle_range", cfg.viewmodel.idleRange);
        readRange("fire_range", cfg.viewmodel.fireRange);
        readRange("reload_range", cfg.viewmodel.reloadRange);
        readRange("charge_range", cfg.viewmodel.chargeRange);
        readRange("equip_range", cfg.viewmodel.equipRange);
        cfg.viewmodel.animSpeed = vm.value("anim_speed", cfg.viewmodel.animSpeed);
    } else {
        cfg.viewmodel.adsOffset = {0.0f, -0.105f, cfg.handling.viewmodelOffset.z + 0.08f};
    }

    if (j.contains("audio") && j["audio"].is_object()) {
        const auto& au = j["audio"];
        cfg.audio.fireSound        = au.value("fire_sound", "");
        cfg.audio.dryFireSound     = au.value("dry_fire_sound", "");
        cfg.audio.equipSound       = au.value("equip_sound", "");
        cfg.audio.reloadStartSound = au.value("reload_start_sound", "");
        cfg.audio.reloadMidSound   = au.value("reload_mid_sound", "");
        cfg.audio.reloadEndSound   = au.value("reload_end_sound", "");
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
        {"bloom_per_shot", config.recoil.bloomPerShot},
        {"ads_recoil_multiplier", config.recoil.adsRecoilMultiplier}
    };

    nlohmann::json socketsJson = nlohmann::json::array();
    for (const auto& s : config.viewmodel.childSockets) {
        socketsJson.push_back({
            {"name", s.name},
            {"position", {s.position.x, s.position.y, s.position.z}},
            {"rotation_deg", {s.rotationDeg.x, s.rotationDeg.y, s.rotationDeg.z}},
            {"scale", {s.scale.x, s.scale.y, s.scale.z}},
            {"model_path", s.modelPath},
            {"material_path", s.materialPath},
            {"visible", s.visible}
        });
    }

    j["viewmodel"] = {
        {"model_path", config.viewmodel.modelPath},
        {"material_path", config.viewmodel.materialPath},
        {"texture_dir", config.viewmodel.textureDir},
        {"material_slot_overrides", config.viewmodel.materialSlotOverrides},
        {"hands_model_path", config.viewmodel.handsModelPath},
        {"hands_texture_dir", config.viewmodel.handsTextureDir},
        {"hands_material_path", config.viewmodel.handsMaterialPath},
        {"hands_material_slot_overrides", config.viewmodel.handsMaterialSlotOverrides},
        {"hands_offset", {config.viewmodel.handsOffset.x, config.viewmodel.handsOffset.y, config.viewmodel.handsOffset.z}},
        {"hands_rotation_deg", {config.viewmodel.handsRotationDeg.x, config.viewmodel.handsRotationDeg.y, config.viewmodel.handsRotationDeg.z}},
        {"hands_scale", config.viewmodel.handsScale},
        {"bullet_spawn_offset", {config.viewmodel.bulletSpawnOffset.x, config.viewmodel.bulletSpawnOffset.y, config.viewmodel.bulletSpawnOffset.z}},
        {"shell_eject_offset", {config.viewmodel.shellEjectOffset.x, config.viewmodel.shellEjectOffset.y, config.viewmodel.shellEjectOffset.z}},
        {"shell_eject_dir", {config.viewmodel.shellEjectDir.x, config.viewmodel.shellEjectDir.y, config.viewmodel.shellEjectDir.z}},
        {"scope_aim_offset", {config.viewmodel.scopeAimOffset.x, config.viewmodel.scopeAimOffset.y, config.viewmodel.scopeAimOffset.z}},
        {"child_sockets", socketsJson},
        {"ads_offset", {config.viewmodel.adsOffset.x, config.viewmodel.adsOffset.y, config.viewmodel.adsOffset.z}},
        {"run_offset", {config.viewmodel.runOffset.x, config.viewmodel.runOffset.y, config.viewmodel.runOffset.z}},
        {"run_rotation_deg", {config.viewmodel.runRotationDeg.x, config.viewmodel.runRotationDeg.y, config.viewmodel.runRotationDeg.z}},
        {"crouch_offset", {config.viewmodel.crouchOffset.x, config.viewmodel.crouchOffset.y, config.viewmodel.crouchOffset.z}},
        {"crouch_rotation_deg", {config.viewmodel.crouchRotationDeg.x, config.viewmodel.crouchRotationDeg.y, config.viewmodel.crouchRotationDeg.z}},
        {"rotation_deg", {config.viewmodel.rotationDeg.x, config.viewmodel.rotationDeg.y, config.viewmodel.rotationDeg.z}},
        {"scale", config.viewmodel.scale},
        {"idle_clip", config.viewmodel.idleClipIndex},
        {"fire_clip", config.viewmodel.fireClipIndex},
        {"reload_clip", config.viewmodel.reloadClipIndex},
        {"charge_clip", config.viewmodel.chargeClipIndex},
        {"equip_clip", config.viewmodel.equipClipIndex},
        {"idle_range", {config.viewmodel.idleRange.x, config.viewmodel.idleRange.y}},
        {"fire_range", {config.viewmodel.fireRange.x, config.viewmodel.fireRange.y}},
        {"reload_range", {config.viewmodel.reloadRange.x, config.viewmodel.reloadRange.y}},
        {"charge_range", {config.viewmodel.chargeRange.x, config.viewmodel.chargeRange.y}},
        {"equip_range", {config.viewmodel.equipRange.x, config.viewmodel.equipRange.y}},
        {"anim_speed", config.viewmodel.animSpeed}
    };

    if (!config.audio.fireSound.empty() || !config.audio.dryFireSound.empty() ||
        !config.audio.equipSound.empty() || !config.audio.reloadStartSound.empty() ||
        !config.audio.reloadMidSound.empty() || !config.audio.reloadEndSound.empty()) {
        j["audio"] = {
            {"fire_sound", config.audio.fireSound},
            {"dry_fire_sound", config.audio.dryFireSound},
            {"equip_sound", config.audio.equipSound},
            {"reload_start_sound", config.audio.reloadStartSound},
            {"reload_mid_sound", config.audio.reloadMidSound},
            {"reload_end_sound", config.audio.reloadEndSound}
        };
    }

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
