#pragma once

#include <string>
#include <vector>

namespace fps::gameplay {

struct MissionRecord {
    std::string missionKey;
    bool cleared = false;
    int bestStars = 0;       // 0..3
    float bestTimeSec = 0.0f;
    int bestKills = 0;
    int bestHeadshots = 0;
};

struct MissionCompletionResult {
    int earnedStars = 1;
    bool starClear = true;
    bool starSpeed = false;
    bool starMarksman = false;
    bool isNewBestStars = false;
    bool isNewBestTime = false;
    std::string newlyUnlockedLabel;
};

class CampaignProgress {
public:
    std::vector<MissionRecord> missions;
    int careerKills = 0;
    int careerHeadshots = 0;

    [[nodiscard]] int GetTotalStars() const;
    [[nodiscard]] int GetClearedMissionCount() const;
    [[nodiscard]] const MissionRecord* FindMission(const std::string& missionKey) const;

    MissionCompletionResult RecordMissionClear(const std::string& missionKey,
                                               int kills,
                                               int headshots,
                                               float elapsedSec,
                                               float playerHealthFrac,
                                               float parTimeSec = 150.0f);

    [[nodiscard]] int GetWeaponUnlockStars(const std::string& weaponId) const;
    [[nodiscard]] bool IsWeaponUnlocked(const std::string& weaponId) const;

    [[nodiscard]] int GetAttachmentUnlockStars(const std::string& attachmentId) const;
    [[nodiscard]] bool IsAttachmentUnlocked(const std::string& attachmentId) const;

    bool SaveToJson(const std::string& path) const;
    bool LoadFromJson(const std::string& path);

private:
    MissionRecord& GetOrCreateMission(const std::string& missionKey);
};

} // namespace fps::gameplay
