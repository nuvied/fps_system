#include "Scene/CombatSystem.h"
#include "Assets/AnimationRetargeter.h"
#include "Assets/ModelLoader.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Core/Log.h"
#include "Navigation/NavMesh.h"
#include "Renderer/ForwardRenderer.h"

#include <SDL3/SDL_filesystem.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace fps::scene {

namespace {

std::string ResolveAssetPath(const std::string& path, const std::string& assetsRoot) {
    if (path.empty()) return {};
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(path, ec)) return path;

    std::string rel = path;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    const size_t assetsPos = rel.find("/Assets/");
    if (assetsPos != std::string::npos) {
        rel = rel.substr(assetsPos + 1);
        if (fs::exists(rel, ec)) return rel;
    }

    if (!assetsRoot.empty()) {
        const fs::path assetsDir(assetsRoot);
        const fs::path projRoot = assetsDir.parent_path();
        if (fs::exists(projRoot / rel, ec)) return (projRoot / rel).generic_string();
        if (fs::exists(assetsDir / rel, ec)) return (assetsDir / rel).generic_string();
        if (rel.rfind("Assets/", 0) == 0) {
            if (fs::exists(assetsDir / rel.substr(7), ec)) return (assetsDir / rel.substr(7)).generic_string();
        }
    }
    if (const char* base = SDL_GetBasePath()) {
        const fs::path p1 = fs::path(base) / rel;
        if (fs::exists(p1, ec)) return p1.generic_string();
        const fs::path p2 = fs::path(base) / ".." / ".." / ".." / rel;
        if (fs::exists(p2, ec)) return p2.generic_string();
    }
    const fs::path up3 = fs::path("..") / ".." / ".." / rel;
    if (fs::exists(up3, ec)) return up3.generic_string();
    return path;
}

int FindBoneByName(const assets::Skeleton& skel, const std::string& name) {
    if (name.empty()) return -1;
    for (int i = 0; i < static_cast<int>(skel.bones.size()); ++i) {
        if (skel.bones[i].name == name) return i;
    }
    return -1;
}

int FindClipByName(const assets::Skeleton& skel, const std::string& name) {
    if (name.empty()) return -1;
    for (int i = 0; i < static_cast<int>(skel.clips.size()); ++i) {
        if (skel.clips[i].name == name) return i;
    }
    // Case-insensitive substring fallback
    std::string lowerTarget = name;
    std::transform(lowerTarget.begin(), lowerTarget.end(), lowerTarget.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (int i = 0; i < static_cast<int>(skel.clips.size()); ++i) {
        std::string lowerName = skel.clips[i].name;
        std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lowerName.find(lowerTarget) != std::string::npos) return i;
    }
    return -1;
}

glm::mat4 BuildOrthonormalSocketMatrix(const glm::mat4& m) {
    glm::vec3 xAxis = glm::vec3(m[0]);
    glm::vec3 yAxis = glm::vec3(m[1]);
    glm::vec3 zAxis = glm::vec3(m[2]);
    const float lx = glm::length(xAxis);
    const float ly = glm::length(yAxis);
    const float lz = glm::length(zAxis);
    if (lx > 1e-6f) xAxis /= lx; else xAxis = {1.0f, 0.0f, 0.0f};
    if (ly > 1e-6f) yAxis /= ly; else yAxis = {0.0f, 1.0f, 0.0f};
    if (lz > 1e-6f) zAxis /= lz; else zAxis = {0.0f, 0.0f, 1.0f};
    glm::mat4 out(1.0f);
    out[0] = glm::vec4(xAxis, 0.0f);
    out[1] = glm::vec4(yAxis, 0.0f);
    out[2] = glm::vec4(zAxis, 0.0f);
    out[3] = m[3];
    return out;
}

glm::quat BuildSegmentRotationY(const glm::vec3& fromPos, const glm::vec3& toPos, const glm::vec3& forwardHint) {
    glm::vec3 up = toPos - fromPos;
    const float len = glm::length(up);
    if (len < 1e-4f) {
        return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    up /= len;
    glm::vec3 fwd = forwardHint;
    if (std::fabs(glm::dot(up, fwd)) > 0.96f) {
        fwd = glm::vec3{0.0f, 0.0f, 1.0f};
        if (std::fabs(glm::dot(up, fwd)) > 0.96f) {
            fwd = glm::vec3{1.0f, 0.0f, 0.0f};
        }
    }
    const glm::vec3 right = glm::normalize(glm::cross(up, fwd));
    const glm::vec3 orthoFwd = glm::normalize(glm::cross(right, up));
    glm::mat3 basis(1.0f);
    basis[0] = right;
    basis[1] = up;
    basis[2] = orthoFwd;
    return glm::normalize(glm::quat_cast(basis));
}

float WrapAngle(float a) {
    while (a > 3.14159265f) a -= 6.28318530f;
    while (a < -3.14159265f) a += 6.28318530f;
    return a;
}

} // namespace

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
    if (!m_archetypesInitialized) {
        InitDefaultArchetypePresets();
    }
    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_whiteTex.CreateRGBA8(1, 1, whitePx, false);
    m_unitBoxMesh = renderer::Mesh::CreateBox({1.0f, 1.0f, 1.0f}, 1.0f);
    m_enemies.reserve(32);
    return true;
}

void CombatSystem::InitDefaultArchetypePresets() {
    auto& rifle = m_archetypePresets[static_cast<size_t>(EnemyArchetype::Rifleman)];
    rifle = EnemyArchetypePreset{};
    rifle.archetype = EnemyArchetype::Rifleman;

    auto& rusher = m_archetypePresets[static_cast<size_t>(EnemyArchetype::Rusher)];
    rusher = EnemyArchetypePreset{};
    rusher.archetype = EnemyArchetype::Rusher;
    rusher.maxHealth = 85.0f;
    rusher.maxArmor = 0.0f;
    rusher.speedMult = 1.25f;
    rusher.scaleMult = 0.98f;
    rusher.damagePerShot = 5.5f;
    rusher.pelletsPerShot = 3;
    rusher.burstMin = 1;
    rusher.burstMax = 2;
    rusher.burstInterval = 0.22f;
    rusher.fireCooldownMin = 0.85f;
    rusher.fireCooldownMax = 1.35f;
    rusher.hitChance = 0.50f;
    rusher.shotSpread = 0.11f;
    rusher.sightRange = 24.0f;
    rusher.preferredRangeMin = 2.5f;
    rusher.preferredRangeMax = 9.0f;
    rusher.meleeRushMult = 1.35f;
    rusher.grenadeCount = 1;
    rusher.accentTint = {1.0f, 0.72f, 0.56f, 1.0f};

    auto& heavy = m_archetypePresets[static_cast<size_t>(EnemyArchetype::Heavy)];
    heavy = EnemyArchetypePreset{};
    heavy.archetype = EnemyArchetype::Heavy;
    heavy.maxHealth = 180.0f;
    heavy.maxArmor = 80.0f;
    heavy.speedMult = 0.78f;
    heavy.scaleMult = 1.12f;
    heavy.damagePerShot = 6.0f;
    heavy.pelletsPerShot = 1;
    heavy.burstMin = 6;
    heavy.burstMax = 9;
    heavy.burstInterval = 0.10f;
    heavy.fireCooldownMin = 1.25f;
    heavy.fireCooldownMax = 2.0f;
    heavy.hitChance = 0.36f;
    heavy.shotSpread = 0.085f;
    heavy.sightRange = 30.0f;
    heavy.preferredRangeMin = 8.0f;
    heavy.preferredRangeMax = 22.0f;
    heavy.meleeRushMult = 0.85f;
    heavy.grenadeCount = 2;
    heavy.accentTint = {0.76f, 0.78f, 0.84f, 1.0f};

    auto& sniper = m_archetypePresets[static_cast<size_t>(EnemyArchetype::Sniper)];
    sniper = EnemyArchetypePreset{};
    sniper.archetype = EnemyArchetype::Sniper;
    sniper.maxHealth = 75.0f;
    sniper.maxArmor = 0.0f;
    sniper.speedMult = 0.92f;
    sniper.scaleMult = 1.0f;
    sniper.damagePerShot = 28.0f;
    sniper.pelletsPerShot = 1;
    sniper.burstMin = 1;
    sniper.burstMax = 1;
    sniper.burstInterval = 0.25f;
    sniper.fireCooldownMin = 2.4f;
    sniper.fireCooldownMax = 3.4f;
    sniper.hitChance = 0.72f;
    sniper.shotSpread = 0.02f;
    sniper.sightRange = 45.0f;
    sniper.preferredRangeMin = 18.0f;
    sniper.preferredRangeMax = 42.0f;
    sniper.meleeRushMult = 0.65f;
    sniper.grenadeCount = 0;
    sniper.laserTelegraphSec = 1.15f;
    sniper.accentTint = {0.72f, 0.96f, 1.0f, 1.0f};

    m_archetypesInitialized = true;
}

bool CombatSystem::LoadArchetypePresets(const std::string& jsonPath, const std::string& assetsRoot) {
    if (!m_archetypesInitialized) {
        InitDefaultArchetypePresets();
    }
    const std::string resolved = ResolveAssetPath(jsonPath, assetsRoot);
    std::ifstream is(resolved);
    if (!is.is_open()) {
        return false;
    }
    nlohmann::json j;
    try {
        is >> j;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("Archetype presets JSON parse error in %s: %s", resolved.c_str(), e.what());
        return false;
    }
    if (!j.contains("archetypes") || !j["archetypes"].is_array()) {
        return false;
    }
    for (const auto& ja : j["archetypes"]) {
        const EnemyArchetype arch = ParseEnemyArchetype(ja.value("id", "Rifleman"));
        EnemyArchetypePreset& p = m_archetypePresets[static_cast<size_t>(arch)];
        p.archetype = arch;
        p.maxHealth = ja.value("max_health", p.maxHealth);
        p.maxArmor = ja.value("max_armor", p.maxArmor);
        p.speedMult = ja.value("speed_mult", p.speedMult);
        p.scaleMult = ja.value("scale_mult", p.scaleMult);
        p.damagePerShot = ja.value("damage_per_shot", p.damagePerShot);
        p.pelletsPerShot = std::max(1, ja.value("pellets_per_shot", p.pelletsPerShot));
        p.burstMin = std::max(1, ja.value("burst_min", p.burstMin));
        p.burstMax = std::max(p.burstMin, ja.value("burst_max", p.burstMax));
        p.burstInterval = std::max(0.05f, ja.value("burst_interval", p.burstInterval));
        p.fireCooldownMin = std::max(0.15f, ja.value("fire_cooldown_min", p.fireCooldownMin));
        p.fireCooldownMax = std::max(p.fireCooldownMin, ja.value("fire_cooldown_max", p.fireCooldownMax));
        p.hitChance = std::clamp(ja.value("hit_chance", p.hitChance), 0.05f, 1.0f);
        p.shotSpread = std::max(0.0f, ja.value("shot_spread", p.shotSpread));
        p.sightRange = std::max(4.0f, ja.value("sight_range", p.sightRange));
        p.preferredRangeMin = std::max(1.0f, ja.value("preferred_range_min", p.preferredRangeMin));
        p.preferredRangeMax = std::max(p.preferredRangeMin, ja.value("preferred_range_max", p.preferredRangeMax));
        p.meleeRushMult = std::max(0.25f, ja.value("melee_rush_mult", p.meleeRushMult));
        p.grenadeCount = std::max(0, ja.value("grenade_count", p.grenadeCount));
        p.laserTelegraphSec = std::max(0.0f, ja.value("laser_telegraph_sec", p.laserTelegraphSec));
        if (ja.contains("accent_tint") && ja["accent_tint"].size() == 4) {
            p.accentTint = {ja["accent_tint"][0], ja["accent_tint"][1], ja["accent_tint"][2], ja["accent_tint"][3]};
        }
    }
    FPS_LOG_INFO("Loaded enemy archetype presets from %s", resolved.c_str());
    return true;
}

const EnemyArchetypePreset& CombatSystem::GetArchetypePreset(EnemyArchetype arch) const {
    const size_t idx = std::min<size_t>(static_cast<size_t>(arch), m_archetypePresets.size() - 1);
    return m_archetypePresets[idx];
}

void CombatSystem::ApplyArchetypeToAgent(EnemyAgent& agent, float hpScale) {
    if (!m_archetypesInitialized) {
        InitDefaultArchetypePresets();
    }
    const EnemyArchetypePreset& p = GetArchetypePreset(agent.archetype);
    const float baseHp = (agent.archetype == EnemyArchetype::Rifleman)
        ? std::max(1.0f, m_charConfig.maxHealth)
        : std::max(1.0f, p.maxHealth);
    agent.health.maxHealth = baseHp * std::max(0.1f, hpScale);
    agent.health.health = agent.health.maxHealth;
    agent.maxArmor = p.maxArmor * std::max(0.1f, hpScale);
    agent.armor = agent.maxArmor;
    agent.grenadeCount = p.grenadeCount;
    agent.sniperChargeTimer = 0.0f;
    agent.sniperLaserActive = false;
    agent.evadeTimer = 0.0f;
    agent.squadRole = SquadRole::None;
    agent.targetAgentIdx = -1;
}

void CombatSystem::DestroyResources() {
    m_enemies.clear();
    m_weaponMaterial.Destroy();
    m_weaponModel.Destroy();
    m_charMaterial.Destroy();
    m_charModel.Destroy();
    m_hasRiggedCharacter = false;
    m_hasCharMaterial = false;
    m_hasWeaponModel = false;
    m_hasWeaponMaterial = false;
    m_unitBoxMesh.Destroy();
    m_whiteTex.Destroy();
}

bool LoadEnemyCharacterConfigJson(const std::string& path, EnemyCharacterConfig& outCfg) {
    std::ifstream is(path);
    if (!is.is_open()) {
        return false;
    }

    nlohmann::json j;
    try {
        is >> j;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("Enemy character JSON parse error in %s: %s", path.c_str(), e.what());
        return false;
    }

    EnemyCharacterConfig cfg{};
    cfg.modelPath = j.value("model_path", "");
    cfg.materialPath = j.value("material_path", "");
    cfg.skipUnskinnedSubmeshes = j.value("skip_unskinned_submeshes", true);
    cfg.scale = j.value("scale", 1.0f);
    cfg.yawOffsetDeg = j.value("yaw_offset_deg", 0.0f);
    cfg.yOffset = j.value("y_offset", 0.0f);
    cfg.lockRootXZ = j.value("lock_root_xz", true);
    cfg.sourceYawOffsetDeg = j.value("source_yaw_offset_deg", 0.0f);
    cfg.armRestAngleDeg = j.value("arm_rest_angle_deg", 0.0f);
    if (j.contains("upper_arm_rest_rot_deg") && j["upper_arm_rest_rot_deg"].size() == 3) {
        cfg.upperArmRestRotDeg = {j["upper_arm_rest_rot_deg"][0], j["upper_arm_rest_rot_deg"][1], j["upper_arm_rest_rot_deg"][2]};
    }
    if (j.contains("lower_arm_rest_rot_deg") && j["lower_arm_rest_rot_deg"].size() == 3) {
        cfg.lowerArmRestRotDeg = {j["lower_arm_rest_rot_deg"][0], j["lower_arm_rest_rot_deg"][1], j["lower_arm_rest_rot_deg"][2]};
    }
    if (j.contains("hand_rest_rot_deg") && j["hand_rest_rot_deg"].size() == 3) {
        cfg.handRestRotDeg = {j["hand_rest_rot_deg"][0], j["hand_rest_rot_deg"][1], j["hand_rest_rot_deg"][2]};
    }
    if (j.contains("source_rig_map") && j["source_rig_map"].is_object()) {
        const auto& rm = j["source_rig_map"];
        for (size_t s = 0; s < assets::kHumanoidBoneCount; ++s) {
            const char* slotName = assets::GetHumanoidBoneName(static_cast<assets::HumanoidBone>(s));
            if (rm.contains(slotName) && rm[slotName].is_string()) {
                cfg.sourceRigOverrides[s] = rm[slotName].get<std::string>();
            }
        }
    }
    if (j.contains("target_rig_map") && j["target_rig_map"].is_object()) {
        const auto& rm = j["target_rig_map"];
        for (size_t s = 0; s < assets::kHumanoidBoneCount; ++s) {
            const char* slotName = assets::GetHumanoidBoneName(static_cast<assets::HumanoidBone>(s));
            if (rm.contains(slotName) && rm[slotName].is_string()) {
                cfg.targetRigOverrides[s] = rm[slotName].get<std::string>();
            }
        }
    }
    if (j.contains("animation_sources") && j["animation_sources"].is_array()) {
        for (const auto& s : j["animation_sources"]) {
            if (s.is_string()) cfg.animationSources.push_back(s.get<std::string>());
        }
    }
    if (j.contains("clips") && j["clips"].is_object()) {
        const auto& c = j["clips"];
        cfg.clipIdle           = c.value("idle", "");
        cfg.clipIdleRelaxed    = c.value("idle_relaxed", "");
        cfg.clipWalk           = c.value("walk", "");
        cfg.clipWalkBwd        = c.value("walk_bwd", "");
        cfg.clipWalkLeft       = c.value("walk_left", "");
        cfg.clipWalkRight      = c.value("walk_right", "");
        cfg.clipRun            = c.value("run", "");
        cfg.clipRunBwd         = c.value("run_bwd", "");
        cfg.clipRunLeft        = c.value("run_left", "");
        cfg.clipRunRight       = c.value("run_right", "");
        cfg.clipSprint         = c.value("sprint", "");
        cfg.clipCrouchIdle     = c.value("crouch_idle", "");
        cfg.clipCrouchWalk     = c.value("crouch_walk", "");
        cfg.clipIdleToCrouch   = c.value("idle_to_crouch", "");
        cfg.clipCrouchToIdle   = c.value("crouch_to_idle", "");
        cfg.clipCoverPeekLeft  = c.value("cover_peek_left", "");
        cfg.clipCoverPeekRight = c.value("cover_peek_right", "");
        cfg.clipCoverPeekUp    = c.value("cover_peek_up", "");
        cfg.clipVault          = c.value("vault", "");
        cfg.clipFire           = c.value("fire", "");
        cfg.clipReload         = c.value("reload", "");
        cfg.clipThrowGrenade   = c.value("throw_grenade", "");
        cfg.clipMelee          = c.value("melee", "");
        cfg.clipHitReactCenter = c.value("hit_react_center", "");
        cfg.clipHitReactLeft   = c.value("hit_react_left", "");
        cfg.clipHitReactRight  = c.value("hit_react_right", "");
        cfg.clipDeath          = c.value("death", "");
        cfg.clipDeathAlt       = c.value("death_alt", "");
    }
    cfg.upperBodyMaskBone = j.value("upper_body_mask_bone", "");
    if (j.contains("weapon") && j["weapon"].is_object()) {
        const auto& w = j["weapon"];
        cfg.weaponModelPath = w.value("model_path", "");
        cfg.weaponMaterialPath = w.value("material_path", "");
        cfg.weaponAttachBone = w.value("attach_bone", "hand.r");
        if (w.contains("local_pos") && w["local_pos"].size() == 3) {
            cfg.weaponLocalPos = {w["local_pos"][0], w["local_pos"][1], w["local_pos"][2]};
        }
        if (w.contains("local_rot_deg") && w["local_rot_deg"].size() == 3) {
            cfg.weaponLocalRotDeg = {w["local_rot_deg"][0], w["local_rot_deg"][1], w["local_rot_deg"][2]};
        }
        if (w.contains("local_scale") && w["local_scale"].size() == 3) {
            cfg.weaponLocalScale = {w["local_scale"][0], w["local_scale"][1], w["local_scale"][2]};
        }
        if (w.contains("muzzle_local_pos") && w["muzzle_local_pos"].size() == 3) {
            cfg.weaponMuzzleLocalPos = {w["muzzle_local_pos"][0], w["muzzle_local_pos"][1], w["muzzle_local_pos"][2]};
        }
    }
    if (j.contains("combat") && j["combat"].is_object()) {
        const auto& cb = j["combat"];
        cfg.maxHealth = cb.value("max_health", cfg.maxHealth);
        cfg.respawnDelay = cb.value("respawn_delay", cfg.respawnDelay);
        cfg.deathAnimDuration = cb.value("death_anim_duration", cfg.deathAnimDuration);
        cfg.patrolSpeed = cb.value("patrol_speed", cfg.patrolSpeed);
        cfg.engageSpeed = cb.value("engage_speed", cfg.engageSpeed);
        cfg.coverSpeed = cb.value("cover_speed", cfg.coverSpeed);
        cfg.sightRange = cb.value("sight_range", cfg.sightRange);
        cfg.coverHealthThreshold = cb.value("cover_health_threshold", cfg.coverHealthThreshold);
        cfg.fireCooldownMin = cb.value("fire_cooldown_min", cfg.fireCooldownMin);
        cfg.fireCooldownMax = cb.value("fire_cooldown_max", cfg.fireCooldownMax);
        cfg.damagePerShot = cb.value("damage_per_shot", cfg.damagePerShot);
        cfg.hitChance = cb.value("hit_chance", cfg.hitChance);
        cfg.shotSpread = cb.value("shot_spread", cfg.shotSpread);
        cfg.magSize = cb.value("mag_size", cfg.magSize);
        cfg.burstMin = cb.value("burst_min", cfg.burstMin);
        cfg.burstMax = cb.value("burst_max", cfg.burstMax);
        cfg.burstShotInterval = cb.value("burst_shot_interval", cfg.burstShotInterval);
        cfg.coverHideMin = cb.value("cover_hide_min", cfg.coverHideMin);
        cfg.coverHideMax = cb.value("cover_hide_max", cfg.coverHideMax);
        cfg.coverPeekMin = cb.value("cover_peek_min", cfg.coverPeekMin);
        cfg.coverPeekMax = cb.value("cover_peek_max", cfg.coverPeekMax);
        cfg.suppressionThreshold = cb.value("suppression_threshold", cfg.suppressionThreshold);
        cfg.preferredRangeMin = cb.value("preferred_range_min", cfg.preferredRangeMin);
        cfg.preferredRangeMax = cb.value("preferred_range_max", cfg.preferredRangeMax);
        cfg.squadAlertRadius = cb.value("squad_alert_radius", cfg.squadAlertRadius);
        cfg.meleeRange = cb.value("melee_range", cfg.meleeRange);
        cfg.meleeDamage = cb.value("melee_damage", cfg.meleeDamage);
    }

    outCfg = std::move(cfg);
    return true;
}

bool SaveEnemyCharacterConfigJson(const std::string& path, const EnemyCharacterConfig& cfg) {
    namespace fs = std::filesystem;
    try {
        const fs::path p(path);
        std::error_code ec;
        if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    } catch (...) {
        return false;
    }

    nlohmann::json j = {
        {"model_path", cfg.modelPath},
        {"material_path", cfg.materialPath},
        {"skip_unskinned_submeshes", cfg.skipUnskinnedSubmeshes},
        {"scale", cfg.scale},
        {"yaw_offset_deg", cfg.yawOffsetDeg},
        {"y_offset", cfg.yOffset},
        {"lock_root_xz", cfg.lockRootXZ},
        {"source_yaw_offset_deg", cfg.sourceYawOffsetDeg},
        {"arm_rest_angle_deg", cfg.armRestAngleDeg},
        {"upper_arm_rest_rot_deg", {cfg.upperArmRestRotDeg.x, cfg.upperArmRestRotDeg.y, cfg.upperArmRestRotDeg.z}},
        {"lower_arm_rest_rot_deg", {cfg.lowerArmRestRotDeg.x, cfg.lowerArmRestRotDeg.y, cfg.lowerArmRestRotDeg.z}},
        {"hand_rest_rot_deg", {cfg.handRestRotDeg.x, cfg.handRestRotDeg.y, cfg.handRestRotDeg.z}},
        {"animation_sources", cfg.animationSources},
        {"clips", {
            {"idle", cfg.clipIdle},
            {"idle_relaxed", cfg.clipIdleRelaxed},
            {"walk", cfg.clipWalk},
            {"walk_bwd", cfg.clipWalkBwd},
            {"walk_left", cfg.clipWalkLeft},
            {"walk_right", cfg.clipWalkRight},
            {"run", cfg.clipRun},
            {"run_bwd", cfg.clipRunBwd},
            {"run_left", cfg.clipRunLeft},
            {"run_right", cfg.clipRunRight},
            {"sprint", cfg.clipSprint},
            {"crouch_idle", cfg.clipCrouchIdle},
            {"crouch_walk", cfg.clipCrouchWalk},
            {"idle_to_crouch", cfg.clipIdleToCrouch},
            {"crouch_to_idle", cfg.clipCrouchToIdle},
            {"cover_peek_left", cfg.clipCoverPeekLeft},
            {"cover_peek_right", cfg.clipCoverPeekRight},
            {"cover_peek_up", cfg.clipCoverPeekUp},
            {"vault", cfg.clipVault},
            {"fire", cfg.clipFire},
            {"reload", cfg.clipReload},
            {"throw_grenade", cfg.clipThrowGrenade},
            {"melee", cfg.clipMelee},
            {"hit_react_center", cfg.clipHitReactCenter},
            {"hit_react_left", cfg.clipHitReactLeft},
            {"hit_react_right", cfg.clipHitReactRight},
            {"death", cfg.clipDeath},
            {"death_alt", cfg.clipDeathAlt}
        }},
        {"upper_body_mask_bone", cfg.upperBodyMaskBone},
        {"weapon", {
            {"model_path", cfg.weaponModelPath},
            {"material_path", cfg.weaponMaterialPath},
            {"attach_bone", cfg.weaponAttachBone},
            {"local_pos", {cfg.weaponLocalPos.x, cfg.weaponLocalPos.y, cfg.weaponLocalPos.z}},
            {"local_rot_deg", {cfg.weaponLocalRotDeg.x, cfg.weaponLocalRotDeg.y, cfg.weaponLocalRotDeg.z}},
            {"local_scale", {cfg.weaponLocalScale.x, cfg.weaponLocalScale.y, cfg.weaponLocalScale.z}},
            {"muzzle_local_pos", {cfg.weaponMuzzleLocalPos.x, cfg.weaponMuzzleLocalPos.y, cfg.weaponMuzzleLocalPos.z}}
        }},
        {"combat", {
            {"max_health", cfg.maxHealth},
            {"respawn_delay", cfg.respawnDelay},
            {"death_anim_duration", cfg.deathAnimDuration},
            {"patrol_speed", cfg.patrolSpeed},
            {"engage_speed", cfg.engageSpeed},
            {"cover_speed", cfg.coverSpeed},
            {"sight_range", cfg.sightRange},
            {"cover_health_threshold", cfg.coverHealthThreshold},
            {"fire_cooldown_min", cfg.fireCooldownMin},
            {"fire_cooldown_max", cfg.fireCooldownMax},
            {"damage_per_shot", cfg.damagePerShot},
            {"hit_chance", cfg.hitChance},
            {"shot_spread", cfg.shotSpread},
            {"mag_size", cfg.magSize},
            {"burst_min", cfg.burstMin},
            {"burst_max", cfg.burstMax},
            {"burst_shot_interval", cfg.burstShotInterval},
            {"cover_hide_min", cfg.coverHideMin},
            {"cover_hide_max", cfg.coverHideMax},
            {"cover_peek_min", cfg.coverPeekMin},
            {"cover_peek_max", cfg.coverPeekMax},
            {"suppression_threshold", cfg.suppressionThreshold},
            {"preferred_range_min", cfg.preferredRangeMin},
            {"preferred_range_max", cfg.preferredRangeMax},
            {"squad_alert_radius", cfg.squadAlertRadius},
            {"melee_range", cfg.meleeRange},
            {"melee_damage", cfg.meleeDamage}
        }}
    };

    nlohmann::json srcMapObj = nlohmann::json::object();
    nlohmann::json dstMapObj = nlohmann::json::object();
    for (size_t s = 0; s < assets::kHumanoidBoneCount; ++s) {
        const char* slotName = assets::GetHumanoidBoneName(static_cast<assets::HumanoidBone>(s));
        if (!cfg.sourceRigOverrides[s].empty()) srcMapObj[slotName] = cfg.sourceRigOverrides[s];
        if (!cfg.targetRigOverrides[s].empty()) dstMapObj[slotName] = cfg.targetRigOverrides[s];
    }
    if (!srcMapObj.empty()) j["source_rig_map"] = std::move(srcMapObj);
    if (!dstMapObj.empty()) j["target_rig_map"] = std::move(dstMapObj);

    std::ofstream os(path);
    if (!os.is_open()) return false;
    os << j.dump(2);
    FPS_LOG_INFO("Saved enemy character config to %s", path.c_str());
    return true;
}

bool CombatSystem::LoadEnemyCharacterConfig(const std::string& jsonPath, const std::string& assetsRoot) {
    const std::string resolvedJson = ResolveAssetPath(jsonPath, assetsRoot);
    EnemyCharacterConfig cfg{};
    if (!LoadEnemyCharacterConfigJson(resolvedJson, cfg)) {
        FPS_LOG_WARN("Enemy character config not found: %s (using fallback hitbox visuals)", jsonPath.c_str());
        return false;
    }
    return ApplyEnemyCharacterConfig(cfg, assetsRoot);
}

bool CombatSystem::ApplyEnemyCharacterConfig(const EnemyCharacterConfig& cfg, const std::string& assetsRoot) {

    const std::string resolvedModel = ResolveAssetPath(cfg.modelPath, assetsRoot);
    m_charModel.Destroy();
    m_charMaterial.Destroy();
    m_weaponModel.Destroy();
    m_weaponMaterial.Destroy();
    m_hasRiggedCharacter = false;
    m_hasCharMaterial = false;
    m_hasWeaponModel = false;
    m_hasWeaponMaterial = false;

    if (resolvedModel.empty() || !m_charModel.LoadFromFile(resolvedModel, assetsRoot)) {
        FPS_LOG_ERROR("Failed to load enemy character model: %s", resolvedModel.c_str());
        return false;
    }

    if (!cfg.materialPath.empty()) {
        const std::string resolvedMat = ResolveAssetPath(cfg.materialPath, assetsRoot);
        if (renderer::LoadMaterialJson(resolvedMat, m_charMaterial.asset)) {
            m_charMaterial.ReloadTextures(assetsRoot);
            m_hasCharMaterial = true;
        }
    }

    // Load animation source FBX files (CPU-only) and retarget requested clips onto character skeleton
    auto& dstSkel = m_charModel.GetMutableSkeleton();
    dstSkel.clips.clear();
    auto applyOverrides = [](const assets::Skeleton& skel,
                             const std::array<std::string, assets::kHumanoidBoneCount>& ov,
                             assets::HumanoidRigMap& ioMap) {
        for (size_t s = 0; s < assets::kHumanoidBoneCount; ++s) {
            if (ov[s].empty()) continue;
            if (ov[s] == "__NONE__") {
                ioMap.boneIndices[s] = -1;
            } else {
                const int idx = FindBoneByName(skel, ov[s]);
                if (idx >= 0) ioMap.boneIndices[s] = idx;
            }
        }
    };

    assets::HumanoidRigMap dstMap;
    dstMap.AutoMap(dstSkel);
    applyOverrides(dstSkel, cfg.targetRigOverrides, dstMap);
    FPS_LOG_INFO("Enemy character '%s': %zu bones (%d humanoid slots mapped)",
                 resolvedModel.c_str(), dstSkel.bones.size(), dstMap.CountMapped());

    assets::RetargetOptions retargetOpts{};
    retargetOpts.lockRootXZ = cfg.lockRootXZ;
    retargetOpts.sourceYawOffsetDeg = cfg.sourceYawOffsetDeg;
    retargetOpts.armRestAngleDeg = cfg.armRestAngleDeg;
    retargetOpts.upperArmRestRotDeg = cfg.upperArmRestRotDeg;
    retargetOpts.lowerArmRestRotDeg = cfg.lowerArmRestRotDeg;
    retargetOpts.handRestRotDeg = cfg.handRestRotDeg;

    m_clipIdle = m_clipIdleRelaxed = -1;
    m_clipWalk = m_clipWalkBwd = m_clipWalkLeft = m_clipWalkRight = -1;
    m_clipRun = m_clipRunBwd = m_clipRunLeft = m_clipRunRight = m_clipSprint = -1;
    m_clipCrouchIdle = m_clipCrouchWalk = m_clipIdleToCrouch = m_clipCrouchToIdle = -1;
    m_clipCoverPeekLeft = m_clipCoverPeekRight = m_clipCoverPeekUp = m_clipVault = -1;
    m_clipFire = m_clipReload = m_clipThrowGrenade = m_clipMelee = -1;
    m_clipHitReactCenter = m_clipHitReactLeft = m_clipHitReactRight = -1;
    m_clipDeath = m_clipDeathAlt = -1;

    struct ClipSlot {
        const std::string& wantedName;
        int* outIndex;
    };
    ClipSlot wantedSlots[] = {
        {cfg.clipIdle,           &m_clipIdle},
        {cfg.clipIdleRelaxed,    &m_clipIdleRelaxed},
        {cfg.clipWalk,           &m_clipWalk},
        {cfg.clipWalkBwd,        &m_clipWalkBwd},
        {cfg.clipWalkLeft,       &m_clipWalkLeft},
        {cfg.clipWalkRight,      &m_clipWalkRight},
        {cfg.clipRun,            &m_clipRun},
        {cfg.clipRunBwd,         &m_clipRunBwd},
        {cfg.clipRunLeft,        &m_clipRunLeft},
        {cfg.clipRunRight,       &m_clipRunRight},
        {cfg.clipSprint,         &m_clipSprint},
        {cfg.clipCrouchIdle,     &m_clipCrouchIdle},
        {cfg.clipCrouchWalk,     &m_clipCrouchWalk},
        {cfg.clipIdleToCrouch,   &m_clipIdleToCrouch},
        {cfg.clipCrouchToIdle,   &m_clipCrouchToIdle},
        {cfg.clipCoverPeekLeft,  &m_clipCoverPeekLeft},
        {cfg.clipCoverPeekRight, &m_clipCoverPeekRight},
        {cfg.clipCoverPeekUp,    &m_clipCoverPeekUp},
        {cfg.clipVault,          &m_clipVault},
        {cfg.clipFire,           &m_clipFire},
        {cfg.clipReload,         &m_clipReload},
        {cfg.clipThrowGrenade,   &m_clipThrowGrenade},
        {cfg.clipMelee,          &m_clipMelee},
        {cfg.clipHitReactCenter, &m_clipHitReactCenter},
        {cfg.clipHitReactLeft,   &m_clipHitReactLeft},
        {cfg.clipHitReactRight,  &m_clipHitReactRight},
        {cfg.clipDeath,          &m_clipDeath},
        {cfg.clipDeathAlt,       &m_clipDeathAlt}
    };

    for (const std::string& animPath : cfg.animationSources) {
        const std::string resolvedAnim = ResolveAssetPath(animPath, assetsRoot);
        assets::ModelAsset animData;
        if (!assets::LoadModelFromFile(resolvedAnim, animData)) {
            FPS_LOG_WARN("Failed to load enemy animation source: %s", resolvedAnim.c_str());
            continue;
        }
        assets::HumanoidRigMap srcMap;
        srcMap.AutoMap(animData.skeleton);
        applyOverrides(animData.skeleton, cfg.sourceRigOverrides, srcMap);
        FPS_LOG_INFO("Loaded enemy anim source '%s': %zu clips, %zu bones (%d mapped)",
                     resolvedAnim.c_str(), animData.skeleton.clips.size(),
                     animData.skeleton.bones.size(), srcMap.CountMapped());

        for (ClipSlot& slot : wantedSlots) {
            if (*slot.outIndex >= 0 || slot.wantedName.empty()) continue;

            // Reuse already-retargeted clip if another slot mapped the same clip name
            int existingIdx = -1;
            for (int ei = 0; ei < static_cast<int>(dstSkel.clips.size()); ++ei) {
                if (dstSkel.clips[ei].name == slot.wantedName) {
                    existingIdx = ei;
                    break;
                }
            }
            if (existingIdx >= 0) {
                *slot.outIndex = existingIdx;
                continue;
            }

            const int srcClipIdx = FindClipByName(animData.skeleton, slot.wantedName);
            if (srcClipIdx < 0) continue;

            assets::AnimationClip retargeted;
            if (assets::AnimationRetargeter::RetargetClip(
                    animData.skeleton, srcMap, dstSkel, dstMap,
                    srcClipIdx, retargeted, slot.wantedName, retargetOpts)) {
                *slot.outIndex = static_cast<int>(dstSkel.clips.size());
                dstSkel.clips.push_back(std::move(retargeted));
            }
        }
    }

    // Fallbacks if core clips weren't found
    if (m_clipIdle < 0 && !dstSkel.clips.empty()) m_clipIdle = 0;
    if (m_clipWalk < 0) m_clipWalk = m_clipIdle;
    if (m_clipRun < 0) m_clipRun = m_clipWalk;
    if (m_clipFire < 0) m_clipFire = m_clipIdle;
    if (m_clipReload < 0) m_clipReload = m_clipIdle;
    if (m_clipDeath < 0) m_clipDeath = m_clipIdle;

    m_upperMaskBoneIdx = FindBoneByName(dstSkel, cfg.upperBodyMaskBone);
    if (m_upperMaskBoneIdx < 0) {
        m_upperMaskBoneIdx = dstMap.boneIndices[static_cast<size_t>(assets::HumanoidBone::Spine)];
    }
    m_aimSpineBoneIdx = dstMap.boneIndices[static_cast<size_t>(assets::HumanoidBone::Spine)];
    m_aimChestBoneIdx = dstMap.boneIndices[static_cast<size_t>(assets::HumanoidBone::Chest)];
    m_aimHeadBoneIdx  = dstMap.boneIndices[static_cast<size_t>(assets::HumanoidBone::Head)];
    m_charRigMap = dstMap;
    m_weaponAttachBoneIdx = FindBoneByName(dstSkel, cfg.weaponAttachBone);
    if (m_weaponAttachBoneIdx < 0) {
        m_weaponAttachBoneIdx = dstMap.boneIndices[static_cast<size_t>(assets::HumanoidBone::RightHand)];
    }

    // Load 3rd-person held weapon model + material
    if (!cfg.weaponModelPath.empty()) {
        const std::string resolvedWep = ResolveAssetPath(cfg.weaponModelPath, assetsRoot);
        if (m_weaponModel.LoadFromFile(resolvedWep, assetsRoot)) {
            m_hasWeaponModel = true;
            if (!cfg.weaponMaterialPath.empty()) {
                const std::string resolvedWepMat = ResolveAssetPath(cfg.weaponMaterialPath, assetsRoot);
                if (renderer::LoadMaterialJson(resolvedWepMat, m_weaponMaterial.asset)) {
                    m_weaponMaterial.ReloadTextures(assetsRoot);
                    m_hasWeaponMaterial = true;
                }
            }
        } else {
            FPS_LOG_WARN("Failed to load enemy weapon model: %s", resolvedWep.c_str());
        }
    }

    // Precompute weapon local offset matrix relative to orthonormalized hand bone socket
    glm::mat4 wepLocal = glm::translate(glm::mat4(1.0f), cfg.weaponLocalPos);
    wepLocal = glm::rotate(wepLocal, glm::radians(cfg.weaponLocalRotDeg.y), glm::vec3{0.0f, 1.0f, 0.0f});
    wepLocal = glm::rotate(wepLocal, glm::radians(cfg.weaponLocalRotDeg.x), glm::vec3{1.0f, 0.0f, 0.0f});
    wepLocal = glm::rotate(wepLocal, glm::radians(cfg.weaponLocalRotDeg.z), glm::vec3{0.0f, 0.0f, 1.0f});
    wepLocal = glm::scale(wepLocal, cfg.weaponLocalScale);
    m_weaponLocalOffsetMat = wepLocal;

    m_charConfig = std::move(cfg);
    m_hasRiggedCharacter = true;

    for (EnemyAgent& e : m_enemies) {
        InitializeEnemyAnimation(e);
    }

    FPS_LOG_INFO("Enemy rigged character ready! Clips: Idle=%d Walk=%d Run=%d Fire=%d Reload=%d Death=%d | Weapon=%s (bone %d)",
                 m_clipIdle, m_clipWalk, m_clipRun, m_clipFire, m_clipReload, m_clipDeath,
                 m_hasWeaponModel ? "loaded" : "none", m_weaponAttachBoneIdx);
    return true;
}

void CombatSystem::InitializeEnemyAnimation(EnemyAgent& enemy) {
    if (!m_hasRiggedCharacter) return;
    const auto& skel = m_charModel.GetSkeleton();
    enemy.animPose.SetBindPose(skel);
    enemy.animStateMachine = assets::AnimStateMachine{};
    if (m_clipIdle >= 0)           enemy.animStateMachine.ConfigureState(assets::AnimStateId::Idle,           m_clipIdle,           true,  1.0f, 0.18f);
    if (m_clipIdleRelaxed >= 0)    enemy.animStateMachine.ConfigureState(assets::AnimStateId::IdleRelaxed,    m_clipIdleRelaxed,    true,  1.0f, 0.22f);
    if (m_clipWalk >= 0)           enemy.animStateMachine.ConfigureState(assets::AnimStateId::Walk,           m_clipWalk,           true,  1.0f, 0.16f);
    if (m_clipRun >= 0)            enemy.animStateMachine.ConfigureState(assets::AnimStateId::Run,            m_clipRun,            true,  1.0f, 0.14f);
    if (m_clipSprint >= 0)         enemy.animStateMachine.ConfigureState(assets::AnimStateId::Sprint,         m_clipSprint,         true,  1.0f, 0.14f);
    if (m_clipCrouchIdle >= 0)     enemy.animStateMachine.ConfigureState(assets::AnimStateId::CrouchIdle,     m_clipCrouchIdle,     true,  1.0f, 0.16f);
    if (m_clipCrouchWalk >= 0)     enemy.animStateMachine.ConfigureState(assets::AnimStateId::CrouchWalk,     m_clipCrouchWalk,     true,  1.0f, 0.16f);
    if (m_clipIdleToCrouch >= 0)   enemy.animStateMachine.ConfigureState(assets::AnimStateId::IdleToCrouch,   m_clipIdleToCrouch,   false, 1.25f, 0.10f);
    if (m_clipCrouchToIdle >= 0)   enemy.animStateMachine.ConfigureState(assets::AnimStateId::CrouchToIdle,   m_clipCrouchToIdle,   false, 1.25f, 0.10f);
    if (m_clipCoverPeekLeft >= 0)  enemy.animStateMachine.ConfigureState(assets::AnimStateId::CoverPeekLeft,  m_clipCoverPeekLeft,  true,  1.0f, 0.14f);
    if (m_clipCoverPeekRight >= 0) enemy.animStateMachine.ConfigureState(assets::AnimStateId::CoverPeekRight, m_clipCoverPeekRight, true,  1.0f, 0.14f);
    if (m_clipCoverPeekUp >= 0)    enemy.animStateMachine.ConfigureState(assets::AnimStateId::CoverPeekUp,    m_clipCoverPeekUp,    true,  1.0f, 0.14f);
    if (m_clipVault >= 0)          enemy.animStateMachine.ConfigureState(assets::AnimStateId::Vault,          m_clipVault,          false, 1.1f, 0.10f);
    if (m_clipFire >= 0)           enemy.animStateMachine.ConfigureState(assets::AnimStateId::Fire,           m_clipFire,           true,  1.2f, 0.08f);
    if (m_clipReload >= 0)         enemy.animStateMachine.ConfigureState(assets::AnimStateId::Reload,         m_clipReload,         false, 1.0f, 0.14f);
    if (m_clipThrowGrenade >= 0)   enemy.animStateMachine.ConfigureState(assets::AnimStateId::ThrowGrenade,   m_clipThrowGrenade,   false, 1.0f, 0.12f);
    if (m_clipMelee >= 0)          enemy.animStateMachine.ConfigureState(assets::AnimStateId::Melee,          m_clipMelee,          false, 1.15f, 0.08f);
    if (m_clipHitReactCenter >= 0) enemy.animStateMachine.ConfigureState(assets::AnimStateId::HitReactCenter, m_clipHitReactCenter, false, 1.15f, 0.04f);
    if (m_clipHitReactLeft >= 0)   enemy.animStateMachine.ConfigureState(assets::AnimStateId::HitReactLeft,   m_clipHitReactLeft,   false, 1.15f, 0.04f);
    if (m_clipHitReactRight >= 0)  enemy.animStateMachine.ConfigureState(assets::AnimStateId::HitReactRight,  m_clipHitReactRight,  false, 1.15f, 0.04f);
    if (m_clipDeath >= 0)          enemy.animStateMachine.ConfigureState(assets::AnimStateId::Death,          m_clipDeath,          false, 1.0f, 0.10f);
    if (m_clipDeathAlt >= 0)       enemy.animStateMachine.ConfigureState(assets::AnimStateId::DeathAlt,       m_clipDeathAlt,       false, 1.0f, 0.10f);

    enemy.animStateMachine.SetWalkDirectionalClips({m_clipWalk, m_clipWalkBwd, m_clipWalkLeft, m_clipWalkRight});
    enemy.animStateMachine.SetRunDirectionalClips({m_clipRun, m_clipRunBwd, m_clipRunLeft, m_clipRunRight});
    if (m_upperMaskBoneIdx >= 0) {
        enemy.animStateMachine.SetUpperBodyMask(skel, m_upperMaskBoneIdx);
    }
    enemy.animStateMachine.SetAimOffsetBones(m_aimSpineBoneIdx, m_aimChestBoneIdx, m_aimHeadBoneIdx);
    UpdateEnemyAnimation(enemy, 0.0f);
}

void CombatSystem::UpdateEnemyAnimation(EnemyAgent& enemy, float dt) {
    if (!m_hasRiggedCharacter) return;
    const auto& skel = m_charModel.GetSkeleton();
    if (!skel.HasBones()) return;

    assets::AnimParams ap{};
    ap.speed       = enemy.moveSpeedNorm;
    ap.moveForward = enemy.moveForwardNorm;
    ap.moveRight   = enemy.moveRightNorm;
    ap.aimPitchRad = enemy.aimPitchRad;
    ap.aimYawRad   = 0.0f;
    ap.grounded    = true;
    ap.alert       = enemy.isAlert;
    ap.crouching   = enemy.isCrouching;
    ap.sprinting   = enemy.isSprinting;
    ap.inCover     = enemy.isInCover;
    ap.coverPeek   = enemy.coverPeek;
    ap.firing      = (enemy.fireAnimTimer > 0.0f) && !enemy.animStateMachine.IsReloading();
    ap.reloading   = false;
    ap.dead        = !enemy.health.alive;

    enemy.animStateMachine.Update(skel, dt, ap, enemy.animPose);

    const uint32_t animEvents = enemy.animStateMachine.ConsumeEvents();
    if (animEvents & assets::AnimEvent_ReloadComplete) {
        enemy.ammoInMag = enemy.magSize;
    }

    std::array<glm::mat4, assets::kMaxBones> globalMats{};
    assets::AnimationBlender::ComputeSkinningMatrices(skel, enemy.animPose, enemy.skinMatrices, &globalMats);

    // Compute world transform for character & hand-attached weapon socket
    glm::mat4 charWorld = glm::translate(glm::mat4(1.0f), enemy.position + glm::vec3{0.0f, m_charConfig.yOffset, 0.0f});
    charWorld = glm::rotate(charWorld, enemy.yaw + glm::radians(m_charConfig.yawOffsetDeg), glm::vec3{0.0f, 1.0f, 0.0f});
    charWorld = glm::scale(charWorld, glm::vec3{m_charConfig.scale});

    if (m_weaponAttachBoneIdx >= 0 && m_weaponAttachBoneIdx < static_cast<int>(skel.bones.size())) {
        const glm::mat4 worldHandSocket = BuildOrthonormalSocketMatrix(charWorld * globalMats[m_weaponAttachBoneIdx]);
        enemy.weaponWorldMatrix = worldHandSocket * m_weaponLocalOffsetMat;
        enemy.weaponMuzzleWorldPos = glm::vec3(enemy.weaponWorldMatrix * glm::vec4(m_charConfig.weaponMuzzleLocalPos, 1.0f));
    } else {
        enemy.weaponWorldMatrix = glm::translate(glm::mat4(1.0f), enemy.position + glm::vec3{0.25f, 1.32f, 0.25f});
        enemy.weaponMuzzleWorldPos = enemy.position + glm::vec3{0.25f, 1.32f, 0.25f};
    }

    // Bind the 6 enemy hitboxes directly to animated humanoid limbs (Legs, Torso, Arms, Head)
    const int boneCount = static_cast<int>(skel.bones.size());
    const glm::vec3 charFwd{std::sin(enemy.yaw), 0.0f, std::cos(enemy.yaw)};
    auto getBoneWorldPos = [&](assets::HumanoidBone slot, glm::vec3& outPos) -> bool {
        const int idx = m_charRigMap.boneIndices[static_cast<size_t>(slot)];
        if (idx < 0 || idx >= boneCount) return false;
        outPos = glm::vec3((charWorld * globalMats[idx])[3]);
        return true;
    };
    auto bindSegmentPart = [&](size_t partIdx, assets::HumanoidBone slotA, assets::HumanoidBone slotB,
                               assets::HumanoidBone fallbackB = assets::HumanoidBone::Count,
                               bool isHead = false) {
        glm::vec3 pA{0.0f}, pB{0.0f};
        const bool hasA = getBoneWorldPos(slotA, pA);
        bool hasB = getBoneWorldPos(slotB, pB);
        if (!hasB && fallbackB != assets::HumanoidBone::Count) {
            hasB = getBoneWorldPos(fallbackB, pB);
        }
        EnemyHitboxPart& part = enemy.parts[partIdx];
        if (isHead && hasB) {
            const glm::vec3 neckPos = hasA ? pA : (pB - glm::vec3{0.0f, 0.14f, 0.0f});
            glm::vec3 headUp = pB - neckPos;
            const float upLen = glm::length(headUp);
            headUp = (upLen > 1e-4f) ? (headUp / upLen) : glm::vec3{0.0f, 1.0f, 0.0f};
            part.worldCenter = pB + headUp * 0.08f;
            part.worldRotation = BuildSegmentRotationY(neckPos, pB, charFwd);
            part.hasBoneTransform = true;
        } else if (hasA && hasB) {
            part.worldCenter = (pA + pB) * 0.5f;
            part.worldRotation = BuildSegmentRotationY(pA, pB, charFwd);
            part.hasBoneTransform = true;
        } else {
            part.hasBoneTransform = false;
        }
    };

    // Part layout matches SpawnFromLevel: 0=L_Leg, 1=R_Leg, 2=Torso, 3=L_Arm, 4=R_Arm, 5=Head
    bindSegmentPart(0, assets::HumanoidBone::LeftFoot,     assets::HumanoidBone::LeftUpperLeg,  assets::HumanoidBone::LeftLowerLeg,  false);
    bindSegmentPart(1, assets::HumanoidBone::RightFoot,    assets::HumanoidBone::RightUpperLeg, assets::HumanoidBone::RightLowerLeg, false);
    bindSegmentPart(2, assets::HumanoidBone::Hips,         assets::HumanoidBone::Chest,         assets::HumanoidBone::Spine,         false);
    bindSegmentPart(3, assets::HumanoidBone::LeftHand,     assets::HumanoidBone::LeftUpperArm,  assets::HumanoidBone::LeftLowerArm,  false);
    bindSegmentPart(4, assets::HumanoidBone::RightHand,    assets::HumanoidBone::RightUpperArm, assets::HumanoidBone::RightLowerArm, false);
    bindSegmentPart(5, assets::HumanoidBone::Neck,         assets::HumanoidBone::Head,          assets::HumanoidBone::Count,         true);
}

void CombatSystem::Reset() {
    m_spawnTemplates.clear();
    m_enemies.clear();
    m_coverPoints.clear();
    m_pendingGrenadeCount = 0;
    m_activeGrenadeCount = 0;
    m_objectiveTargetCount = 0;
    m_squadEvalTimer = 0.0f;
    m_playerHealth = {100.0f, 100.0f, true, 0.0f, 0.0f, 50.0f, 100.0f};
    m_playerDamageFlash = 0.0f;
    m_hasDamageSource = false;
    m_playerNeedsRespawn = false;
}

void CombatSystem::NotifyActiveGrenades(const glm::vec3* positions, int count) {
    m_activeGrenadeCount = 0;
    if (!positions || count <= 0) return;
    m_activeGrenadeCount = std::min(count, static_cast<int>(m_activeGrenades.size()));
    for (int i = 0; i < m_activeGrenadeCount; ++i) {
        m_activeGrenades[static_cast<size_t>(i)] = positions[i];
    }
}

void CombatSystem::SetObjectiveTargets(const glm::vec3* positions, int count) {
    m_objectiveTargetCount = 0;
    if (!positions || count <= 0) return;
    m_objectiveTargetCount = std::min(count, static_cast<int>(m_objectiveTargets.size()));
    for (int i = 0; i < m_objectiveTargetCount; ++i) {
        m_objectiveTargets[static_cast<size_t>(i)] = positions[i];
    }
}

int CombatSystem::CommandMoveAgentsTo(uint32_t aiEntityId,
                                      uint8_t filterTeam,
                                      const glm::vec3& destination,
                                      bool onlyIfNotEngaged,
                                      const nav::NavMesh* navMesh) {
    int ordered = 0;
    for (EnemyAgent& agent : m_enemies) {
        if (!agent.health.alive) continue;
        if (aiEntityId != 0) {
            if (agent.entityId != aiEntityId) continue;
        } else {
            if (filterTeam == 0 && agent.team != AgentTeam::Hostile) continue;
            if (filterTeam == 1 && agent.team != AgentTeam::Friendly) continue;
        }

        const bool isEngaged = (agent.state == AiState::Engage ||
                                agent.state == AiState::MoveToCover ||
                                agent.state == AiState::InCover ||
                                agent.state == AiState::PeekAndShoot ||
                                agent.state == AiState::Flank ||
                                agent.state == AiState::EvadeGrenade ||
                                agent.isAlert ||
                                agent.timeSinceSawPlayer < 6.0f);
        if (onlyIfNotEngaged && isEngaged) {
            continue;
        }

        agent.hasScriptedMoveGoal = true;
        agent.scriptedMoveGoal = destination;
        agent.scriptedMoveOnlyIfNotEngaged = onlyIfNotEngaged;
        agent.pathCount = 0;
        agent.pathIndex = 0;
        agent.repathTimer = 0.0f;
        if (navMesh && navMesh->IsBuilt()) {
            if (navMesh->FindPath(agent.position, destination, agent.pathWaypoints.data(),
                                  static_cast<int>(agent.pathWaypoints.size()), agent.pathCount)) {
                agent.pathIndex = (agent.pathCount > 1) ? 1 : 0;
            }
        }
        agent.state = AiState::Patrol;
        agent.stateTimer = 0.0f;
        ++ordered;
    }
    return ordered;
}

void CombatSystem::BuildCoverPoints(const physics::PhysicsWorld& physics, const LevelData& level) {
    m_coverPoints.clear();
    for (const LevelEntity& e : level.entities) {
        if (!e.enabled || e.type != EntityType::CoverNode) continue;

        CoverPoint cp{};
        const glm::mat4 worldM = level.ComputeEntityWorldMatrix(e);
        cp.position = glm::vec3(worldM[3]);

        // Probe 8 horizontal directions at waist height (0.85m) to auto-detect the nearest cover obstacle
        float bestHitDist = 1.9f;
        glm::vec3 bestDir{std::sin(glm::radians(e.rotationDeg.y)), 0.0f, std::cos(glm::radians(e.rotationDeg.y))};
        if (glm::length(bestDir) < 1e-4f) bestDir = {0.0f, 0.0f, 1.0f};
        bool foundWall = false;

        for (int i = 0; i < 8; ++i) {
            const float ang = static_cast<float>(i) * (6.28318530f / 8.0f);
            const glm::vec3 dir{std::sin(ang), 0.0f, std::cos(ang)};
            const auto hit = physics.Raycast(cp.position + glm::vec3{0.0f, 0.85f, 0.0f}, dir, 1.85f, false);
            if (hit.hit && hit.distance < bestHitDist) {
                bestHitDist = hit.distance;
                bestDir = dir;
                foundWall = true;
            }
        }
        cp.coverNormal = glm::normalize(bestDir);

        // Distinguish low cover (waist blocked, head clear -> pop up to shoot) vs high cover (peek left/right)
        if (foundWall) {
            const auto headHit = physics.Raycast(cp.position + glm::vec3{0.0f, 1.58f, 0.0f}, cp.coverNormal, bestHitDist + 0.55f, false);
            cp.isLowCover = !headHit.hit;
        } else {
            cp.isLowCover = true;
        }

        // Probe left/right corner peek clearances perpendicular to coverNormal (try 0.80m then 1.25m for wider pillars)
        const glm::vec3 rightDir = glm::normalize(glm::vec3{cp.coverNormal.z, 0.0f, -cp.coverNormal.x});
        cp.canPeekLeft = false;
        cp.canPeekRight = false;
        for (float dist : {0.80f, 1.25f}) {
            if (!cp.canPeekLeft) {
                const bool stepClear = !physics.Raycast(cp.position + glm::vec3{0.0f, 1.0f, 0.0f}, -rightDir, dist + 0.10f, false).hit;
                const glm::vec3 orig = cp.position - rightDir * dist + glm::vec3{0.0f, 1.45f, 0.0f};
                if (stepClear && !physics.Raycast(orig, cp.coverNormal, 2.2f, false).hit) {
                    cp.canPeekLeft = true;
                    cp.peekLeftDist = dist;
                }
            }
            if (!cp.canPeekRight) {
                const bool stepClear = !physics.Raycast(cp.position + glm::vec3{0.0f, 1.0f, 0.0f}, rightDir, dist + 0.10f, false).hit;
                const glm::vec3 orig = cp.position + rightDir * dist + glm::vec3{0.0f, 1.45f, 0.0f};
                if (stepClear && !physics.Raycast(orig, cp.coverNormal, 2.2f, false).hit) {
                    cp.canPeekRight = true;
                    cp.peekRightDist = dist;
                }
            }
        }

        m_coverPoints.push_back(cp);
    }
    FPS_LOG_INFO("Built %zu tactical CoverPoints with geometry probing.", m_coverPoints.size());
}

void CombatSystem::ReserveCover(EnemyAgent& enemy, int coverIdx) {
    ReleaseCover(enemy);
    if (coverIdx >= 0 && coverIdx < static_cast<int>(m_coverPoints.size())) {
        m_coverPoints[static_cast<size_t>(coverIdx)].occupantEntityId = enemy.entityId;
        enemy.reservedCoverIdx = coverIdx;
    }
}

void CombatSystem::ReleaseCover(EnemyAgent& enemy) {
    if (enemy.reservedCoverIdx >= 0 && enemy.reservedCoverIdx < static_cast<int>(m_coverPoints.size())) {
        auto& cp = m_coverPoints[static_cast<size_t>(enemy.reservedCoverIdx)];
        if (cp.occupantEntityId == enemy.entityId) {
            cp.occupantEntityId = 0;
        }
    }
    enemy.reservedCoverIdx = -1;
}

int CombatSystem::FindBestCoverIndex(const physics::PhysicsWorld& physics,
                                     const EnemyAgent& enemy,
                                     const glm::vec3& threatPos,
                                     bool wantFlank) const {
    if (m_coverPoints.empty()) return -1;

    int bestIdx = -1;
    float bestScore = -1e9f;

    const glm::vec3 enemyToThreat = threatPos - enemy.position;
    const float curThreatDist = std::max(0.5f, glm::length(glm::vec2{enemyToThreat.x, enemyToThreat.z}));
    const glm::vec2 curThreatDir = glm::vec2{enemyToThreat.x, enemyToThreat.z} / curThreatDist;

    for (int i = 0; i < static_cast<int>(m_coverPoints.size()); ++i) {
        const CoverPoint& cp = m_coverPoints[static_cast<size_t>(i)];
        if (cp.occupantEntityId != 0 && cp.occupantEntityId != enemy.entityId) continue;
        if (cp.compromisedTimer > 0.0f) continue;

        const glm::vec3 toThreat = threatPos - (cp.position + glm::vec3{0.0f, 0.78f, 0.0f});
        const float distThreat = glm::length(toThreat);
        if (distThreat < 3.2f || distThreat > std::max(10.0f, m_charConfig.sightRange * 1.2f)) continue;

        const float distTravel = glm::length(cp.position - enemy.position);
        if (distTravel > 32.0f) continue;

        float score = 0.0f;

        // 1. True crouch-height protection test against threatPos (0.78m crouched eye height)
        const auto crouchLos = physics.Raycast(cp.position + glm::vec3{0.0f, 0.78f, 0.0f},
                                               toThreat / distThreat, distThreat - 0.35f, false);
        const bool protectsCrouched = crouchLos.hit;
        if (protectsCrouched) {
            score += 60.0f;
        } else {
            score -= 45.0f; // Exposed at crouch height
        }

        // 2. Peek-and-shoot viability check (can enemy shoot back from this cover?)
        bool canShootFromCover = false;
        if (cp.isLowCover) {
            const glm::vec3 standEye = cp.position + glm::vec3{0.0f, 1.58f, 0.0f};
            const glm::vec3 d = threatPos - standEye;
            const float dl = glm::length(d);
            if (dl > 0.5f && !physics.Raycast(standEye, d / dl, dl - 0.35f, false).hit) {
                canShootFromCover = true;
            }
        } else {
            const glm::vec3 rightDir = glm::normalize(glm::vec3{cp.coverNormal.z, 0.0f, -cp.coverNormal.x});
            const float sides[2] = {-cp.peekLeftDist, cp.peekRightDist};
            for (int si = 0; si < 2; ++si) {
                if (si == 0 && !cp.canPeekLeft) continue;
                if (si == 1 && !cp.canPeekRight) continue;
                const glm::vec3 peekEye = cp.position + rightDir * sides[si] + glm::vec3{0.0f, 1.48f, 0.0f};
                const glm::vec3 d = threatPos - peekEye;
                const float dl = glm::length(d);
                if (dl > 0.5f && !physics.Raycast(peekEye, d / dl, dl - 0.35f, false).hit) {
                    canShootFromCover = true;
                    break;
                }
            }
        }
        if (canShootFromCover) score += 26.0f;

        // 3. Preferred combat range band
        if (distThreat >= m_charConfig.preferredRangeMin && distThreat <= m_charConfig.preferredRangeMax) {
            score += 18.0f;
        } else if (distThreat < m_charConfig.preferredRangeMin) {
            score -= (m_charConfig.preferredRangeMin - distThreat) * 4.5f;
        } else {
            score -= (distThreat - m_charConfig.preferredRangeMax) * 1.5f;
        }

        // 4. Travel distance penalty (prefer nearer cover)
        score -= distTravel * 1.6f;

        // 5. Flanking bonus: reward cover points at a wide lateral angle to threat (different from current cover)
        if (wantFlank) {
            if (i == enemy.reservedCoverIdx) {
                score -= 40.0f;
            } else {
                const glm::vec2 cpToThreat = glm::normalize(glm::vec2{threatPos.x - cp.position.x, threatPos.z - cp.position.z});
                const float angleCos = glm::dot(curThreatDir, cpToThreat);
                // Ideal flank angle ~45..100 deg -> low dot product
                score += (1.0f - angleCos) * 24.0f;
            }
        }

        if (score > bestScore) {
            bestScore = score;
            bestIdx = i;
        }
    }

    // Reject if the best available cover is completely exposed and bad
    return (bestScore > -10.0f) ? bestIdx : -1;
}

void CombatSystem::AlertSquadNear(const glm::vec3& origin, const glm::vec3& targetPos, uint32_t sourceEntityId, AgentTeam team) {
    const float r = std::max(1.0f, m_charConfig.squadAlertRadius);
    for (EnemyAgent& ally : m_enemies) {
        if (!ally.health.alive || ally.entityId == sourceEntityId || ally.team != team) continue;
        if (glm::length(ally.position - origin) <= r) {
            ally.lastKnownPlayerPos = targetPos;
            ally.hasSeenPlayer = true;
            ally.timeSinceSawPlayer = std::min(ally.timeSinceSawPlayer, 1.0f);
            ally.isAlert = true;
        }
    }
}

void CombatSystem::UpdateSquadTactics(const glm::vec3& playerEyePos) {
    // Assign Suppressor / Flanker / Overwatch roles per team among active alert agents
    for (int t = 0; t < 2; ++t) {
        const AgentTeam team = static_cast<AgentTeam>(t);
        int flankersAssigned = 0;
        int suppressorsAssigned = 0;

        // First pass: Heavies and Snipers get natural roles
        for (EnemyAgent& a : m_enemies) {
            if (!a.health.alive || a.team != team) continue;
            if (!a.isAlert) {
                a.squadRole = SquadRole::None;
                continue;
            }
            if (a.archetype == EnemyArchetype::Heavy || a.behavior == EnemyBehaviorType::StandAndShoot) {
                a.squadRole = SquadRole::Suppressor;
                ++suppressorsAssigned;
            } else if (a.archetype == EnemyArchetype::Sniper) {
                a.squadRole = SquadRole::Overwatch;
            } else {
                a.squadRole = SquadRole::None;
            }
        }

        // Second pass: Riflemen & Rushers split between Suppressor and Flanker (up to 2 flankers per team)
        for (EnemyAgent& a : m_enemies) {
            if (!a.health.alive || a.team != team || !a.isAlert || a.squadRole != SquadRole::None) continue;
            const float distToThreat = glm::length(a.lastKnownPlayerPos - a.position);
            if (a.archetype == EnemyArchetype::Rusher && flankersAssigned < 2) {
                a.squadRole = SquadRole::Flanker;
                ++flankersAssigned;
            } else if (suppressorsAssigned == 0) {
                a.squadRole = SquadRole::Suppressor;
                ++suppressorsAssigned;
            } else if (flankersAssigned < 2 && distToThreat > 6.5f && a.behavior != EnemyBehaviorType::StandAndShoot) {
                a.squadRole = SquadRole::Flanker;
                ++flankersAssigned;
            } else {
                a.squadRole = SquadRole::Suppressor;
                ++suppressorsAssigned;
            }
        }
        (void)playerEyePos;
    }
}

void CombatSystem::NotifyPlayerShot(const glm::vec3& origin, const glm::vec3& impactPos, bool isSuppressed) {
    const glm::vec3 seg = impactPos - origin;
    const float segLenSq = glm::dot(seg, seg);
    const float hearRadius = isSuppressed ? 5.5f : (m_charConfig.sightRange * 0.9f);

    for (EnemyAgent& enemy : m_enemies) {
        if (!enemy.health.alive || enemy.team != AgentTeam::Hostile) continue;
        const glm::vec3 center = enemy.position + glm::vec3{0.0f, 1.15f, 0.0f};
        const float distToImpact = glm::length(center - impactPos);

        float distToRay = distToImpact;
        if (segLenSq > 1e-4f) {
            const float t = std::clamp(glm::dot(center - origin, seg) / segLenSq, 0.0f, 1.0f);
            const glm::vec3 closest = origin + seg * t;
            distToRay = glm::length(center - closest);
        }

        // Near-miss suppression & gunfire alertness (suppressed weapons dramatically shrink hearing radius)
        if (distToImpact < (isSuppressed ? 2.6f : 4.2f) || distToRay < (isSuppressed ? 1.3f : 2.2f)) {
            enemy.suppression = std::min(1.0f, enemy.suppression + (isSuppressed ? 0.18f : 0.32f));
            enemy.lastKnownPlayerPos = origin;
            enemy.hasSeenPlayer = true;
            enemy.timeSinceSawPlayer = 0.0f;
            enemy.isAlert = true;
        } else if (glm::length(enemy.position - origin) < hearRadius) {
            // Heard gunfire nearby -> become alert toward shooter
            enemy.lastKnownPlayerPos = origin;
            enemy.hasSeenPlayer = true;
            enemy.timeSinceSawPlayer = std::min(enemy.timeSinceSawPlayer, 2.0f);
            enemy.isAlert = true;
        }
    }
}

void CombatSystem::FireSingleEnemyRound(physics::PhysicsWorld& physics,
                                        core::EventBus& bus,
                                        EnemyAgent& enemy,
                                        const glm::vec3& targetEyePos,
                                        int targetAgentIdx) {
    if (enemy.ammoInMag <= 0) {
        enemy.animStateMachine.TriggerReload();
        enemy.burstShotsRemaining = 0;
        return;
    }

    --enemy.ammoInMag;
    enemy.fireAnimTimer = 0.28f;

    const EnemyArchetypePreset& preset = GetArchetypePreset(enemy.archetype);
    const glm::vec3 muzzle = m_hasRiggedCharacter
        ? enemy.weaponMuzzleWorldPos
        : (enemy.position + glm::vec3{0.25f, 1.32f, 0.25f});
    const glm::vec3 toTarget = targetEyePos - muzzle;
    const float dist = glm::length(toTarget);
    if (dist < 0.1f) return;

    const float sp = std::max(0.0f, (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.shotSpread : preset.shotSpread);
    float diffHitMult = 1.0f;
    float diffDmgMult = 1.0f;
    if (enemy.team == AgentTeam::Hostile) {
        if (m_difficulty == DifficultyPreset::Recruit) { diffHitMult = 0.78f; diffDmgMult = 0.65f; }
        else if (m_difficulty == DifficultyPreset::Veteran) { diffHitMult = 1.25f; diffDmgMult = 1.45f; }
    }
    const float baseHitChance = ((enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.hitChance : preset.hitChance) * diffHitMult;
    const float perPelletDmg = std::max(0.0f, ((enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.damagePerShot : preset.damagePerShot) * diffDmgMult);
    const int pellets = std::max(1, preset.pelletsPerShot);
    const glm::vec3 baseDir = toTarget / dist;

    for (int pIdx = 0; pIdx < pellets; ++pIdx) {
        const glm::vec3 jitter{NextRandom(-sp, sp), NextRandom(-sp * 0.65f, sp * 0.65f), NextRandom(-sp, sp)};
        const glm::vec3 shotDir = glm::normalize(baseDir + jitter);

        const physics::RaycastHit wallHit = physics.Raycast(muzzle, shotDir, dist, false);
        const float effHitChance = std::clamp(baseHitChance * (1.0f - enemy.suppression * 0.35f), 0.05f, 1.0f);
        const bool hitTarget = !wallHit.hit && (NextRandom(0.0f, 1.0f) < effHitChance);
        const glm::vec3 endPt = wallHit.hit ? wallHit.point : (targetEyePos + jitter * 3.5f);

        bus.Publish(core::WeaponFiredEvent{
            .soundKind = (enemy.archetype == EnemyArchetype::Sniper) ? core::WeaponSoundKind::Sniper : core::WeaponSoundKind::Enemy,
            .origin = muzzle,
            .direction = shotDir,
            .hitPoint = endPt,
            .hasHitPoint = true,
            .isPlayer = false
        });

        if (hitTarget) {
            if (targetAgentIdx >= 0 && targetAgentIdx < static_cast<int>(m_enemies.size())) {
                // AI-vs-AI combat hit
                EnemyAgent& victim = m_enemies[static_cast<size_t>(targetAgentIdx)];
                if (victim.health.alive && victim.team != enemy.team) {
                    ApplyEnemyHit(physics, bus, victim.entityId, physics::HitboxZone::Torso, perPelletDmg,
                                  targetEyePos, -shotDir, enemy.team, false);
                }
            } else if (enemy.team == AgentTeam::Hostile && m_playerHealth.alive) {
                ApplyDamageToPlayer(bus, perPelletDmg, enemy.position + glm::vec3{0.0f, 1.4f, 0.0f}, targetEyePos);
            }
        }
    }

    if (enemy.ammoInMag <= 0) {
        enemy.animStateMachine.TriggerReload();
        enemy.burstShotsRemaining = 0;
    }
}

void CombatSystem::SpawnAgentFromTemplate(physics::PhysicsWorld& physics, const SpawnPointTemplate& tpl) {
    EnemyAgent agent{};
    agent.entityId = tpl.entityId;
    agent.spawnPos = tpl.worldPos;
    agent.position = tpl.worldPos;
    agent.patrolOffset = {(tpl.idx % 2 == 0) ? 2.4f : -2.4f, 0.0f, 0.0f};
    agent.patrolPhase = static_cast<float>(tpl.idx) * 1.4f;
    agent.strafeDir = (tpl.idx % 2 == 0) ? 1.0f : -1.0f;
    agent.behavior = tpl.behavior;
    agent.archetype = tpl.archetype;
    agent.team = tpl.team;
    agent.variantId = tpl.variantId;
    agent.spawnMode = tpl.spawnMode;
    agent.spawnIntervalSec = std::max(0.5f, tpl.spawnIntervalSec);
    agent.maxSpawnCount = std::max(0, tpl.maxSpawnCount);
    agent.totalSpawnsDone = 1;
    agent.state = (agent.behavior == EnemyBehaviorType::Searcher) ? AiState::Patrol : AiState::Idle;
    ApplyArchetypeToAgent(agent, 1.0f);
    agent.magSize = std::max(1, m_charConfig.magSize);
    agent.ammoInMag = agent.magSize;
    agent.fireCooldown = std::max(0.15f, GetArchetypePreset(agent.archetype).fireCooldownMin) + static_cast<float>(tpl.idx) * 0.35f;

    struct PartSpec {
        glm::vec3 offset;
        glm::vec3 size;
        physics::HitboxZone zone;
        glm::vec4 tint;
    };
    const glm::vec4 torsoTint = (agent.team == AgentTeam::Friendly)
        ? glm::vec4{0.20f, 0.54f, 0.96f, 1.0f}
        : glm::vec4{0.26f, 0.56f, 0.82f, 1.0f};
    const glm::vec4 headTint = (agent.team == AgentTeam::Friendly)
        ? glm::vec4{0.28f, 0.72f, 1.0f, 1.0f}
        : glm::vec4{0.86f, 0.26f, 0.24f, 1.0f};
    const PartSpec specs[6] = {
        {{-0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
        {{ 0.14f, 0.42f, 0.0f}, {0.18f, 0.84f, 0.20f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
        {{ 0.0f,  1.15f, 0.0f}, {0.50f, 0.62f, 0.26f}, physics::HitboxZone::Torso, torsoTint},
        {{-0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
        {{ 0.36f, 1.12f, 0.0f}, {0.16f, 0.58f, 0.18f}, physics::HitboxZone::Limb,  {0.34f, 0.44f, 0.56f, 1.0f}},
        {{ 0.0f,  1.62f, 0.0f}, {0.26f, 0.28f, 0.26f}, physics::HitboxZone::Head,  headTint}
    };

    const float scaleMult = GetArchetypePreset(agent.archetype).scaleMult;
    for (size_t i = 0; i < 6; ++i) {
        EnemyHitboxPart& p = agent.parts[i];
        p.localOffset = specs[i].offset * scaleMult;
        p.size = specs[i].size * scaleMult;
        p.zone = specs[i].zone;
        p.baseTint = specs[i].tint;
        p.bodyId = physics.CreateHitboxBox(agent.position + p.localOffset, p.size, agent.entityId, p.zone);
    }

    m_enemies.push_back(agent);
    if (m_hasRiggedCharacter) {
        InitializeEnemyAnimation(m_enemies.back());
    }
}

void CombatSystem::SpawnFromLevel(physics::PhysicsWorld& physics, const LevelData& level) {
    Reset();
    if (!m_archetypesInitialized) {
        InitDefaultArchetypePresets();
    }
    BuildCoverPoints(physics, level);

    int idx = 0;
    for (const LevelEntity& e : level.entities) {
        if (!e.enabled || e.type != EntityType::EnemySpawn) {
            continue;
        }

        SpawnPointTemplate tpl;
        tpl.entityId = e.id;
        tpl.worldPos = glm::vec3(level.ComputeEntityWorldMatrix(e)[3]);
        tpl.behavior = e.enemyBehavior;
        tpl.archetype = e.enemyArchetype;
        tpl.team = e.agentTeam;
        tpl.variantId = e.enemyVariantId;
        tpl.spawnMode = e.spawnMode;
        tpl.spawnIntervalSec = e.spawnIntervalSec;
        tpl.maxSpawnCount = e.maxSpawnCount;
        tpl.idx = idx;
        m_spawnTemplates.push_back(tpl);

        // OneTime and Continuous spawn immediately on level load; OnEvent waits for an Action List trigger
        if (tpl.spawnMode != SpawnMode::OnEvent) {
            SpawnAgentFromTemplate(physics, tpl);
        }
        ++idx;
    }

    physics.OptimizeBroadPhase();
}

int CombatSystem::SpawnEnemiesFromEvent(physics::PhysicsWorld& physics, uint32_t spawnEntityId, uint8_t filterTeam) {
    int spawned = 0;
    bool addedNewBodies = false;
    for (const SpawnPointTemplate& tpl : m_spawnTemplates) {
        if (spawnEntityId != 0) {
            if (tpl.entityId != spawnEntityId) continue;
        } else {
            if (tpl.spawnMode != SpawnMode::OnEvent) continue;
            if (filterTeam == 0 && tpl.team != AgentTeam::Hostile) continue;
            if (filterTeam == 1 && tpl.team != AgentTeam::Friendly) continue;
        }

        // Reuse dead agent slot for this spawn point if present; otherwise create a fresh agent
        EnemyAgent* existing = nullptr;
        for (EnemyAgent& a : m_enemies) {
            if (a.entityId == tpl.entityId) { existing = &a; break; }
        }
        if (existing) {
            if (!existing->health.alive) {
                ReleaseCover(*existing);
                existing->health.alive = true;
                ApplyArchetypeToAgent(*existing, 1.0f);
                existing->position = tpl.worldPos;
                existing->spawnPos = tpl.worldPos;
                existing->state = (existing->behavior == EnemyBehaviorType::Searcher) ? AiState::Patrol : AiState::Idle;
                existing->hasScriptedMoveGoal = false;
                existing->pathCount = 0;
                existing->pathIndex = 0;
                existing->isAlert = false;
                existing->hasSeenPlayer = false;
                existing->timeSinceSawPlayer = 999.0f;
                existing->deathAnimTimer = 0.0f;
                existing->fireAnimTimer = 0.0f;
                existing->totalSpawnsDone += 1;
                SyncEnemyHitboxes(physics, *existing);
                SetEnemyHitboxesEnabled(physics, *existing, true);
                if (m_hasRiggedCharacter) {
                    InitializeEnemyAnimation(*existing);
                }
                ++spawned;
            }
        } else {
            SpawnAgentFromTemplate(physics, tpl);
            addedNewBodies = true;
            ++spawned;
        }
    }
    if (addedNewBodies) {
        physics.OptimizeBroadPhase();
    }
    FPS_LOG_INFO("[SPAWN EVENT] spawnEntityId=%u filterTeam=%u -> spawned %d agent(s)", spawnEntityId, static_cast<unsigned>(filterTeam), spawned);
    return spawned;
}

uint32_t CombatSystem::SpawnWaveEnemyFromPoint(physics::PhysicsWorld& physics,
                                               uint32_t spawnEntityId,
                                               uint32_t waveManagerEntityId) {
    const SpawnPointTemplate* chosen = nullptr;
    for (const SpawnPointTemplate& tpl : m_spawnTemplates) {
        if (spawnEntityId != 0) {
            if (tpl.entityId == spawnEntityId) { chosen = &tpl; break; }
        } else if (tpl.team == AgentTeam::Hostile) {
            chosen = &tpl;
            break;
        }
    }
    if (!chosen) return 0;

    SpawnPointTemplate instTpl = *chosen;
    instTpl.entityId = m_nextWaveAgentId++;
    instTpl.spawnMode = SpawnMode::OneTime; // Wave manager controls respawns
    SpawnAgentFromTemplate(physics, instTpl);
    if (!m_enemies.empty()) {
        EnemyAgent& a = m_enemies.back();
        a.waveManagerId = waveManagerEntityId;
        a.isAlert = true;
        physics.OptimizeBroadPhase();
        FPS_LOG_INFO("[WAVE] Spawned wave agent #%u from point #%u (WaveManager #%u)",
                     a.entityId, spawnEntityId, waveManagerEntityId);
        return a.entityId;
    }
    return 0;
}

int CombatSystem::GetAliveEnemyCount() const {
    int alive = 0;
    for (const EnemyAgent& e : m_enemies) {
        if (e.health.alive && e.team == AgentTeam::Hostile) ++alive;
    }
    return alive;
}

int CombatSystem::GetAliveFriendlyCount() const {
    int alive = 0;
    for (const EnemyAgent& e : m_enemies) {
        if (e.health.alive && e.team == AgentTeam::Friendly) ++alive;
    }
    return alive;
}

bool CombatSystem::IsAliveHostile(uint32_t entityId) const {
    if (entityId == 0) return false;
    for (const EnemyAgent& e : m_enemies) {
        if (e.entityId == entityId) {
            return e.health.alive && e.team == AgentTeam::Hostile;
        }
    }
    return false;
}

void CombatSystem::StartWave(physics::PhysicsWorld& physics, int waveNumber) {
    const float hpScale = 1.0f + std::max(0, waveNumber - 1) * 0.15f;
    int hostilesSpawned = 0;
    for (EnemyAgent& enemy : m_enemies) {
        ReleaseCover(enemy);
        enemy.health.alive = true;
        ApplyArchetypeToAgent(enemy, (enemy.team == AgentTeam::Hostile) ? hpScale : 1.0f);
        enemy.position = enemy.spawnPos;
        enemy.state = (enemy.behavior == EnemyBehaviorType::Searcher) ? AiState::Patrol : AiState::Idle;
        enemy.searchScanTimer = 0.0f;
        enemy.reachedSearchPos = false;
        enemy.pathCount = 0;
        enemy.pathIndex = 0;
        enemy.repathTimer = 0.0f;
        enemy.fireCooldown = 1.0f;
        enemy.fireAnimTimer = 0.0f;
        enemy.deathAnimTimer = 0.0f;
        enemy.moveSpeedNorm = 0.0f;
        enemy.moveForwardNorm = 0.0f;
        enemy.moveRightNorm = 0.0f;
        enemy.aimPitchRad = 0.0f;
        enemy.isAlert = true;
        enemy.isCrouching = false;
        enemy.isSprinting = false;
        enemy.isInCover = false;
        enemy.coverPeek = assets::CoverPeekDir::None;
        enemy.magSize = std::max(1, m_charConfig.magSize);
        enemy.ammoInMag = enemy.magSize;
        enemy.burstShotsRemaining = 0;
        enemy.suppression = 0.0f;
        enemy.hasSeenPlayer = false;
        enemy.isMeleeRushing = false;
        enemy.meleeCooldown = 0.0f;
        enemy.timeSinceSawPlayer = 999.0f;
        enemy.peekCycleCount = 0;
        enemy.grenadeCooldown = NextRandom(5.0f, 9.0f);
        SyncEnemyHitboxes(physics, enemy);
        SetEnemyHitboxesEnabled(physics, enemy, true);
        if (m_hasRiggedCharacter) {
            InitializeEnemyAnimation(enemy);
        }
        if (enemy.team == AgentTeam::Hostile) ++hostilesSpawned;
    }
    FPS_LOG_INFO("[WAVE %d] Spawned %d hostiles (HP scale %.2fx)", waveNumber, hostilesSpawned, hpScale);
}

void CombatSystem::SyncEnemyHitboxes(physics::PhysicsWorld& physics, const EnemyAgent& enemy) {
    const float yScale = enemy.isCrouching ? 0.68f : 1.0f;
    for (const EnemyHitboxPart& p : enemy.parts) {
        if (m_hasRiggedCharacter && p.hasBoneTransform) {
            physics.MoveBodyTransform(p.bodyId, p.worldCenter, p.worldRotation);
        } else {
            glm::vec3 offset = p.localOffset;
            offset.y *= yScale;
            physics.MoveBodyPosition(p.bodyId, enemy.position + offset);
        }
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
                                 const glm::vec3& hitNormal,
                                 AgentTeam attackerTeam,
                                 bool attackerIsPlayer) {
    for (EnemyAgent& enemy : m_enemies) {
        if (enemy.entityId != entityId || !enemy.health.alive) {
            continue;
        }

        // Friendly-fire protection (by default player & allies cannot damage Friendly squadmates)
        if (!m_friendlyFire && attackerTeam == enemy.team) {
            return false;
        }

        // Brief i-frames while sliding into cover
        if (enemy.slideTimer > 0.0f && enemy.slideIFramesTimer > 0.0f) {
            return false;
        }

        for (EnemyHitboxPart& p : enemy.parts) {
            if (p.zone == zone) {
                p.hitFlashTimer = 0.20f;
            }
        }

        // Armored archetypes (e.g. Heavy) absorb 75% damage into armor until depleted
        bool hitArmor = false;
        float hpDamage = damage;
        if (enemy.armor > 0.0f && zone != physics::HitboxZone::Head) {
            hitArmor = true;
            const float absorb = std::min(enemy.armor, damage * 0.75f);
            enemy.armor = std::max(0.0f, enemy.armor - absorb);
            hpDamage = std::max(0.0f, damage - absorb);
        }

        enemy.health.health = std::max(0.0f, enemy.health.health - hpDamage);
        enemy.health.timeSinceDamaged = 0.0f;
        enemy.suppression = std::min(1.0f, enemy.suppression + (hitArmor ? 0.20f : 0.45f));
        enemy.isAlert = true;
        enemy.hasSeenPlayer = true;
        enemy.timeSinceSawPlayer = 0.0f;
        if (enemy.state == AiState::Idle || enemy.state == AiState::Patrol) {
            enemy.state = (enemy.behavior == EnemyBehaviorType::Searcher) ? AiState::Search : AiState::Engage;
            enemy.coverSearchCooldown = 0.0f;
        } else if (enemy.state == AiState::PeekAndShoot && enemy.suppression >= m_charConfig.suppressionThreshold) {
            // Duck back behind cover when hit while peeking!
            enemy.state = AiState::InCover;
            enemy.burstShotsRemaining = 0;
            enemy.coverHideTimer = NextRandom(m_charConfig.coverHideMin, m_charConfig.coverHideMax);
        }

        const bool killed = (enemy.health.health <= 0.0f);

        if (attackerIsPlayer) {
            bus.Publish(core::HitConfirmedEvent{
                .entityId = entityId,
                .zone = zone,
                .surfaceType = hitArmor ? physics::SurfaceType::Metal : physics::SurfaceType::Flesh,
                .damage = damage,
                .hitPoint = hitPoint,
                .hitNormal = hitNormal,
                .isHitbox = true,
                .isHeadshot = (zone == physics::HitboxZone::Head),
                .isKill = killed
            });
        }

        bus.Publish(core::EntityDamagedEvent{
            .entityId = entityId,
            .damage = damage,
            .remainingHealth = enemy.health.health,
            .maxHealth = enemy.health.maxHealth,
            .isPlayer = false,
            .worldPosition = hitPoint
        });

        if (killed) {
            ReleaseCover(enemy);
            enemy.health.alive = false;
            enemy.sniperLaserActive = false;
            enemy.sniperChargeTimer = 0.0f;
            enemy.health.respawnTimer = (enemy.spawnMode == SpawnMode::Continuous)
                ? std::max(0.5f, enemy.spawnIntervalSec)
                : std::max(0.5f, m_charConfig.respawnDelay);
            enemy.deathAnimTimer = std::max(0.0f, m_charConfig.deathAnimDuration);
            enemy.fireAnimTimer = 0.0f;
            enemy.moveSpeedNorm = 0.0f;
            enemy.moveForwardNorm = 0.0f;
            enemy.moveRightNorm = 0.0f;
            enemy.isCrouching = false;
            enemy.isSprinting = false;
            enemy.isInCover = false;
            enemy.coverPeek = assets::CoverPeekDir::None;
            const int deathVar = static_cast<int>((enemy.entityId + (zone == physics::HitboxZone::Head ? 1u : 0u)) & 1u);
            enemy.animStateMachine.TriggerDeath(deathVar);
            SetEnemyHitboxesEnabled(physics, enemy, false);

            bus.Publish(core::EntityKilledEvent{
                .entityId = entityId,
                .position = enemy.position,
                .isPlayer = false,
                .isFriendly = (enemy.team == AgentTeam::Friendly),
                .killedByAlly = (!attackerIsPlayer && attackerTeam == AgentTeam::Friendly)
            });
            FPS_LOG_INFO("[KILL] %s #%u (%s) eliminated (%s)!",
                         GetAgentTeamName(enemy.team), entityId, GetEnemyArchetypeName(enemy.archetype),
                         physics::GetHitboxZoneName(zone));
        } else if (m_hasRiggedCharacter) {
            // Directional hit-react flinch relative to enemy's right vector
            const glm::vec3 rightVec{std::cos(enemy.yaw), 0.0f, -std::sin(enemy.yaw)};
            const glm::vec3 relHit = hitPoint - enemy.position;
            const float sideDot = glm::dot(glm::vec3{relHit.x, 0.0f, relHit.z}, rightVec);
            const int hitDir = (sideDot > 0.14f) ? 1 : (sideDot < -0.14f ? -1 : 0);
            enemy.animStateMachine.TriggerHitReact(hitDir);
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
    // Player health regen & damage vignette fade (scaled by DifficultyPreset)
    m_playerDamageFlash = std::max(0.0f, m_playerDamageFlash - fixedDt * 2.8f);
    m_playerHealth.timeSinceDamaged += fixedDt;
    float regenDelay = 3.5f;
    float regenRate = 18.0f;
    if (m_difficulty == DifficultyPreset::Recruit)      { regenDelay = 2.5f; regenRate = 24.0f; }
    else if (m_difficulty == DifficultyPreset::Veteran) { regenDelay = 6.5f; regenRate = 8.0f; }
    if (m_playerHealth.alive && m_playerHealth.health < m_playerHealth.maxHealth && m_playerHealth.timeSinceDamaged > regenDelay) {
        m_playerHealth.health = std::min(m_playerHealth.maxHealth, m_playerHealth.health + regenRate * fixedDt);
    }

    // Tick compromised cover cooldowns
    for (CoverPoint& cp : m_coverPoints) {
        if (cp.compromisedTimer > 0.0f) {
            cp.compromisedTimer = std::max(0.0f, cp.compromisedTimer - fixedDt);
        }
    }

    // 4 Hz Squad Coordinator (assigns Suppressor / Flanker / Overwatch roles per faction)
    m_squadEvalTimer -= fixedDt;
    if (m_squadEvalTimer <= 0.0f) {
        m_squadEvalTimer = 0.25f;
        UpdateSquadTactics(playerEyePos);
    }

    const bool useNav = (navMesh != nullptr && navMesh->IsBuilt());
    const float hideMin = std::max(0.35f, m_charConfig.coverHideMin);
    const float hideMax = std::max(hideMin, m_charConfig.coverHideMax);
    const float peekMin = std::max(0.45f, m_charConfig.coverPeekMin);
    const float peekMax = std::max(peekMin, m_charConfig.coverPeekMax);

    for (size_t ei = 0; ei < m_enemies.size(); ++ei) {
        EnemyAgent& enemy = m_enemies[ei];
        const EnemyArchetypePreset& preset = GetArchetypePreset(enemy.archetype);
        const float effSightRange   = std::max(2.0f, (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.sightRange : preset.sightRange);
        const float effPatrolSpeed  = m_charConfig.patrolSpeed * preset.speedMult;
        const float effEngageSpeed  = m_charConfig.engageSpeed * preset.speedMult;
        const float effCoverSpeed   = m_charConfig.coverSpeed * preset.speedMult;
        const float effPrefMin      = (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.preferredRangeMin : preset.preferredRangeMin;
        const int burstLo           = std::max(1, (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.burstMin : preset.burstMin);
        const int burstHi           = std::max(burstLo, (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.burstMax : preset.burstMax);
        const float effBurstInt     = std::max(0.06f, (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.burstShotInterval : preset.burstInterval);
        const float effCdMin        = std::max(0.15f, (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.fireCooldownMin : preset.fireCooldownMin);
        const float effCdMax        = std::max(effCdMin, (enemy.archetype == EnemyArchetype::Rifleman) ? m_charConfig.fireCooldownMax : preset.fireCooldownMax);
        enemy.sniperLaserActive     = false;
        for (EnemyHitboxPart& p : enemy.parts) {
            if (p.hitFlashTimer > 0.0f) {
                p.hitFlashTimer = std::max(0.0f, p.hitFlashTimer - fixedDt);
            }
        }

        if (!enemy.health.alive) {
            if (enemy.deathAnimTimer > 0.0f) {
                enemy.deathAnimTimer = std::max(0.0f, enemy.deathAnimTimer - fixedDt);
                UpdateEnemyAnimation(enemy, fixedDt);
            }
            const bool continuousEligible = (enemy.spawnMode == SpawnMode::Continuous) &&
                (enemy.maxSpawnCount == 0 || enemy.totalSpawnsDone < enemy.maxSpawnCount);
            const bool shouldRespawn = continuousEligible || (m_autoRespawn && enemy.spawnMode == SpawnMode::OneTime);
            if (shouldRespawn) {
                enemy.health.respawnTimer -= fixedDt;
                if (enemy.health.respawnTimer <= 0.0f) {
                    ReleaseCover(enemy);
                    enemy.health.alive = true;
                    enemy.totalSpawnsDone += 1;
                    ApplyArchetypeToAgent(enemy, 1.0f);
                    enemy.position = enemy.spawnPos;
                    enemy.state = (enemy.behavior == EnemyBehaviorType::Searcher) ? AiState::Patrol : AiState::Idle;
                    enemy.searchScanTimer = 0.0f;
                    enemy.reachedSearchPos = false;
                    enemy.pathCount = 0;
                    enemy.pathIndex = 0;
                    enemy.repathTimer = 0.0f;
                    enemy.fireCooldown = 1.2f;
                    enemy.fireAnimTimer = 0.0f;
                    enemy.deathAnimTimer = 0.0f;
                    enemy.moveSpeedNorm = 0.0f;
                    enemy.moveForwardNorm = 0.0f;
                    enemy.moveRightNorm = 0.0f;
                    enemy.aimPitchRad = 0.0f;
                    enemy.isAlert = false;
                    enemy.isCrouching = false;
                    enemy.isSprinting = false;
                    enemy.isInCover = false;
                    enemy.coverPeek = assets::CoverPeekDir::None;
                    enemy.magSize = std::max(1, m_charConfig.magSize);
                    enemy.ammoInMag = enemy.magSize;
                    enemy.burstShotsRemaining = 0;
                    enemy.burstShotTimer = 0.0f;
                    enemy.suppression = 0.0f;
                    enemy.hasSeenPlayer = false;
                    enemy.isMeleeRushing = false;
                    enemy.timeSinceSawPlayer = 999.0f;
                    enemy.peekCycleCount = 0;
                    enemy.meleeCooldown = 0.0f;
                    enemy.coverSearchCooldown = 0.0f;
                    enemy.grenadeCooldown = NextRandom(5.0f, 9.0f);
                    SyncEnemyHitboxes(physics, enemy);
                    SetEnemyHitboxesEnabled(physics, enemy, true);
                    if (m_hasRiggedCharacter) {
                        InitializeEnemyAnimation(enemy);
                    }
                    FPS_LOG_INFO("[SPAWN] Target #%u respawned.", enemy.entityId);
                }
            }
            continue;
        }

        const glm::vec3 prevPos = enemy.position;
        if (enemy.fireAnimTimer > 0.0f)      enemy.fireAnimTimer = std::max(0.0f, enemy.fireAnimTimer - fixedDt);
        if (enemy.meleeCooldown > 0.0f)      enemy.meleeCooldown = std::max(0.0f, enemy.meleeCooldown - fixedDt);
        if (enemy.coverSearchCooldown > 0.0f) enemy.coverSearchCooldown = std::max(0.0f, enemy.coverSearchCooldown - fixedDt);
        if (enemy.grenadeCooldown > 0.0f)    enemy.grenadeCooldown = std::max(0.0f, enemy.grenadeCooldown - fixedDt);

        // Suppression decays faster when safely crouched behind cover
        const float suppDecay = (enemy.state == AiState::InCover) ? 0.30f : 0.14f;
        enemy.suppression = std::max(0.0f, enemy.suppression - suppDecay * fixedDt);

        const float eyeH = enemy.isCrouching ? 0.78f : 1.55f;
        const glm::vec3 enemyEye = enemy.position + glm::vec3{0.0f, eyeH, 0.0f};

        // Faction-aware target selection: Hostiles evaluate Player + Friendlies; Friendlies evaluate Hostiles
        int bestTargetIdx = (enemy.team == AgentTeam::Hostile) ? -1 : -2; // -1 = Player, -2 = None, >=0 = agent idx
        glm::vec3 targetEyePos = playerEyePos;
        float distToPlayer = 9999.0f;
        bool hasLineOfSight = false;
        bool hasStandingLos = false;

        auto evaluateCandidate = [&](int candIdx, const glm::vec3& candEye) {
            const glm::vec3 toCand = candEye - enemyEye;
            const float d = glm::length(toCand);
            if (d <= 0.35f || d >= effSightRange) return;
            const bool los = !physics.Raycast(enemyEye, toCand / d, d - 0.30f, false).hit;
            bool standLos = los;
            if (enemy.isCrouching && !los) {
                const glm::vec3 standEye = enemy.position + glm::vec3{0.0f, 1.58f, 0.0f};
                const glm::vec3 toS = candEye - standEye;
                const float ds = glm::length(toS);
                if (ds > 0.35f) {
                    standLos = !physics.Raycast(standEye, toS / ds, ds - 0.30f, false).hit;
                }
            }
            const bool candVis = (los || standLos);
            const bool curVis = (hasLineOfSight || hasStandingLos);
            if ((candVis && !curVis) || (candVis == curVis && d < distToPlayer)) {
                bestTargetIdx = candIdx;
                targetEyePos = candEye;
                distToPlayer = d;
                hasLineOfSight = los;
                hasStandingLos = standLos;
            }
        };

        if (enemy.team == AgentTeam::Hostile) {
            evaluateCandidate(-1, playerEyePos);
            if (distToPlayer > 9000.0f) {
                distToPlayer = glm::length(playerEyePos - enemyEye);
            }
        }
        for (size_t oj = 0; oj < m_enemies.size(); ++oj) {
            if (oj == ei || !m_enemies[oj].health.alive) continue;
            if (m_enemies[oj].team == enemy.team) continue;
            const glm::vec3 oppEye = m_enemies[oj].position + glm::vec3{0.0f, m_enemies[oj].isCrouching ? 0.85f : 1.48f, 0.0f};
            evaluateCandidate(static_cast<int>(oj), oppEye);
        }
        enemy.targetAgentIdx = bestTargetIdx;

        if (hasLineOfSight || hasStandingLos) {
            const bool freshContact = (!enemy.hasSeenPlayer || enemy.timeSinceSawPlayer > 4.0f);
            enemy.lastKnownPlayerPos = targetEyePos;
            enemy.hasSeenPlayer = true;
            enemy.timeSinceSawPlayer = 0.0f;
            if (freshContact) {
                AlertSquadNear(enemy.position, targetEyePos, enemy.entityId, enemy.team);
            }
        } else {
            enemy.timeSinceSawPlayer += fixedDt;
        }

        const bool awareOfPlayer = enemy.hasSeenPlayer && (enemy.timeSinceSawPlayer < 9.0f);
        const glm::vec3 threatPos = (hasLineOfSight || hasStandingLos) ? targetEyePos : enemy.lastKnownPlayerPos;

        // Helper: steer toward a world point using NavMesh path (or direct steering fallback)
        auto steerToGoal = [&](const glm::vec3& goal, float speed, bool rebuildPath) -> bool {
            const float distToGoal = glm::length(glm::vec2{goal.x - enemy.position.x, goal.z - enemy.position.z});
            if (distToGoal < 0.45f) {
                enemy.pathCount = 0;
                enemy.pathIndex = 0;
                return true; // Arrived
            }

            glm::vec3 moveTarget = goal;
            if (useNav) {
                enemy.repathTimer -= fixedDt;
                if (rebuildPath || enemy.pathCount == 0 || enemy.pathIndex >= enemy.pathCount || enemy.repathTimer <= 0.0f) {
                    if (navMesh->FindPath(enemy.position, goal, enemy.pathWaypoints.data(),
                                          static_cast<int>(enemy.pathWaypoints.size()), enemy.pathCount)) {
                        enemy.pathIndex = (enemy.pathCount > 1) ? 1 : 0;
                    }
                    enemy.repathTimer = 1.4f;
                }
                if (enemy.pathCount > 0 && enemy.pathIndex < enemy.pathCount) {
                    moveTarget = enemy.pathWaypoints[enemy.pathIndex];
                    if (glm::length(glm::vec2{moveTarget.x - enemy.position.x, moveTarget.z - enemy.position.z}) < 0.38f) {
                        ++enemy.pathIndex;
                        if (enemy.pathIndex < enemy.pathCount) {
                            moveTarget = enemy.pathWaypoints[enemy.pathIndex];
                        }
                    }
                }
            }

            glm::vec3 diff = moveTarget - enemy.position;
            diff.y = 0.0f;
            const float dLen = glm::length(diff);
            if (dLen > 0.02f) {
                glm::vec3 dir = diff / dLen;
                // Pairwise local separation so squadmates never stack
                glm::vec3 sep{0.0f};
                for (size_t oj = 0; oj < m_enemies.size(); ++oj) {
                    if (oj == ei || !m_enemies[oj].health.alive) continue;
                    const glm::vec3 away = enemy.position - m_enemies[oj].position;
                    const float od = glm::length(glm::vec2{away.x, away.z});
                    if (od > 0.001f && od < 1.25f) {
                        sep += glm::vec3{away.x / od, 0.0f, away.z / od} * (1.25f - od);
                    }
                }
                const glm::vec3 steered = dir + sep * 0.85f;
                if (glm::length(steered) > 1e-4f) {
                    dir = glm::normalize(steered);
                }
                const float step = std::min(speed * fixedDt, dLen);
                // Simple wall slide check when steering without NavMesh
                if (!useNav && physics.Raycast(enemy.position + glm::vec3{0.0f, 0.9f, 0.0f}, dir, step + 0.45f, false).hit) {
                    return false;
                }
                enemy.position += dir * step;
            }
            return false;
        };

        auto trySeekCover = [&](bool wantFlank) -> bool {
            if (m_coverPoints.empty()) return false;
            const int bestIdx = FindBestCoverIndex(physics, enemy, threatPos, wantFlank);
            if (bestIdx < 0) return false;
            ReserveCover(enemy, bestIdx);
            enemy.state = wantFlank ? AiState::Flank : AiState::MoveToCover;
            enemy.stateTimer = 0.0f;
            enemy.repathTimer = 0.0f;
            enemy.pathCount = 0;
            enemy.peekCycleCount = 0;
            return true;
        };

        // --- RESTRICTED BEHAVIOR VARIATION AI STATE MACHINE ---
        enemy.stateTimer += fixedDt;

        auto tickOpenBurstFire = [&]() {
            if (hasLineOfSight && distToPlayer > 0.5f && enemy.targetAgentIdx >= -1 &&
                !enemy.animStateMachine.IsReloading() && !enemy.animStateMachine.IsVaulting()) {
                // Sniper Laser-Sight Telegraph: charge visible laser beam before firing high-damage shot
                if (preset.laserTelegraphSec > 0.0f) {
                    if (enemy.fireCooldown > 0.0f) {
                        enemy.fireCooldown -= fixedDt;
                        enemy.sniperChargeTimer = 0.0f;
                    } else if (enemy.ammoInMag <= 0) {
                        enemy.animStateMachine.TriggerReload();
                        enemy.fireCooldown = 0.5f;
                        enemy.sniperChargeTimer = 0.0f;
                    } else {
                        enemy.sniperChargeTimer += fixedDt;
                        enemy.sniperLaserActive = true;
                        enemy.sniperLaserEnd = targetEyePos;
                        if (enemy.sniperChargeTimer >= preset.laserTelegraphSec) {
                            FireSingleEnemyRound(physics, bus, enemy, targetEyePos, enemy.targetAgentIdx);
                            enemy.sniperChargeTimer = 0.0f;
                            enemy.sniperLaserActive = false;
                            enemy.fireCooldown = NextRandom(effCdMin, effCdMax);
                        }
                    }
                    return;
                }

                if (enemy.burstShotsRemaining > 0) {
                    enemy.burstShotTimer -= fixedDt;
                    if (enemy.burstShotTimer <= 0.0f) {
                        FireSingleEnemyRound(physics, bus, enemy, targetEyePos, enemy.targetAgentIdx);
                        --enemy.burstShotsRemaining;
                        enemy.burstShotTimer = effBurstInt;
                    }
                } else {
                    enemy.fireCooldown -= fixedDt;
                    if (enemy.fireCooldown <= 0.0f) {
                        if (enemy.ammoInMag <= 0) {
                            enemy.animStateMachine.TriggerReload();
                            enemy.fireCooldown = 0.5f;
                        } else {
                            // Suppressors fire slightly more frequently to pin targets while Flankers move
                            const float roleCdMult = (enemy.squadRole == SquadRole::Suppressor) ? 0.80f : 1.0f;
                            enemy.fireCooldown = NextRandom(effCdMin, effCdMax) * roleCdMult;
                            enemy.burstShotsRemaining = static_cast<int>(std::round(NextRandom(static_cast<float>(burstLo), static_cast<float>(burstHi))));
                            enemy.burstShotTimer = 0.0f;
                        }
                    }
                }
            } else {
                enemy.sniperChargeTimer = 0.0f;
            }
        };

        // --- LIVE GRENADE EVASION CHECK ---
        // Any agent near a live grenade breaks cover and sprints away to safety!
        if (m_activeGrenadeCount > 0 && enemy.state != AiState::EvadeGrenade) {
            constexpr float kEvadeTriggerDist = 6.8f;
            for (int gi = 0; gi < m_activeGrenadeCount; ++gi) {
                const glm::vec3 gPos = m_activeGrenades[static_cast<size_t>(gi)];
                const glm::vec2 gDiff{enemy.position.x - gPos.x, enemy.position.z - gPos.z};
                const float gDist = glm::length(gDiff);
                if (gDist < kEvadeTriggerDist && std::fabs(enemy.position.y - gPos.y) < 3.0f) {
                    ReleaseCover(enemy);
                    const glm::vec2 away2D = (gDist > 0.05f) ? (gDiff / gDist) : glm::vec2{std::sin(enemy.yaw + 1.57f), std::cos(enemy.yaw + 1.57f)};
                    glm::vec3 escapePos = enemy.position + glm::vec3{away2D.x, 0.0f, away2D.y} * 8.5f;
                    if (useNav) {
                        glm::vec3 navPt = escapePos;
                        if (navMesh->FindRandomPointAround(escapePos, 2.5f, navPt)) {
                            escapePos = navPt;
                        }
                    }
                    enemy.evadeTargetPos = escapePos;
                    enemy.evadeTimer = 2.6f;
                    enemy.state = AiState::EvadeGrenade;
                    enemy.stateTimer = 0.0f;
                    enemy.isMeleeRushing = false;
                    enemy.burstShotsRemaining = 0;
                    enemy.sniperChargeTimer = 0.0f;
                    enemy.sniperLaserActive = false;
                    enemy.pathCount = 0;
                    enemy.pathIndex = 0;
                    break;
                }
            }
        }

        // Universal close-quarters melee rush & full-body heavy bash for Hostile agents targeting Player
        const float horizDistToPlayer = glm::length(glm::vec2{playerEyePos.x - enemy.position.x, playerEyePos.z - enemy.position.z});
        const float vertDistToPlayer  = std::fabs(playerEyePos.y - (enemy.position.y + 1.35f));
        const float effMeleeRange     = std::max(1.25f, m_charConfig.meleeRange);
        const float meleeRushRange    = std::max(effMeleeRange + 2.6f, effMeleeRange * 2.5f) * preset.meleeRushMult;
        const float meleeChaseBreakRange = meleeRushRange + 1.25f;
        const glm::vec3 torsoOrigin   = enemy.position + glm::vec3{0.0f, 1.35f, 0.0f};
        const glm::vec3 toPlayerTorso = playerEyePos - torsoOrigin;
        const float torsoDist         = glm::length(toPlayerTorso);
        const bool canMeleePlayer     = (enemy.team == AgentTeam::Hostile && enemy.targetAgentIdx < 0 && enemy.state != AiState::EvadeGrenade);
        const bool clearMeleeLos      = canMeleePlayer && (hasLineOfSight || hasStandingLos ||
                                        (torsoDist <= 0.35f) ||
                                        !physics.Raycast(torsoOrigin, toPlayerTorso / torsoDist, std::max(0.1f, torsoDist - 0.25f), false).hit);
        const bool isPerformingMelee  = m_hasRiggedCharacter && enemy.animStateMachine.IsMeleeing();

        if (isPerformingMelee) {
            // Full-body melee animation in progress: plant feet & face target cleanly (no sliding or shooting)
            enemy.isMeleeRushing = false;
            enemy.isSprinting = false;
            enemy.isCrouching = false;
            enemy.isInCover = false;
            enemy.coverPeek = assets::CoverPeekDir::None;
            enemy.burstShotsRemaining = 0;
        } else if (enemy.isMeleeRushing) {
            // Check if target ran too far away or broke LOS -> abort chase and return to firing state!
            if (!canMeleePlayer || horizDistToPlayer > meleeChaseBreakRange || vertDistToPlayer >= 1.85f || !clearMeleeLos) {
                enemy.isMeleeRushing = false;
                enemy.isSprinting = false;
                enemy.pathCount = 0;
                enemy.pathIndex = 0;
                if (hasLineOfSight && distToPlayer <= effSightRange) {
                    enemy.state = AiState::Engage;
                    enemy.stateTimer = 0.0f;
                    enemy.fireCooldown = std::min(enemy.fireCooldown, 0.25f);
                    enemy.coverSearchCooldown = std::max(enemy.coverSearchCooldown, 2.2f);
                }
            }
        } else if (canMeleePlayer &&
                   enemy.meleeCooldown <= 0.0f &&
                   horizDistToPlayer <= meleeRushRange &&
                   vertDistToPlayer < 1.85f &&
                   clearMeleeLos) {
            // Target is close and melee cooldown is ready -> commit to melee rush!
            enemy.isMeleeRushing = true;
        }

        const bool inMeleeControl = isPerformingMelee || enemy.isMeleeRushing;

        if (enemy.isMeleeRushing) {
            if (enemy.reservedCoverIdx >= 0) {
                ReleaseCover(enemy);
            }
            enemy.isAlert = true;
            enemy.hasSeenPlayer = true;
            enemy.timeSinceSawPlayer = 0.0f;
            enemy.lastKnownPlayerPos = playerEyePos;
            enemy.isCrouching = false; // Stand up out of cover to charge & bash!
            enemy.isInCover = false;
            enemy.coverPeek = assets::CoverPeekDir::None;
            enemy.burstShotsRemaining = 0;

            if (horizDistToPlayer <= effMeleeRange) {
                // Reached melee strike range -> trigger full-body melee, then enter post-melee firing window
                enemy.isMeleeRushing = false;
                enemy.isSprinting = false;
                enemy.pathCount = 0;
                enemy.pathIndex = 0;
                enemy.meleeCooldown = 2.8f; // Fire for a bit after melee before checking melee distance again
                enemy.state = AiState::Engage;
                enemy.stateTimer = 0.0f;
                enemy.fireCooldown = 0.25f;
                enemy.coverSearchCooldown = std::max(enemy.coverSearchCooldown, 2.6f);

                if (m_hasRiggedCharacter) {
                    enemy.animStateMachine.TriggerMelee();
                } else if (m_playerHealth.alive) {
                    // Fallback unrigged heavy melee damage
                    const float dmg = std::max(0.0f, m_charConfig.meleeDamage);
                    glm::vec3 knockDir = glm::vec3{playerEyePos.x - enemy.position.x, 0.0f, playerEyePos.z - enemy.position.z};
                    const float kLen = glm::length(knockDir);
                    knockDir = (kLen > 0.001f) ? (knockDir / kLen) : glm::vec3{std::sin(enemy.yaw), 0.0f, std::cos(enemy.yaw)};
                    ApplyDamageToPlayer(bus, dmg, enemy.position + glm::vec3{0.0f, 1.3f, 0.0f}, playerEyePos, true, knockDir);
                }
            } else {
                // Run directly toward the player until within strike range
                const glm::vec3 playerGroundPos{playerEyePos.x, enemy.position.y, playerEyePos.z};
                const float rushSpeed = std::max(m_charConfig.coverSpeed, m_charConfig.engageSpeed * 1.35f);
                steerToGoal(playerGroundPos, rushSpeed, false);
                enemy.isSprinting = true;
            }
        }

        // VARIATION 1: StandAndShoot (Stationary Guard — never moves unless melee-rushing or evading a grenade)
        if (inMeleeControl) {
            // Actively charging or performing full-body melee strike (handled above)
        } else if (enemy.state == AiState::EvadeGrenade) {
            enemy.isCrouching = false;
            enemy.isInCover = false;
            enemy.coverPeek = assets::CoverPeekDir::None;
            enemy.evadeTimer -= fixedDt;
            const bool arrived = steerToGoal(enemy.evadeTargetPos, effCoverSpeed * 1.15f, enemy.stateTimer < 0.05f);
            enemy.isSprinting = !arrived;
            if (arrived || enemy.evadeTimer <= 0.0f) {
                enemy.isSprinting = false;
                if (enemy.behavior == EnemyBehaviorType::Cover && awareOfPlayer && trySeekCover(false)) {
                    // Transitioned smoothly to new cover
                } else {
                    enemy.state = awareOfPlayer ? AiState::Engage : AiState::Idle;
                    enemy.stateTimer = 0.0f;
                }
            }
        } else if (enemy.behavior == EnemyBehaviorType::StandAndShoot) {
            if (awareOfPlayer && enemy.hasScriptedMoveGoal && enemy.scriptedMoveOnlyIfNotEngaged) {
                enemy.hasScriptedMoveGoal = false;
            }
            if (enemy.hasScriptedMoveGoal) {
                enemy.isCrouching = false;
                enemy.isInCover = false;
                enemy.coverPeek = assets::CoverPeekDir::None;
                enemy.state = AiState::Patrol;
                enemy.repathTimer -= fixedDt;
                if (useNav && (enemy.pathCount == 0 || enemy.pathIndex >= enemy.pathCount || enemy.repathTimer <= 0.0f)) {
                    if (navMesh->FindPath(enemy.position, enemy.scriptedMoveGoal, enemy.pathWaypoints.data(),
                                          static_cast<int>(enemy.pathWaypoints.size()), enemy.pathCount)) {
                        enemy.pathIndex = (enemy.pathCount > 1) ? 1 : 0;
                    }
                    enemy.repathTimer = 2.5f;
                }
                const glm::vec3 goalPt = (enemy.pathCount > 0 && enemy.pathIndex < enemy.pathCount)
                    ? enemy.pathWaypoints[enemy.pathIndex] : enemy.scriptedMoveGoal;
                if (steerToGoal(goalPt, effPatrolSpeed * 1.15f, false)) {
                    if (enemy.pathCount > 0 && enemy.pathIndex + 1 < enemy.pathCount) {
                        ++enemy.pathIndex;
                    } else if (glm::length(glm::vec2{enemy.scriptedMoveGoal.x - enemy.position.x,
                                                     enemy.scriptedMoveGoal.z - enemy.position.z}) < 1.35f) {
                        enemy.hasScriptedMoveGoal = false;
                        enemy.state = AiState::Idle;
                    }
                }
            } else {
                enemy.isCrouching = false;
                enemy.isInCover = false;
                enemy.isSprinting = false;
                enemy.coverPeek = assets::CoverPeekDir::None;
                enemy.state = awareOfPlayer ? AiState::Engage : AiState::Idle;
                if (awareOfPlayer) {
                    tickOpenBurstFire();
                }
            }
        } else {
            switch (enemy.state) {
                case AiState::Idle:
                case AiState::Patrol: {
                    enemy.isCrouching = false;
                    enemy.isInCover = false;
                    enemy.isSprinting = false;
                    enemy.coverPeek = assets::CoverPeekDir::None;

                    if (awareOfPlayer) {
                        if (enemy.hasScriptedMoveGoal && enemy.scriptedMoveOnlyIfNotEngaged) {
                            enemy.hasScriptedMoveGoal = false;
                        }
                        if (!enemy.hasScriptedMoveGoal) {
                            if (enemy.behavior == EnemyBehaviorType::Cover) {
                                const bool wantFlank = (enemy.squadRole == SquadRole::Flanker || enemy.archetype == EnemyArchetype::Rusher);
                                if (!trySeekCover(wantFlank) && !trySeekCover(false)) {
                                    enemy.state = AiState::Engage;
                                    enemy.stateTimer = 0.0f;
                                }
                            } else {
                                // Searcher AI: Sighted target -> Engage if visible, else Search LKP!
                                enemy.state = hasLineOfSight ? AiState::Engage : AiState::Search;
                                enemy.searchTargetPos = enemy.lastKnownPlayerPos;
                                enemy.reachedSearchPos = false;
                                enemy.searchScanTimer = 0.0f;
                                enemy.stateTimer = 0.0f;
                            }
                            break;
                        }
                    }

                    // Scripted Action List Move-To goal takes priority over idle/escort/patrol
                    if (enemy.hasScriptedMoveGoal) {
                        enemy.state = AiState::Patrol;
                        enemy.repathTimer -= fixedDt;
                        if (useNav && (enemy.pathCount == 0 || enemy.pathIndex >= enemy.pathCount || enemy.repathTimer <= 0.0f)) {
                            if (navMesh->FindPath(enemy.position, enemy.scriptedMoveGoal, enemy.pathWaypoints.data(),
                                                  static_cast<int>(enemy.pathWaypoints.size()), enemy.pathCount)) {
                                enemy.pathIndex = (enemy.pathCount > 1) ? 1 : 0;
                            }
                            enemy.repathTimer = 2.5f;
                        }
                        const glm::vec3 goalPt = (enemy.pathCount > 0 && enemy.pathIndex < enemy.pathCount)
                            ? enemy.pathWaypoints[enemy.pathIndex] : enemy.scriptedMoveGoal;
                        const bool reachedStep = steerToGoal(goalPt, effPatrolSpeed * 1.25f, false);
                        const float distFinal = glm::length(glm::vec2{enemy.scriptedMoveGoal.x - enemy.position.x,
                                                                      enemy.scriptedMoveGoal.z - enemy.position.z});
                        if (distFinal < 1.35f) {
                            enemy.hasScriptedMoveGoal = false;
                            enemy.spawnPos = enemy.position;
                            enemy.state = AiState::Idle;
                        } else if (reachedStep && enemy.pathCount > 0 && enemy.pathIndex + 1 < enemy.pathCount) {
                            ++enemy.pathIndex;
                        }
                        break;
                    }

                    // Allied Squad AI: escort the player in loose flank formation (or push Domination objectives)
                    if (enemy.team == AgentTeam::Friendly) {
                        const float sideAngle = static_cast<float>((ei % 4) + 1) * 1.45f;
                        glm::vec3 escortGoal = glm::vec3{playerEyePos.x, enemy.position.y, playerEyePos.z} +
                                               glm::vec3{std::cos(sideAngle) * 4.2f, 0.0f, std::sin(sideAngle) * 4.2f};
                        if (m_objectiveTargetCount > 0) {
                            escortGoal = m_objectiveTargets[ei % static_cast<size_t>(m_objectiveTargetCount)];
                        }
                        const float escortDist = glm::length(glm::vec2{escortGoal.x - enemy.position.x, escortGoal.z - enemy.position.z});
                        if (escortDist > 2.2f) {
                            enemy.state = AiState::Patrol;
                            const bool sprintCatchup = (escortDist > 9.0f);
                            steerToGoal(escortGoal, sprintCatchup ? effCoverSpeed : effEngageSpeed, false);
                            enemy.isSprinting = sprintCatchup;
                        } else {
                            enemy.state = AiState::Idle;
                        }
                        break;
                    }

                    // Cover enemies hold watch cleanly at spawn; Searchers patrol smoothly (or push objectives if active)
                    if (enemy.behavior == EnemyBehaviorType::Searcher) {
                        enemy.state = AiState::Patrol;
                        if (m_objectiveTargetCount > 0) {
                            const glm::vec3 objGoal = m_objectiveTargets[ei % static_cast<size_t>(m_objectiveTargetCount)];
                            steerToGoal(objGoal, effPatrolSpeed * 1.1f, false);
                        } else if (useNav) {
                            enemy.repathTimer -= fixedDt;
                            if (enemy.pathCount == 0 || enemy.pathIndex >= enemy.pathCount || enemy.repathTimer <= 0.0f) {
                                glm::vec3 goal = enemy.spawnPos;
                                if (navMesh->FindRandomPointAround(enemy.spawnPos, 8.5f, goal)) {
                                    if (navMesh->FindPath(enemy.position, goal, enemy.pathWaypoints.data(),
                                                          static_cast<int>(enemy.pathWaypoints.size()), enemy.pathCount)) {
                                        enemy.pathIndex = (enemy.pathCount > 1) ? 1 : 0;
                                    }
                                }
                                enemy.repathTimer = 3.5f;
                            }
                            if (enemy.pathCount > 0 && enemy.pathIndex < enemy.pathCount) {
                                steerToGoal(enemy.pathWaypoints[enemy.pathIndex], effPatrolSpeed, false);
                            }
                        } else {
                            // Smooth velocity-clamped patrol between two endpoints (zero teleport!)
                            const glm::vec3 patrolGoal = enemy.spawnPos + enemy.patrolOffset * enemy.strafeDir;
                            if (steerToGoal(patrolGoal, effPatrolSpeed * 0.75f, false)) {
                                enemy.strafeDir = -enemy.strafeDir;
                            }
                        }
                    }
                    break;
                }

                case AiState::MoveToCover:
                case AiState::Flank: {
                    enemy.isInCover = false;
                    enemy.coverPeek = assets::CoverPeekDir::None;
                    enemy.slideCooldown = std::max(0.0f, enemy.slideCooldown - fixedDt);
                    enemy.slideIFramesTimer = std::max(0.0f, enemy.slideIFramesTimer - fixedDt);

                    if (enemy.reservedCoverIdx < 0 || enemy.reservedCoverIdx >= static_cast<int>(m_coverPoints.size())) {
                        enemy.slideTimer = 0.0f;
                        enemy.slideIFramesTimer = 0.0f;
                        enemy.isCrouching = false;
                        enemy.state = awareOfPlayer ? AiState::Engage : AiState::Idle;
                        enemy.stateTimer = 0.0f;
                        break;
                    }

                    const CoverPoint& cp = m_coverPoints[static_cast<size_t>(enemy.reservedCoverIdx)];
                    const glm::vec2 toCoverXZ{cp.position.x - enemy.position.x, cp.position.z - enemy.position.z};
                    const float distToCover = glm::length(toCoverXZ);

                    // Trigger tactical slide-into-cover burst when sprinting close to the destination cover point
                    if (enemy.slideTimer <= 0.0f && enemy.slideCooldown <= 0.0f &&
                        enemy.stateTimer > 0.22f && distToCover <= 3.6f && distToCover >= 1.15f) {
                        enemy.slideTimer = 0.50f;
                        enemy.slideIFramesTimer = 0.22f;
                        enemy.slideCooldown = 2.5f;
                        enemy.slideDir = glm::vec3{toCoverXZ.x / distToCover, 0.0f, toCoverXZ.y / distToCover};
                    }

                    bool arrived = false;
                    if (enemy.slideTimer > 0.0f) {
                        enemy.slideTimer = std::max(0.0f, enemy.slideTimer - fixedDt);
                        enemy.isCrouching = true;
                        enemy.isSprinting = false;
                        const float slideFrac = enemy.slideTimer / 0.50f;
                        const float slideSpd = effCoverSpeed * (0.75f + 1.05f * slideFrac);
                        const float step = std::min(distToCover, slideSpd * fixedDt);
                        enemy.position.x += enemy.slideDir.x * step;
                        enemy.position.z += enemy.slideDir.z * step;
                        enemy.yaw = std::atan2(enemy.slideDir.x, enemy.slideDir.z);
                        const float remDist = glm::length(glm::vec2{cp.position.x - enemy.position.x, cp.position.z - enemy.position.z});
                        arrived = (remDist <= 0.35f);
                    } else {
                        enemy.isCrouching = false;
                        arrived = steerToGoal(cp.position, effCoverSpeed, enemy.stateTimer < 0.05f);
                        enemy.isSprinting = !arrived;
                    }

                    if (arrived) {
                        enemy.position.x = cp.position.x;
                        enemy.position.z = cp.position.z;
                        enemy.state = AiState::InCover;
                        enemy.stateTimer = 0.0f;
                        enemy.slideTimer = 0.0f;
                        enemy.slideIFramesTimer = 0.0f;
                        enemy.isSprinting = false;
                        enemy.isInCover = true;
                        enemy.isCrouching = true;
                        enemy.coverHideTimer = NextRandom(hideMin, hideMax);
                        enemy.burstShotsRemaining = 0;
                    } else if (enemy.stateTimer > 7.0f) {
                        // Couldn't reach cover (blocked) -> stay where we are & engage (NO teleport!)
                        enemy.slideTimer = 0.0f;
                        enemy.slideIFramesTimer = 0.0f;
                        enemy.isCrouching = false;
                        ReleaseCover(enemy);
                        enemy.state = AiState::Engage;
                        enemy.stateTimer = 0.0f;
                    }
                    break;
                }

                case AiState::InCover: {
                    enemy.isSprinting = false;
                    enemy.isInCover = true;
                    enemy.isCrouching = true;
                    enemy.coverPeek = assets::CoverPeekDir::None;

                    if (enemy.reservedCoverIdx < 0 || enemy.reservedCoverIdx >= static_cast<int>(m_coverPoints.size())) {
                        enemy.state = awareOfPlayer ? AiState::Engage : AiState::Idle;
                        enemy.stateTimer = 0.0f;
                        break;
                    }

                    CoverPoint& cp = m_coverPoints[static_cast<size_t>(enemy.reservedCoverIdx)];
                    // Smoothly return to cover position after a Left/Right high-cover peek
                    const glm::vec3 toCover = cp.position - enemy.position;
                    if (glm::length(glm::vec2{toCover.x, toCover.z}) > 0.08f) {
                        steerToGoal(cp.position, m_charConfig.engageSpeed, false);
                    }

                    // Reload safely while crouched behind cover if magazine is low
                    if (enemy.ammoInMag <= std::max(1, enemy.magSize * 2 / 5) && !enemy.animStateMachine.IsReloading()) {
                        enemy.animStateMachine.TriggerReload();
                    }

                    // Only abandon cover if the player rushes right into/behind our cover (< 3.8m with direct LOS)
                    if (hasLineOfSight && distToPlayer < 3.8f && enemy.stateTimer > 0.6f) {
                        cp.compromisedTimer = 6.0f;
                        ReleaseCover(enemy);
                        if (!trySeekCover(false)) {
                            enemy.state = AiState::Engage;
                            enemy.stateTimer = 0.0f;
                        }
                        break;
                    }

                    // Wait out hide timer, reload, and suppression recovery -> Flank or Peek & Shoot!
                    enemy.coverHideTimer -= fixedDt;
                    if (enemy.coverHideTimer <= 0.0f &&
                        !enemy.animStateMachine.IsReloading() &&
                        !enemy.animStateMachine.IsUpperActionBusy() &&
                        enemy.suppression < m_charConfig.suppressionThreshold) {

                        // Active Squad Flanking: Flankers & Rushers advance to a lateral cover point after peeking!
                        const int flankAfterCycles = (enemy.archetype == EnemyArchetype::Rusher) ? 1 : 2;
                        if (awareOfPlayer &&
                            (enemy.squadRole == SquadRole::Flanker || enemy.archetype == EnemyArchetype::Rusher) &&
                            enemy.peekCycleCount >= flankAfterCycles &&
                            enemy.coverSearchCooldown <= 0.0f &&
                            distToPlayer > effPrefMin + 1.5f) {
                            enemy.coverSearchCooldown = 6.0f;
                            const int prevCover = enemy.reservedCoverIdx;
                            ReleaseCover(enemy);
                            if (trySeekCover(true)) {
                                break;
                            }
                            if (prevCover >= 0) {
                                ReserveCover(enemy, prevCover);
                            }
                        }

                        // Optional cover frag grenade if hostile target has been hiding out of LOS at medium range
                        if (enemy.team == AgentTeam::Hostile && !hasStandingLos && awareOfPlayer && enemy.timeSinceSawPlayer > 2.2f &&
                            enemy.grenadeCount > 0 && enemy.grenadeCooldown <= 0.0f &&
                            distToPlayer >= 6.5f && distToPlayer <= 22.0f) {
                            --enemy.grenadeCount;
                            enemy.grenadeCooldown = NextRandom(9.0f, 14.0f);
                            enemy.pendingGrenadeTarget = threatPos;
                            enemy.animStateMachine.TriggerGrenadeThrow();
                            enemy.coverHideTimer = 1.35f;
                            break;
                        }

                        // Choose peek direction: Low cover -> Pop Up; High cover -> Step/Lean Left or Right
                        enemy.peekOriginPos = cp.position;
                        enemy.peekTargetPos = cp.position;
                        assets::CoverPeekDir chosenPeek = assets::CoverPeekDir::Up;

                        if (cp.isLowCover) {
                            chosenPeek = assets::CoverPeekDir::Up;
                        } else {
                            const glm::vec3 rightDir = glm::normalize(glm::vec3{cp.coverNormal.z, 0.0f, -cp.coverNormal.x});
                            const glm::vec3 leftPos  = cp.position - rightDir * cp.peekLeftDist;
                            const glm::vec3 rightPos = cp.position + rightDir * cp.peekRightDist;
                            const bool leftHasShot  = cp.canPeekLeft  &&
                                !physics.Raycast(leftPos  + glm::vec3{0.0f, 1.48f, 0.0f}, glm::normalize(threatPos - (leftPos  + glm::vec3{0.0f, 1.48f, 0.0f})), std::max(0.2f, glm::length(threatPos - leftPos) - 0.35f), false).hit;
                            const bool rightHasShot = cp.canPeekRight &&
                                !physics.Raycast(rightPos + glm::vec3{0.0f, 1.48f, 0.0f}, glm::normalize(threatPos - (rightPos + glm::vec3{0.0f, 1.48f, 0.0f})), std::max(0.2f, glm::length(threatPos - rightPos) - 0.35f), false).hit;

                            if (leftHasShot && (!rightHasShot || NextRandom(0.0f, 1.0f) < 0.5f)) {
                                chosenPeek = assets::CoverPeekDir::Left;
                                enemy.peekTargetPos = leftPos;
                            } else if (rightHasShot) {
                                chosenPeek = assets::CoverPeekDir::Right;
                                enemy.peekTargetPos = rightPos;
                            } else if (cp.canPeekLeft) {
                                chosenPeek = assets::CoverPeekDir::Left;
                                enemy.peekTargetPos = leftPos;
                            } else if (cp.canPeekRight) {
                                chosenPeek = assets::CoverPeekDir::Right;
                                enemy.peekTargetPos = rightPos;
                            }
                        }

                        enemy.coverPeek = chosenPeek;
                        enemy.state = AiState::PeekAndShoot;
                        enemy.stateTimer = 0.0f;
                        enemy.peekTimer = NextRandom(peekMin, peekMax);
                        enemy.burstShotsRemaining = static_cast<int>(std::round(NextRandom(static_cast<float>(burstLo), static_cast<float>(burstHi))));
                        enemy.burstShotTimer = 0.20f;
                        ++enemy.peekCycleCount;
                    }
                    break;
                }

                case AiState::PeekAndShoot: {
                    enemy.isSprinting = false;
                    enemy.isInCover = true;
                    enemy.isCrouching = false; // Stand/lean out to shoot

                    // Smoothly step to peek offset for high-cover Left/Right peeks
                    const glm::vec3 toPeek = enemy.peekTargetPos - enemy.position;
                    const float peekDist = glm::length(glm::vec2{toPeek.x, toPeek.z});
                    if (peekDist > 0.06f) {
                        const glm::vec3 d = glm::normalize(glm::vec3{toPeek.x, 0.0f, toPeek.z});
                        enemy.position += d * std::min(m_charConfig.engageSpeed * fixedDt, peekDist);
                    }

                    enemy.peekTimer -= fixedDt;

                    // Controlled burst fire (or Sniper laser telegraph) during peek
                    if (hasLineOfSight && enemy.targetAgentIdx >= -1 &&
                        !enemy.animStateMachine.IsReloading() && !enemy.animStateMachine.IsVaulting()) {
                        if (preset.laserTelegraphSec > 0.0f) {
                            if (enemy.burstShotsRemaining > 0) {
                                enemy.sniperChargeTimer += fixedDt;
                                enemy.sniperLaserActive = true;
                                enemy.sniperLaserEnd = targetEyePos;
                                if (enemy.sniperChargeTimer >= preset.laserTelegraphSec) {
                                    FireSingleEnemyRound(physics, bus, enemy, targetEyePos, enemy.targetAgentIdx);
                                    enemy.sniperChargeTimer = 0.0f;
                                    enemy.sniperLaserActive = false;
                                    enemy.burstShotsRemaining = 0;
                                }
                            }
                        } else if (enemy.burstShotsRemaining > 0) {
                            enemy.burstShotTimer -= fixedDt;
                            if (enemy.burstShotTimer <= 0.0f) {
                                FireSingleEnemyRound(physics, bus, enemy, targetEyePos, enemy.targetAgentIdx);
                                --enemy.burstShotsRemaining;
                                enemy.burstShotTimer = effBurstInt;
                            }
                        }
                    } else {
                        enemy.sniperChargeTimer = 0.0f;
                    }

                    // Return cleanly to InCover when burst finishes, peek timer expires, mag empties, or suppressed
                    const bool donePeeking = (enemy.peekTimer <= 0.0f) ||
                                             (enemy.burstShotsRemaining <= 0 && enemy.stateTimer > 0.40f) ||
                                             (enemy.ammoInMag <= 0) ||
                                             (enemy.suppression >= m_charConfig.suppressionThreshold);
                    if (donePeeking) {
                        enemy.state = AiState::InCover;
                        enemy.stateTimer = 0.0f;
                        enemy.coverPeek = assets::CoverPeekDir::None;
                        enemy.coverHideTimer = NextRandom(hideMin, hideMax);
                        enemy.burstShotsRemaining = 0;
                    }
                    break;
                }

                case AiState::Search: {
                    // VARIATION 2: Searcher — hunts lastKnownPlayerPos and scans around it!
                    enemy.isCrouching = false;
                    enemy.isInCover = false;
                    enemy.coverPeek = assets::CoverPeekDir::None;

                    if (hasLineOfSight) {
                        enemy.state = AiState::Engage;
                        enemy.stateTimer = 0.0f;
                        enemy.isSprinting = false;
                        break;
                    }

                    if (!enemy.hasSeenPlayer) {
                        enemy.state = AiState::Patrol;
                        enemy.stateTimer = 0.0f;
                        break;
                    }

                    if (!enemy.reachedSearchPos) {
                        enemy.searchTargetPos = enemy.lastKnownPlayerPos;
                        const bool arrived = steerToGoal(enemy.searchTargetPos, m_charConfig.engageSpeed * 1.15f, enemy.stateTimer < 0.05f);
                        enemy.isSprinting = false;
                        if (arrived || enemy.stateTimer > 8.0f) {
                            enemy.reachedSearchPos = true;
                            enemy.searchScanTimer = 3.2f;
                        }
                    } else {
                        // Arrived at last known position -> scan left/right before sweeping or returning to patrol
                        enemy.isSprinting = false;
                        enemy.searchScanTimer -= fixedDt;
                        if (enemy.searchScanTimer <= 0.0f) {
                            if (enemy.timeSinceSawPlayer < 14.0f && useNav) {
                                // Sweep one nearby point around LKP
                                glm::vec3 sweepPt = enemy.lastKnownPlayerPos;
                                if (navMesh->FindRandomPointAround(enemy.lastKnownPlayerPos, 5.5f, sweepPt)) {
                                    enemy.lastKnownPlayerPos = sweepPt;
                                    enemy.reachedSearchPos = false;
                                    enemy.stateTimer = 0.0f;
                                    enemy.timeSinceSawPlayer = 15.0f; // Only sweep once
                                    break;
                                }
                            }
                            enemy.hasSeenPlayer = false;
                            enemy.state = AiState::Patrol;
                            enemy.stateTimer = 0.0f;
                        }
                    }
                    break;
                }

                case AiState::Engage: {
                    enemy.isSprinting = false;
                    enemy.isInCover = false;
                    enemy.isCrouching = false;
                    enemy.coverPeek = assets::CoverPeekDir::None;

                    if (enemy.behavior == EnemyBehaviorType::Cover) {
                        // Cover enemies always try to grab cover if one is available; otherwise hold ground & shoot (NO random wandering or teleporting!)
                        if (!awareOfPlayer) {
                            enemy.state = AiState::Idle;
                            enemy.stateTimer = 0.0f;
                            break;
                        }
                        if (!m_coverPoints.empty() && enemy.coverSearchCooldown <= 0.0f) {
                            enemy.coverSearchCooldown = 2.5f;
                            if (trySeekCover(false)) {
                                break;
                            }
                        }
                        tickOpenBurstFire();
                        break;
                    }

                    // Searcher AI in open combat: pursue when LOS is lost, advance to preferred range when visible
                    if (!hasLineOfSight) {
                        enemy.state = AiState::Search;
                        enemy.searchTargetPos = enemy.lastKnownPlayerPos;
                        enemy.reachedSearchPos = false;
                        enemy.searchScanTimer = 0.0f;
                        enemy.stateTimer = 0.0f;
                        break;
                    }

                    const glm::vec3 toThreat = threatPos - enemy.position;
                    const float dThreat = glm::length(glm::vec2{toThreat.x, toThreat.z});
                    if (dThreat > effPrefMin + 1.5f) {
                        steerToGoal(threatPos, effEngageSpeed, false);
                    }
                    tickOpenBurstFire();
                    break;
                }

                case AiState::EvadeGrenade:
                    break;
            }
        }

        // Compute movement speed, local directional velocity, stance & smooth character facing yaw
        const glm::vec3 moveDelta = enemy.position - prevPos;
        const float horizSpeed = (fixedDt > 1e-5f)
            ? glm::length(glm::vec2{moveDelta.x, moveDelta.z}) / fixedDt
            : 0.0f;
        enemy.moveSpeedNorm = std::clamp(horizSpeed / 4.2f, 0.0f, 1.0f);

        float targetYaw = enemy.yaw;
        if (inMeleeControl) {
            const glm::vec3 aimVec = playerEyePos - enemy.position;
            if (glm::length(glm::vec2{aimVec.x, aimVec.z}) > 0.1f) {
                targetYaw = std::atan2(aimVec.x, aimVec.z);
            }
        } else if (enemy.state == AiState::Search && enemy.reachedSearchPos) {
            // Smoothly sweep gaze left and right while searching LKP
            targetYaw = enemy.yaw + std::sin(enemy.searchScanTimer * 2.2f) * 0.85f;
        } else if (enemy.isSprinting && horizSpeed > 0.25f) {
            // Look where running when sprinting cover-to-cover
            targetYaw = std::atan2(moveDelta.x, moveDelta.z);
        } else if (awareOfPlayer) {
            const glm::vec3 aimVec = threatPos - enemy.position;
            if (glm::length(glm::vec2{aimVec.x, aimVec.z}) > 0.2f) {
                targetYaw = std::atan2(aimVec.x, aimVec.z);
            }
        } else if (horizSpeed > 0.15f) {
            targetYaw = std::atan2(moveDelta.x, moveDelta.z);
        }
        const float yawDiff = WrapAngle(targetYaw - enemy.yaw);
        enemy.yaw = WrapAngle(enemy.yaw + yawDiff * std::min(1.0f, fixedDt * 10.0f));

        // Project world velocity onto enemy local Forward/Right axes for 2D directional strafing/backing up
        if (horizSpeed > 0.08f && fixedDt > 1e-5f) {
            const glm::vec2 velXZ{moveDelta.x / fixedDt, moveDelta.z / fixedDt};
            const glm::vec2 fwdXZ{std::sin(enemy.yaw), std::cos(enemy.yaw)};
            const glm::vec2 rightXZ{std::cos(enemy.yaw), -std::sin(enemy.yaw)};
            const float normScale = std::max(horizSpeed, 0.001f);
            enemy.moveForwardNorm = std::clamp(glm::dot(velXZ, fwdXZ) / normScale, -1.0f, 1.0f);
            enemy.moveRightNorm   = std::clamp(glm::dot(velXZ, rightXZ) / normScale, -1.0f, 1.0f);
        } else {
            enemy.moveForwardNorm = 0.0f;
            enemy.moveRightNorm   = 0.0f;
        }

        enemy.isAlert = awareOfPlayer;

        float targetPitch = 0.0f;
        if (enemy.isAlert && !enemy.isSprinting && distToPlayer > 0.5f) {
            const glm::vec3 toAim = threatPos - enemyEye;
            const float horizDist = std::max(0.25f, glm::length(glm::vec2{toAim.x, toAim.z}));
            targetPitch = std::clamp(std::atan2(toAim.y, horizDist), -0.55f, 0.55f);
        }
        enemy.aimPitchRad += (targetPitch - enemy.aimPitchRad) * std::min(1.0f, fixedDt * 8.0f);

        UpdateEnemyAnimation(enemy, fixedDt);

        const uint32_t frameEvents = enemy.animStateMachine.GetLastFrameEvents();

        // Spawn parabolic frag grenade synchronized with AnimEvent_GrenadeRelease
        if ((frameEvents & assets::AnimEvent_GrenadeRelease) && m_pendingGrenadeCount < static_cast<int>(m_pendingGrenades.size())) {
            const glm::vec3 throwOrigin = enemy.position + glm::vec3{0.0f, 1.55f, 0.0f} +
                                          glm::vec3{std::sin(enemy.yaw), 0.0f, std::cos(enemy.yaw)} * 0.45f;
            const glm::vec3 target = enemy.pendingGrenadeTarget;
            const glm::vec3 delta = target - throwOrigin;
            const float horizDist = glm::length(glm::vec2{delta.x, delta.z});
            const float flightT = std::clamp(horizDist / 11.5f, 0.72f, 1.55f);
            constexpr float g = 18.0f;
            glm::vec3 vel{};
            vel.x = delta.x / flightT;
            vel.z = delta.z / flightT;
            vel.y = (delta.y + 0.5f * g * flightT * flightT) / flightT;
            m_pendingGrenades[static_cast<size_t>(m_pendingGrenadeCount++)] = {throwOrigin, vel};
        }

        // Apply heavy melee damage & knockback synchronized with MeleeImpact animation event
        if ((frameEvents & assets::AnimEvent_MeleeImpact) &&
            m_playerHealth.alive && horizDistToPlayer <= effMeleeRange + 0.85f && vertDistToPlayer < 2.0f) {
            const float dmg = std::max(0.0f, m_charConfig.meleeDamage);
            glm::vec3 knockDir = glm::vec3{playerEyePos.x - enemy.position.x, 0.0f, playerEyePos.z - enemy.position.z};
            const float kLen = glm::length(knockDir);
            knockDir = (kLen > 0.001f) ? (knockDir / kLen) : glm::vec3{std::sin(enemy.yaw), 0.0f, std::cos(enemy.yaw)};
            ApplyDamageToPlayer(bus, dmg, enemy.position + glm::vec3{0.0f, 1.3f, 0.0f}, playerEyePos, true, knockDir);
        }

        SyncEnemyHitboxes(physics, enemy);
    }
}

void CombatSystem::SubmitDraws(renderer::ForwardRenderer& renderer, const LightProbeGrid* lightProbes) const {
    for (const EnemyAgent& enemy : m_enemies) {
        const bool showDeadBody = (!enemy.health.alive && m_hasRiggedCharacter && enemy.deathAnimTimer > 0.0f);
        if (!enemy.health.alive && !showDeadBody) {
            continue;
        }

        if (m_hasRiggedCharacter) {
            const EnemyArchetypePreset& preset = GetArchetypePreset(enemy.archetype);
            float maxFlash = 0.0f;
            for (const EnemyHitboxPart& p : enemy.parts) {
                maxFlash = std::max(maxFlash, std::clamp(p.hitFlashTimer / 0.20f, 0.0f, 1.0f));
            }
            const glm::vec4 baseTint = (enemy.team == AgentTeam::Friendly)
                ? glm::vec4{0.62f, 0.80f, 1.15f, 1.0f}
                : preset.accentTint;
            const glm::vec4 charTint = glm::mix(baseTint,
                                                glm::vec4{1.45f, 0.75f, 0.70f, 1.0f},
                                                maxFlash * 0.65f);

            const float slideLean = (enemy.slideTimer > 0.0f)
                ? std::sin(std::clamp(enemy.slideTimer / 0.50f, 0.0f, 1.0f) * 3.14159265f)
                : 0.0f;
            glm::mat4 charWorld = glm::translate(glm::mat4(1.0f), enemy.position + glm::vec3{0.0f, m_charConfig.yOffset - 0.24f * slideLean, 0.0f});
            charWorld = glm::rotate(charWorld, enemy.yaw + glm::radians(m_charConfig.yawOffsetDeg), glm::vec3{0.0f, 1.0f, 0.0f});
            if (slideLean > 0.001f) {
                charWorld = glm::rotate(charWorld, glm::radians(-26.0f * slideLean), glm::vec3{1.0f, 0.0f, 0.0f});
            }
            charWorld = glm::scale(charWorld, glm::vec3{m_charConfig.scale * preset.scaleMult});

            renderer::AmbientCubeProbe probeSample{};
            if (lightProbes && lightProbes->IsValid()) {
                const LightProbe lp = lightProbes->SampleTrilinear(enemy.position + glm::vec3{0.0f, 1.0f, 0.0f});
                probeSample.valid = true;
                for (int f = 0; f < 6; ++f) probeSample.faces[f] = lp.faces[f];
                probeSample.skyVisibility = lp.skyVisibility;
            }

            const int boneCount = std::min(enemy.animPose.boneCount, assets::kMaxBones);
            const auto& subs = m_charModel.GetSubMeshes();
            for (int si = 0; si < static_cast<int>(subs.size()); ++si) {
                if (m_charConfig.skipUnskinnedSubmeshes && !subs[si].isSkinned) {
                    continue;
                }
                renderer.SubmitSkinned({
                    .modelAsset = &m_charModel,
                    .model = charWorld,
                    .tint = charTint,
                    .boneMatrices = enemy.skinMatrices.data(),
                    .boneCount = boneCount,
                    .subMeshIndex = si,
                    .materialOverride = m_hasCharMaterial ? &m_charMaterial : nullptr,
                    .lightProbe = probeSample
                });
            }

            if (m_hasWeaponModel) {
                renderer.SubmitSkinned({
                    .modelAsset = &m_weaponModel,
                    .model = enemy.weaponWorldMatrix,
                    .tint = {1.0f, 1.0f, 1.0f, 1.0f},
                    .materialOverride = m_hasWeaponMaterial ? &m_weaponMaterial : nullptr,
                    .lightProbe = probeSample
                });
            }
        } else {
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
        }

        if (!enemy.health.alive) {
            continue;
        }

        // Sniper Laser-Sight Telegraph Beam
        if (enemy.sniperLaserActive) {
            const glm::vec3 start = m_hasRiggedCharacter
                ? enemy.weaponMuzzleWorldPos
                : (enemy.position + glm::vec3{0.25f, 1.38f, 0.25f});
            const glm::vec3 seg = enemy.sniperLaserEnd - start;
            const float segLen = glm::length(seg);
            if (segLen > 0.25f) {
                const glm::vec3 mid = (start + enemy.sniperLaserEnd) * 0.5f;
                const glm::quat rot = BuildSegmentRotationY(start, enemy.sniperLaserEnd, {0.0f, 1.0f, 0.0f});
                glm::mat4 beam = glm::translate(glm::mat4(1.0f), mid) * glm::mat4_cast(rot);
                beam = glm::scale(beam, {0.022f, segLen, 0.022f});
                const glm::vec4 laserCol = (enemy.team == AgentTeam::Friendly)
                    ? glm::vec4{0.25f, 0.85f, 1.0f, 1.0f}
                    : glm::vec4{1.0f, 0.14f, 0.14f, 1.0f};
                renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = beam, .tint = laserCol});
            }
        }

        // World-space floating health bar above agent head (plus armor sub-bar for Heavy archetype)
        const float hpFrac = std::clamp(enemy.health.GetFraction(), 0.0f, 1.0f);
        const glm::vec3 barPos = enemy.position + glm::vec3{0.0f, 2.02f, 0.0f};
        {
            glm::mat4 bg = glm::translate(glm::mat4(1.0f), barPos);
            bg = glm::scale(bg, {0.64f, 0.07f, 0.04f});
            renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = bg, .tint = {0.10f, 0.11f, 0.14f, 1.0f}});
        }
        if (hpFrac > 0.01f) {
            const float w = 0.60f * hpFrac;
            glm::mat4 fill = glm::translate(glm::mat4(1.0f), barPos + glm::vec3{-(0.60f - w) * 0.5f, 0.0f, 0.025f});
            fill = glm::scale(fill, {w, 0.05f, 0.02f});
            glm::vec4 col = (enemy.team == AgentTeam::Friendly)
                ? glm::vec4{0.20f, 0.62f, 1.0f, 1.0f}
                : glm::vec4{0.95f, 0.72f, 0.20f, 1.0f};
            if (enemy.team == AgentTeam::Hostile) {
                if (enemy.animStateMachine.IsReloading()) {
                    col = {0.72f, 0.35f, 0.95f, 1.0f}; // Reloading (Purple)
                } else if (enemy.state == AiState::EvadeGrenade) {
                    col = {1.0f, 0.95f, 0.20f, 1.0f};  // Evading Grenade (Bright Yellow)
                } else if (enemy.state == AiState::Engage || enemy.state == AiState::PeekAndShoot) {
                    col = {0.95f, 0.24f, 0.20f, 1.0f}; // Engaging / Peeking (Red)
                } else if (enemy.state == AiState::MoveToCover || enemy.state == AiState::InCover) {
                    col = {0.22f, 0.78f, 0.95f, 1.0f}; // Cover / Moving to Cover (Cyan)
                } else if (enemy.state == AiState::Flank) {
                    col = {1.0f, 0.52f, 0.14f, 1.0f};  // Flanking (Orange)
                } else if (enemy.state == AiState::Search) {
                    col = {1.0f, 0.88f, 0.18f, 1.0f};  // Searching LKP (Yellow)
                }
            }
            renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = fill, .tint = col});
        }
        if (enemy.maxArmor > 0.0f && enemy.armor > 0.01f) {
            const float armFrac = std::clamp(enemy.armor / enemy.maxArmor, 0.0f, 1.0f);
            const float aw = 0.60f * armFrac;
            glm::mat4 afill = glm::translate(glm::mat4(1.0f), barPos + glm::vec3{-(0.60f - aw) * 0.5f, 0.075f, 0.025f});
            afill = glm::scale(afill, {aw, 0.032f, 0.02f});
            renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = afill, .tint = {0.42f, 0.88f, 1.0f, 1.0f}});
        }
    }
}

void CombatSystem::SubmitCoverDebug(renderer::ForwardRenderer& renderer) const {
    for (const CoverPoint& cp : m_coverPoints) {
        glm::vec4 col = cp.isLowCover ? glm::vec4{0.20f, 0.88f, 0.35f, 1.0f} : glm::vec4{0.22f, 0.52f, 0.96f, 1.0f};
        if (cp.compromisedTimer > 0.0f) {
            col = {0.95f, 0.22f, 0.20f, 1.0f}; // Compromised / Flanked (Red)
        } else if (cp.occupantEntityId != 0) {
            col = {0.18f, 0.92f, 0.96f, 1.0f}; // Reserved by AI (Cyan)
        }

        // Cover pillar (low = 0.95m, high = 1.65m)
        const float h = cp.isLowCover ? 0.95f : 1.65f;
        glm::mat4 pillar = glm::translate(glm::mat4(1.0f), cp.position + glm::vec3{0.0f, h * 0.5f, 0.0f});
        pillar = glm::scale(pillar, {0.26f, h, 0.26f});
        renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = pillar, .tint = col});

        // Cover normal indicator tick (points toward blocking cover wall)
        const glm::vec3 wallTip = cp.position + glm::vec3{0.0f, 0.85f, 0.0f} + cp.coverNormal * 0.45f;
        glm::mat4 normM = glm::translate(glm::mat4(1.0f), wallTip);
        normM = glm::scale(normM, {0.14f, 0.10f, 0.14f});
        renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = normM, .tint = {1.0f, 0.85f, 0.18f, 1.0f}});

        // Left/Right corner peek markers for high cover
        if (!cp.isLowCover) {
            const glm::vec3 rightDir = glm::normalize(glm::vec3{cp.coverNormal.z, 0.0f, -cp.coverNormal.x});
            if (cp.canPeekLeft) {
                glm::mat4 lm = glm::translate(glm::mat4(1.0f), cp.position - rightDir * 0.72f + glm::vec3{0.0f, 1.35f, 0.0f});
                lm = glm::scale(lm, {0.14f, 0.14f, 0.14f});
                renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = lm, .tint = {0.35f, 0.95f, 0.55f, 1.0f}});
            }
            if (cp.canPeekRight) {
                glm::mat4 rm = glm::translate(glm::mat4(1.0f), cp.position + rightDir * 0.72f + glm::vec3{0.0f, 1.35f, 0.0f});
                rm = glm::scale(rm, {0.14f, 0.14f, 0.14f});
                renderer.Submit({.mesh = &m_unitBoxMesh, .texture = &m_whiteTex, .model = rm, .tint = {0.35f, 0.95f, 0.55f, 1.0f}});
            }
        }
    }
}

int CombatSystem::ConsumeEnemyGrenadeThrows(EnemyGrenadeThrow* outThrows, int maxCount) {
    const int n = std::min(m_pendingGrenadeCount, maxCount);
    for (int i = 0; i < n; ++i) {
        if (outThrows) outThrows[i] = m_pendingGrenades[static_cast<size_t>(i)];
    }
    m_pendingGrenadeCount = 0;
    return n;
}

bool CombatSystem::ApplyPlayerRadialExplosion(physics::PhysicsWorld& physics,
                                              core::EventBus& bus,
                                              const glm::vec3& center,
                                              float radius,
                                              float maxDamage,
                                              const glm::vec3& playerEyePos) {
    if (!m_playerHealth.alive || m_playerInvulnerable) return false;
    const glm::vec3 diff = playerEyePos - center;
    const float dist = glm::length(diff);
    if (dist > radius) return false;

    if (dist > 0.2f) {
        const auto wallHit = physics.Raycast(center + glm::vec3{0.0f, 0.2f, 0.0f}, diff / dist, dist - 0.15f, false);
        if (wallHit.hit) return false;
    }

    const float falloff = 1.0f - (dist / radius) * 0.75f;
    const float dmg = maxDamage * std::clamp(falloff, 0.20f, 1.0f);
    ApplyDamageToPlayer(bus, dmg, center, playerEyePos);
    return true;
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

void CombatSystem::AddPlayerArmor(float amount) {
    if (m_playerHealth.alive && amount > 0.0f) {
        m_playerHealth.armor = std::min(m_playerHealth.maxArmor, m_playerHealth.armor + amount);
    }
}

void CombatSystem::RestorePlayerState(float health, float armor) {
    m_playerHealth.alive = true;
    m_playerHealth.health = std::clamp(health, 1.0f, m_playerHealth.maxHealth);
    m_playerHealth.armor = std::clamp(armor, 0.0f, m_playerHealth.maxArmor);
    m_playerHealth.timeSinceDamaged = 0.0f;
    m_playerHealth.respawnTimer = 0.0f;
    m_playerDamageFlash = 0.0f;
    m_hasDamageSource = false;
    m_playerNeedsRespawn = false;
}

void CombatSystem::ClearAgents() {
    m_enemies.clear();
    m_coverPoints.clear();
    m_pendingGrenadeCount = 0;
    m_activeGrenadeCount = 0;
    m_objectiveTargetCount = 0;
    RestorePlayerState(100.0f, 50.0f);
}

void CombatSystem::SetDifficulty(DifficultyPreset difficulty) {
    m_difficulty = difficulty;
    FPS_LOG_INFO("[COMBAT] Difficulty set to %s", GetDifficultyPresetName(difficulty));
}

void CombatSystem::ApplyDamageToPlayer(core::EventBus& bus,
                                       float damage,
                                       const glm::vec3& sourcePos,
                                       const glm::vec3& playerEyePos,
                                       bool isMelee,
                                       const glm::vec3& impulseDir) {
    if (!m_playerHealth.alive || m_playerInvulnerable || damage <= 0.0f) return;

    // Tactical Armor absorbs 70% of incoming damage (up to remaining armor); remainder hits HP
    float hpDamage = damage;
    if (m_playerHealth.armor > 0.0f) {
        const float absorb = std::min(m_playerHealth.armor, damage * 0.70f);
        m_playerHealth.armor = std::max(0.0f, m_playerHealth.armor - absorb);
        hpDamage = std::max(0.0f, damage - absorb);
    }

    m_playerHealth.health = std::max(0.0f, m_playerHealth.health - hpDamage);
    m_playerHealth.timeSinceDamaged = 0.0f;
    m_playerDamageFlash = 1.0f;
    m_lastDamageSourcePos = sourcePos;
    m_hasDamageSource = true;

    bus.Publish(core::EntityDamagedEvent{
        .entityId = 0,
        .damage = damage,
        .remainingHealth = m_playerHealth.health,
        .maxHealth = m_playerHealth.maxHealth,
        .isPlayer = true,
        .worldPosition = playerEyePos,
        .isMelee = isMelee,
        .impulseDir = impulseDir
    });

    if (m_playerHealth.health <= 0.0f) {
        m_playerHealth.health = m_playerHealth.maxHealth;
        m_playerHealth.armor = 50.0f;
        m_playerNeedsRespawn = true;
        bus.Publish(core::EntityKilledEvent{
            .entityId = 0,
            .position = playerEyePos,
            .isPlayer = true
        });
        FPS_LOG_INFO("[PLAYER] Defeated! Respawning at player spawn.");
    }
}

} // namespace fps::scene
