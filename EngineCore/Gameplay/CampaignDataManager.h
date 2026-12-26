#pragma once

#include "Gameplay/GameMode.h"
#include "Scene/LevelData.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace fps::gameplay {

// A single playable campaign mission / sub-level that links to a shared 3D scene
// (allowing multiple small mobile-friendly levels to reuse the same environment,
// lightmaps, UV2 cache, and NavMesh without duplicating assets).
struct MissionDefinition {
    std::string id;                   // Unique mission key (also used by CampaignProgress for 3-star tracking)
    std::string name = "Mission 01";  // Display name shown in Mission Select & HUD
    std::string subtitle;             // Short tactical briefing description
    std::string linkedSceneName;      // Scene name in project.fpsproj.json (e.g., "CityBlocks", "Arena_02")

    uint32_t playerSpawnEntityId = 0; // 0 = scene default PlayerSpawn; >0 = specific PlayerSpawn entity ID
    uint32_t levelEndEntityId = 0;    // 0 = scene default LevelEnd(s); >0 = specific LevelEnd entity ID
    uint32_t introCutsceneId = 0;     // 0 = scene default intro cutscene; >0 = specific CutsceneSequence ID
    uint32_t onStartActionListId = 0; // Optional ActionList ID triggered immediately when mission begins

    float parTimeSec = 120.0f;        // Target clear time for Speed Star
    int requiredStars = 0;            // Campaign stars needed to unlock this mission (0 = unlocked)

    bool overrideGameMode = false;
    GameModeConfig gameMode{};        // Optional per-mission GameMode override

    // Entities belonging to this mission (enemies, triggers, interactions, pickups, barrels, barricades/gates).
    // When this mission activates, entities in other missions' lists for the same scene are automatically disabled.
    std::vector<uint32_t> missionEntityIds;

    // Optional scene entities to explicitly hide/disable during this mission (e.g., open/remove a wall or hide another zone's prop).
    std::vector<uint32_t> disableEntityIds;
};

// Snapshot of a LevelData's authored entity enabled flags & gameMode so applying a mission
// is non-destructive and can be cleanly restored (both in Editor preview and between runtime sub-levels).
struct LevelMissionRestoreState {
    bool valid = false;
    GameModeConfig originalGameMode{};
    std::unordered_map<uint32_t, bool> originalEnabled;
};

class CampaignDataManager {
public:
    std::vector<MissionDefinition> missions;

    bool LoadFromJson(const std::string& path);
    bool SaveToJson(const std::string& path) const;

    [[nodiscard]] const MissionDefinition* FindById(const std::string& id) const;
    [[nodiscard]] MissionDefinition* FindByIdMutable(const std::string& id);
    [[nodiscard]] int FindIndexById(const std::string& id) const;
    [[nodiscard]] std::string AllocateUniqueId(const std::string& prefix = "mission_") const;

    // Captures authored entity enabled flags before mutating a LevelData for a mission
    static LevelMissionRestoreState CaptureRestoreState(const scene::LevelData& level);

    // Restores authored entity enabled flags & gameMode back to their pre-mission state
    static void RestoreLevelState(scene::LevelData& level, const LevelMissionRestoreState& state);

    // Applies `mission` to `level` in-place (enabling its PlayerSpawn, LevelEnd, and missionEntityIds,
    // while disabling entities exclusively owned by other missions in the same linkedSceneName).
    void ApplyMissionToLevel(const MissionDefinition& mission, scene::LevelData& level) const;
};

} // namespace fps::gameplay
