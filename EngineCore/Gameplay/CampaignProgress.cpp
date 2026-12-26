#include "Gameplay/CampaignProgress.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace fps::gameplay {

namespace {

std::string ToLowerCopy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

int CampaignProgress::GetTotalStars() const {
    int total = 0;
    for (const auto& m : missions) {
        total += std::clamp(m.bestStars, 0, 3);
    }
    return total;
}

int CampaignProgress::GetClearedMissionCount() const {
    int count = 0;
    for (const auto& m : missions) {
        if (m.cleared) ++count;
    }
    return count;
}

const MissionRecord* CampaignProgress::FindMission(const std::string& missionKey) const {
    for (const auto& m : missions) {
        if (m.missionKey == missionKey) {
            return &m;
        }
    }
    return nullptr;
}

MissionRecord& CampaignProgress::GetOrCreateMission(const std::string& missionKey) {
    for (auto& m : missions) {
        if (m.missionKey == missionKey) {
            return m;
        }
    }
    MissionRecord rec;
    rec.missionKey = missionKey;
    missions.push_back(std::move(rec));
    return missions.back();
}

MissionCompletionResult CampaignProgress::RecordMissionClear(const std::string& missionKey,
                                                             int kills,
                                                             int headshots,
                                                             float elapsedSec,
                                                             float playerHealthFrac,
                                                             float parTimeSec) {
    const int prevStarsTotal = GetTotalStars();

    MissionCompletionResult res{};
    res.starClear = true;
    res.starSpeed = (elapsedSec > 0.0f && elapsedSec <= parTimeSec);
    res.starMarksman = (headshots >= 2 || playerHealthFrac >= 0.65f);
    res.earnedStars = 1 + (res.starSpeed ? 1 : 0) + (res.starMarksman ? 1 : 0);

    careerKills += std::max(0, kills);
    careerHeadshots += std::max(0, headshots);

    MissionRecord& rec = GetOrCreateMission(missionKey);
    rec.cleared = true;
    if (res.earnedStars > rec.bestStars) {
        rec.bestStars = res.earnedStars;
        res.isNewBestStars = true;
    }
    if (elapsedSec > 0.0f && (rec.bestTimeSec <= 0.0f || elapsedSec < rec.bestTimeSec)) {
        rec.bestTimeSec = elapsedSec;
        res.isNewBestTime = true;
    }
    rec.bestKills = std::max(rec.bestKills, kills);
    rec.bestHeadshots = std::max(rec.bestHeadshots, headshots);

    const int newStarsTotal = GetTotalStars();
    if (prevStarsTotal < 1 && newStarsTotal >= 1) {
        res.newlyUnlockedLabel = "UNLOCKED: SUPPRESSOR & EXTENDED MAG";
    } else if (prevStarsTotal < 2 && newStarsTotal >= 2) {
        res.newlyUnlockedLabel = "UNLOCKED: SNIPER M24 & TACTICAL OPTICS";
    } else if (prevStarsTotal < 4 && newStarsTotal >= 4) {
        res.newlyUnlockedLabel = "UNLOCKED: ELITE ATTACHMENTS";
    }

    return res;
}

int CampaignProgress::GetWeaponUnlockStars(const std::string& weaponId) const {
    const std::string id = ToLowerCopy(weaponId);
    if (id.find("sniper") != std::string::npos || id.find("m24") != std::string::npos) {
        return 2;
    }
    return 0;
}

bool CampaignProgress::IsWeaponUnlocked(const std::string& weaponId) const {
    return GetTotalStars() >= GetWeaponUnlockStars(weaponId);
}

int CampaignProgress::GetAttachmentUnlockStars(const std::string& attachmentId) const {
    const std::string id = ToLowerCopy(attachmentId);
    if (id.empty() || id == "none") return 0;
    if (id.find("suppressor") != std::string::npos || id.find("silencer") != std::string::npos ||
        id.find("ext") != std::string::npos || id.find("drum") != std::string::npos) {
        return 1;
    }
    if (id.find("acog") != std::string::npos || id.find("scope") != std::string::npos ||
        id.find("holo") != std::string::npos) {
        return 2;
    }
    return 0;
}

bool CampaignProgress::IsAttachmentUnlocked(const std::string& attachmentId) const {
    return GetTotalStars() >= GetAttachmentUnlockStars(attachmentId);
}

bool CampaignProgress::SaveToJson(const std::string& path) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }

    nlohmann::json root;
    root["career_kills"] = careerKills;
    root["career_headshots"] = careerHeadshots;
    nlohmann::json jMissions = nlohmann::json::array();
    for (const auto& m : missions) {
        jMissions.push_back({
            {"key", m.missionKey},
            {"cleared", m.cleared},
            {"best_stars", m.bestStars},
            {"best_time_sec", m.bestTimeSec},
            {"best_kills", m.bestKills},
            {"best_headshots", m.bestHeadshots}
        });
    }
    root["missions"] = std::move(jMissions);

    std::ofstream os(path, std::ios::trunc);
    if (!os.is_open()) {
        FPS_LOG_WARN("Failed to save campaign progress: %s", path.c_str());
        return false;
    }
    os << root.dump(2);
    return os.good();
}

bool CampaignProgress::LoadFromJson(const std::string& path) {
    std::ifstream is(path);
    if (!is.is_open()) {
        return false;
    }
    nlohmann::json root;
    try {
        is >> root;
    } catch (const std::exception& e) {
        FPS_LOG_WARN("Campaign progress JSON parse error: %s", e.what());
        return false;
    }

    careerKills = root.value("career_kills", 0);
    careerHeadshots = root.value("career_headshots", 0);
    missions.clear();
    if (root.contains("missions") && root["missions"].is_array()) {
        for (const auto& jm : root["missions"]) {
            if (!jm.is_object()) continue;
            MissionRecord rec;
            rec.missionKey = jm.value("key", "");
            if (rec.missionKey.empty()) continue;
            rec.cleared = jm.value("cleared", false);
            rec.bestStars = std::clamp(jm.value("best_stars", 0), 0, 3);
            rec.bestTimeSec = jm.value("best_time_sec", 0.0f);
            rec.bestKills = jm.value("best_kills", 0);
            rec.bestHeadshots = jm.value("best_headshots", 0);
            missions.push_back(std::move(rec));
        }
    }
    return true;
}

} // namespace fps::gameplay
