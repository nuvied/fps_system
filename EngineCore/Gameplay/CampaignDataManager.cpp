#include "Gameplay/CampaignDataManager.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace fps::gameplay {

bool CampaignDataManager::LoadFromJson(const std::string& path) {
    std::ifstream is(path);
    if (!is.is_open()) {
        return false;
    }

    nlohmann::json root;
    try {
        is >> root;
    } catch (const std::exception& ex) {
        FPS_LOG_ERROR("Failed to parse campaign data JSON '%s': %s", path.c_str(), ex.what());
        return false;
    }

    missions.clear();
    if (root.contains("missions") && root["missions"].is_array()) {
        for (const auto& jm : root["missions"]) {
            if (!jm.is_object()) continue;
            MissionDefinition m{};
            m.id = jm.value("id", "");
            m.name = jm.value("name", "Mission");
            m.subtitle = jm.value("subtitle", "");
            m.linkedSceneName = jm.value("linked_scene", "");
            m.playerSpawnEntityId = jm.value("player_spawn_id", 0u);
            m.levelEndEntityId = jm.value("level_end_id", 0u);
            m.introCutsceneId = jm.value("intro_cutscene_id", 0u);
            m.onStartActionListId = jm.value("on_start_action_list_id", 0u);
            m.parTimeSec = std::max(10.0f, jm.value("par_time_sec", 120.0f));
            m.requiredStars = std::max(0, jm.value("required_stars", 0));
            m.overrideGameMode = jm.value("override_game_mode", false);

            if (jm.contains("game_mode") && jm["game_mode"].is_object()) {
                const auto& jg = jm["game_mode"];
                m.gameMode.type = ParseGameModeType(jg.value("type", "Campaign"));
                m.gameMode.scoreLimit = jg.value("score_limit", m.gameMode.scoreLimit);
                m.gameMode.timeLimitSec = jg.value("time_limit_sec", m.gameMode.timeLimitSec);
                m.gameMode.totalWaves = jg.value("total_waves", m.gameMode.totalWaves);
                m.gameMode.intermissionSec = jg.value("intermission_sec", m.gameMode.intermissionSec);
            }

            if (jm.contains("mission_entity_ids") && jm["mission_entity_ids"].is_array()) {
                for (const auto& jid : jm["mission_entity_ids"]) {
                    if (jid.is_number_unsigned() || jid.is_number_integer()) {
                        const uint32_t eid = jid.get<uint32_t>();
                        if (eid != 0) m.missionEntityIds.push_back(eid);
                    }
                }
            }
            if (jm.contains("disable_entity_ids") && jm["disable_entity_ids"].is_array()) {
                for (const auto& jid : jm["disable_entity_ids"]) {
                    if (jid.is_number_unsigned() || jid.is_number_integer()) {
                        const uint32_t eid = jid.get<uint32_t>();
                        if (eid != 0) m.disableEntityIds.push_back(eid);
                    }
                }
            }

            if (m.id.empty()) {
                m.id = AllocateUniqueId();
            }
            missions.push_back(std::move(m));
        }
    }

    FPS_LOG_INFO("[CAMPAIGN] Loaded %zu mission definitions from %s", missions.size(), path.c_str());
    return true;
}

bool CampaignDataManager::SaveToJson(const std::string& path) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }

    nlohmann::json root;
    root["version"] = 1;
    nlohmann::json jMissions = nlohmann::json::array();
    for (const auto& m : missions) {
        jMissions.push_back({
            {"id", m.id},
            {"name", m.name},
            {"subtitle", m.subtitle},
            {"linked_scene", m.linkedSceneName},
            {"player_spawn_id", m.playerSpawnEntityId},
            {"level_end_id", m.levelEndEntityId},
            {"intro_cutscene_id", m.introCutsceneId},
            {"on_start_action_list_id", m.onStartActionListId},
            {"par_time_sec", m.parTimeSec},
            {"required_stars", m.requiredStars},
            {"override_game_mode", m.overrideGameMode},
            {"game_mode", {
                {"type", GetGameModeName(m.gameMode.type)},
                {"score_limit", m.gameMode.scoreLimit},
                {"time_limit_sec", m.gameMode.timeLimitSec},
                {"total_waves", m.gameMode.totalWaves},
                {"intermission_sec", m.gameMode.intermissionSec}
            }},
            {"mission_entity_ids", m.missionEntityIds},
            {"disable_entity_ids", m.disableEntityIds}
        });
    }
    root["missions"] = std::move(jMissions);

    std::ofstream os(path, std::ios::trunc);
    if (!os.is_open()) {
        FPS_LOG_ERROR("[CAMPAIGN] Failed to save campaign data JSON: %s", path.c_str());
        return false;
    }
    os << root.dump(2);
    FPS_LOG_INFO("[CAMPAIGN] Saved %zu mission definitions to %s", missions.size(), path.c_str());
    return os.good();
}

const MissionDefinition* CampaignDataManager::FindById(const std::string& id) const {
    for (const auto& m : missions) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

MissionDefinition* CampaignDataManager::FindByIdMutable(const std::string& id) {
    for (auto& m : missions) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

int CampaignDataManager::FindIndexById(const std::string& id) const {
    for (int i = 0; i < static_cast<int>(missions.size()); ++i) {
        if (missions[static_cast<size_t>(i)].id == id) return i;
    }
    return -1;
}

std::string CampaignDataManager::AllocateUniqueId(const std::string& prefix) const {
    for (int idx = 1; idx < 9999; ++idx) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s%02d", prefix.c_str(), idx);
        if (!FindById(buf)) return buf;
    }
    return prefix + "custom";
}

LevelMissionRestoreState CampaignDataManager::CaptureRestoreState(const scene::LevelData& level) {
    LevelMissionRestoreState st{};
    st.valid = true;
    st.originalGameMode = level.gameMode;
    st.originalEnabled.reserve(level.entities.size());
    for (const auto& e : level.entities) {
        st.originalEnabled[e.id] = e.enabled;
    }
    return st;
}

void CampaignDataManager::RestoreLevelState(scene::LevelData& level, const LevelMissionRestoreState& state) {
    if (!state.valid) return;
    level.gameMode = state.originalGameMode;
    for (auto& e : level.entities) {
        auto it = state.originalEnabled.find(e.id);
        if (it != state.originalEnabled.end()) {
            e.enabled = it->second;
        }
    }
}

void CampaignDataManager::ApplyMissionToLevel(const MissionDefinition& mission, scene::LevelData& level) const {
    // 1. Collect entities owned by THIS mission vs entities owned by OTHER missions in the same scene
    std::unordered_set<uint32_t> activeSet(mission.missionEntityIds.begin(), mission.missionEntityIds.end());
    std::unordered_set<uint32_t> disableSet(mission.disableEntityIds.begin(), mission.disableEntityIds.end());
    std::unordered_set<uint32_t> otherMissionsSet;

    for (const auto& other : missions) {
        if (other.id == mission.id) continue;
        if (!mission.linkedSceneName.empty() && !other.linkedSceneName.empty() &&
            other.linkedSceneName != mission.linkedSceneName) {
            continue;
        }
        for (uint32_t eid : other.missionEntityIds) {
            otherMissionsSet.insert(eid);
        }
        if (other.playerSpawnEntityId != 0 && other.playerSpawnEntityId != mission.playerSpawnEntityId) {
            otherMissionsSet.insert(other.playerSpawnEntityId);
        }
        if (other.levelEndEntityId != 0 && other.levelEndEntityId != mission.levelEndEntityId) {
            otherMissionsSet.insert(other.levelEndEntityId);
        }
    }

    // 2. Apply visibility/participation rules across level entities
    for (scene::LevelEntity& e : level.entities) {
        // Explicit PlayerSpawn isolation when mission specifies a spawn point
        if (mission.playerSpawnEntityId != 0 && e.type == scene::EntityType::PlayerSpawn) {
            e.enabled = (e.id == mission.playerSpawnEntityId);
            continue;
        }
        // Explicit LevelEnd isolation when mission specifies an extraction point
        if (mission.levelEndEntityId != 0 && e.type == scene::EntityType::LevelEnd) {
            e.enabled = (e.id == mission.levelEndEntityId);
            continue;
        }

        if (disableSet.count(e.id) > 0) {
            e.enabled = false;
        } else if (activeSet.count(e.id) > 0) {
            e.enabled = true;
        } else if (otherMissionsSet.count(e.id) > 0) {
            e.enabled = false;
        }
    }

    if (mission.overrideGameMode) {
        level.gameMode = mission.gameMode;
    }

    FPS_LOG_INFO("[CAMPAIGN] Applied mission '%s' (%s) to scene '%s' (%zu active, %zu disabled)",
                 mission.name.c_str(), mission.id.c_str(), level.name.c_str(),
                 mission.missionEntityIds.size(), mission.disableEntityIds.size());
}

} // namespace fps::gameplay
