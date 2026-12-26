#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace fps::gameplay {

enum class GameModeType : uint8_t {
    FiringRange    = 0,
    CoopWaves      = 1,
    TeamDeathmatch = 2,
    FreeForAll     = 3,
    Domination     = 4,
    Campaign       = 5
};

inline const char* GetGameModeName(GameModeType type) {
    switch (type) {
        case GameModeType::FiringRange:    return "FiringRange";
        case GameModeType::CoopWaves:      return "CoopWaves";
        case GameModeType::TeamDeathmatch: return "TeamDeathmatch";
        case GameModeType::FreeForAll:     return "FreeForAll";
        case GameModeType::Domination:     return "Domination";
        case GameModeType::Campaign:       return "Campaign";
    }
    return "FiringRange";
}

inline GameModeType ParseGameModeType(const std::string& name) {
    if (name == "CoopWaves")      return GameModeType::CoopWaves;
    if (name == "TeamDeathmatch") return GameModeType::TeamDeathmatch;
    if (name == "FreeForAll")     return GameModeType::FreeForAll;
    if (name == "Domination")     return GameModeType::Domination;
    if (name == "Campaign")       return GameModeType::Campaign;
    return GameModeType::FiringRange;
}

struct GameModeConfig {
    GameModeType type = GameModeType::FiringRange;
    int scoreLimit = 10;
    float timeLimitSec = 300.0f; // 0 = unlimited
    int totalWaves = 5;
    float intermissionSec = 3.5f;
};

struct GameModeStatus {
    GameModeType type = GameModeType::FiringRange;
    int score = 0;
    int opponentScore = 0;
    int scoreTarget = 10;
    int currentWave = 1;
    int totalWaves = 5;
    int enemiesAlive = 0;
    float timeRemainingSec = 0.0f;
    bool inIntermission = false;
    float intermissionTimer = 0.0f;
    bool matchComplete = false;
    bool playerWon = false;
    bool enemiesAutoRespawn = true;
    bool objectivesComplete = false;
    std::string bannerText;
    std::string subBannerText;
};

class IGameMode {
public:
    virtual ~IGameMode() = default;

    virtual void OnMatchStart(const GameModeConfig& cfg, int initialEnemyCount) = 0;
    virtual void OnFixedUpdate(float dt, int aliveEnemyCount) = 0;
    virtual void OnEnemyKilled(uint32_t entityId, bool isHeadshot) = 0;
    virtual void OnPlayerKilled() = 0;
    virtual void OnObjectivesUpdated(int /*blueOwned*/, int /*redOwned*/, int /*totalZones*/, int /*blueFlips*/ = 0, int /*redFlips*/ = 0) {}
    virtual void SetHasLevelEndPoint(bool /*hasEndPoint*/) {}
    virtual void OnLevelEndReached() {}

    // Returns wave number (>0) when CoopWaves requests spawning the next wave, else 0
    virtual int ConsumeNextWaveRequest() { return 0; }

    [[nodiscard]] virtual const GameModeStatus& GetStatus() const = 0;
};

std::unique_ptr<IGameMode> CreateGameMode(const GameModeConfig& cfg);

} // namespace fps::gameplay
