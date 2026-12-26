#include "Gameplay/GameMode.h"

#include <algorithm>
#include <cstdio>

namespace fps::gameplay {

namespace {

std::string FormatClock(float sec) {
    const int total = std::max(0, static_cast<int>(sec + 0.5f));
    const int mins = total / 60;
    const int rem = total % 60;
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, rem);
    return buf;
}

class FiringRangeMode final : public IGameMode {
public:
    void OnMatchStart(const GameModeConfig& cfg, int initialEnemyCount) override {
        m_cfg = cfg;
        m_status = {};
        m_status.type = GameModeType::FiringRange;
        m_status.scoreTarget = std::max(1, cfg.scoreLimit);
        m_status.enemiesAlive = initialEnemyCount;
        m_status.enemiesAutoRespawn = true;
        RefreshBanner();
    }

    void OnFixedUpdate(float, int aliveEnemyCount) override {
        m_status.enemiesAlive = aliveEnemyCount;
        RefreshBanner();
    }

    void OnEnemyKilled(uint32_t, bool) override {
        if (m_status.matchComplete) return;
        ++m_status.score;
        if (m_status.score >= m_status.scoreTarget) {
            m_status.matchComplete = true;
            m_status.playerWon = true;
        }
        RefreshBanner();
    }

    void OnPlayerKilled() override {}
    const GameModeStatus& GetStatus() const override { return m_status; }

private:
    void RefreshBanner() {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "FIRING RANGE  |  KILLS %d / %d", m_status.score, m_status.scoreTarget);
        m_status.bannerText = buf;
        m_status.subBannerText.clear();
    }

    GameModeConfig m_cfg{};
    GameModeStatus m_status{};
};

class CoopWavesMode final : public IGameMode {
public:
    void OnMatchStart(const GameModeConfig& cfg, int initialEnemyCount) override {
        m_cfg = cfg;
        m_status = {};
        m_status.type = GameModeType::CoopWaves;
        m_status.currentWave = 1;
        m_status.totalWaves = std::max(1, cfg.totalWaves);
        m_status.enemiesAlive = initialEnemyCount;
        m_status.enemiesAutoRespawn = false;
        m_nextWaveRequest = 0;
        RefreshBanner();
    }

    void OnFixedUpdate(float dt, int aliveEnemyCount) override {
        m_status.enemiesAlive = aliveEnemyCount;
        if (m_status.matchComplete) return;

        if (m_status.inIntermission) {
            m_status.intermissionTimer -= dt;
            if (m_status.intermissionTimer <= 0.0f) {
                m_status.inIntermission = false;
                ++m_status.currentWave;
                m_nextWaveRequest = m_status.currentWave;
            }
        } else if (aliveEnemyCount <= 0 && m_status.score > 0) {
            if (m_status.currentWave >= m_status.totalWaves) {
                m_status.matchComplete = true;
                m_status.playerWon = true;
            } else {
                m_status.inIntermission = true;
                m_status.intermissionTimer = std::max(1.5f, m_cfg.intermissionSec);
            }
        }
        RefreshBanner();
    }

    void OnEnemyKilled(uint32_t, bool) override {
        if (m_status.matchComplete) return;
        ++m_status.score;
        RefreshBanner();
    }

    void OnPlayerKilled() override {
        ++m_status.opponentScore;
    }

    int ConsumeNextWaveRequest() override {
        const int w = m_nextWaveRequest;
        m_nextWaveRequest = 0;
        return w;
    }

    const GameModeStatus& GetStatus() const override { return m_status; }

private:
    void RefreshBanner() {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "WAVE %d / %d  |  HOSTILES %d",
                      m_status.currentWave, m_status.totalWaves, m_status.enemiesAlive);
        m_status.bannerText = buf;
        if (m_status.inIntermission) {
            char sub[96];
            std::snprintf(sub, sizeof(sub), "WAVE CLEARED! NEXT WAVE IN %.0fS", std::max(1.0f, m_status.intermissionTimer));
            m_status.subBannerText = sub;
        } else {
            m_status.subBannerText.clear();
        }
    }

    GameModeConfig m_cfg{};
    GameModeStatus m_status{};
    int m_nextWaveRequest = 0;
};

class TeamDeathmatchMode final : public IGameMode {
public:
    void OnMatchStart(const GameModeConfig& cfg, int initialEnemyCount) override {
        m_cfg = cfg;
        m_status = {};
        m_status.type = GameModeType::TeamDeathmatch;
        m_status.scoreTarget = std::max(1, cfg.scoreLimit);
        m_status.timeRemainingSec = std::max(0.0f, cfg.timeLimitSec);
        m_status.enemiesAlive = initialEnemyCount;
        m_status.enemiesAutoRespawn = true;
        RefreshBanner();
    }

    void OnFixedUpdate(float dt, int aliveEnemyCount) override {
        m_status.enemiesAlive = aliveEnemyCount;
        if (m_status.matchComplete) return;

        if (m_cfg.timeLimitSec > 0.0f) {
            m_status.timeRemainingSec = std::max(0.0f, m_status.timeRemainingSec - dt);
            if (m_status.timeRemainingSec <= 0.0f) {
                m_status.matchComplete = true;
                m_status.playerWon = (m_status.score >= m_status.opponentScore);
            }
        }
        RefreshBanner();
    }

    void OnEnemyKilled(uint32_t, bool) override {
        if (m_status.matchComplete) return;
        ++m_status.score;
        if (m_status.score >= m_status.scoreTarget) {
            m_status.matchComplete = true;
            m_status.playerWon = true;
        }
        RefreshBanner();
    }

    void OnPlayerKilled() override {
        if (m_status.matchComplete) return;
        ++m_status.opponentScore;
        if (m_status.opponentScore >= m_status.scoreTarget) {
            m_status.matchComplete = true;
            m_status.playerWon = false;
        }
        RefreshBanner();
    }

    const GameModeStatus& GetStatus() const override { return m_status; }

private:
    void RefreshBanner() {
        char buf[96];
        if (m_cfg.timeLimitSec > 0.0f) {
            const std::string clk = FormatClock(m_status.timeRemainingSec);
            std::snprintf(buf, sizeof(buf), "TDM  BLUE %d - %d RED  |  %s",
                          m_status.score, m_status.opponentScore, clk.c_str());
        } else {
            std::snprintf(buf, sizeof(buf), "TDM  BLUE %d - %d RED  (TO %d)",
                          m_status.score, m_status.opponentScore, m_status.scoreTarget);
        }
        m_status.bannerText = buf;
        m_status.subBannerText.clear();
    }

    GameModeConfig m_cfg{};
    GameModeStatus m_status{};
};

class FreeForAllMode final : public IGameMode {
public:
    void OnMatchStart(const GameModeConfig& cfg, int initialEnemyCount) override {
        m_cfg = cfg;
        m_status = {};
        m_status.type = GameModeType::FreeForAll;
        m_status.scoreTarget = std::max(1, cfg.scoreLimit);
        m_status.timeRemainingSec = std::max(0.0f, cfg.timeLimitSec);
        m_status.enemiesAlive = initialEnemyCount;
        m_status.enemiesAutoRespawn = true;
        RefreshBanner();
    }

    void OnFixedUpdate(float dt, int aliveEnemyCount) override {
        m_status.enemiesAlive = aliveEnemyCount;
        if (m_status.matchComplete) return;

        if (m_cfg.timeLimitSec > 0.0f) {
            m_status.timeRemainingSec = std::max(0.0f, m_status.timeRemainingSec - dt);
            if (m_status.timeRemainingSec <= 0.0f) {
                m_status.matchComplete = true;
                m_status.playerWon = (m_status.score >= m_status.opponentScore);
            }
        }
        RefreshBanner();
    }

    void OnEnemyKilled(uint32_t, bool isHeadshot) override {
        if (m_status.matchComplete) return;
        m_status.score += isHeadshot ? 2 : 1; // Headshot bonus in FFA!
        if (m_status.score >= m_status.scoreTarget) {
            m_status.matchComplete = true;
            m_status.playerWon = true;
        }
        RefreshBanner();
    }

    void OnPlayerKilled() override {
        if (m_status.matchComplete) return;
        ++m_status.opponentScore;
        RefreshBanner();
    }

    const GameModeStatus& GetStatus() const override { return m_status; }

private:
    void RefreshBanner() {
        char buf[96];
        if (m_cfg.timeLimitSec > 0.0f) {
            const std::string clk = FormatClock(m_status.timeRemainingSec);
            std::snprintf(buf, sizeof(buf), "FFA  SCORE %d / %d  |  %s",
                          m_status.score, m_status.scoreTarget, clk.c_str());
        } else {
            std::snprintf(buf, sizeof(buf), "FFA  SCORE %d / %d",
                          m_status.score, m_status.scoreTarget);
        }
        m_status.bannerText = buf;
        m_status.subBannerText.clear();
    }

    GameModeConfig m_cfg{};
    GameModeStatus m_status{};
};

class DominationMode final : public IGameMode {
public:
    void OnMatchStart(const GameModeConfig& cfg, int initialEnemyCount) override {
        m_cfg = cfg;
        m_status = {};
        m_status.type = GameModeType::Domination;
        m_status.scoreTarget = std::max(10, cfg.scoreLimit);
        m_status.timeRemainingSec = std::max(0.0f, cfg.timeLimitSec);
        m_status.enemiesAlive = initialEnemyCount;
        m_status.enemiesAutoRespawn = true;
        m_blueZones = 0;
        m_redZones = 0;
        m_totalZones = 0;
        m_tickAccum = 0.0f;
        RefreshBanner();
    }

    void OnFixedUpdate(float dt, int aliveEnemyCount) override {
        m_status.enemiesAlive = aliveEnemyCount;
        if (m_status.matchComplete) return;

        m_tickAccum += dt;
        if (m_tickAccum >= 1.5f) {
            m_tickAccum -= 1.5f;
            m_status.score += m_blueZones;
            m_status.opponentScore += m_redZones;
            CheckVictory();
        }

        if (!m_status.matchComplete && m_cfg.timeLimitSec > 0.0f) {
            m_status.timeRemainingSec = std::max(0.0f, m_status.timeRemainingSec - dt);
            if (m_status.timeRemainingSec <= 0.0f) {
                m_status.matchComplete = true;
                m_status.playerWon = (m_status.score >= m_status.opponentScore);
            }
        }
        RefreshBanner();
    }

    void OnObjectivesUpdated(int blueOwned, int redOwned, int totalZones, int blueFlips, int redFlips) override {
        m_blueZones = blueOwned;
        m_redZones = redOwned;
        m_totalZones = totalZones;
        if (!m_status.matchComplete) {
            if (blueFlips > 0) m_status.score += blueFlips * 5;
            if (redFlips > 0)  m_status.opponentScore += redFlips * 5;
            CheckVictory();
        }
        RefreshBanner();
    }

    void OnEnemyKilled(uint32_t, bool) override {
        if (m_status.matchComplete) return;
        ++m_status.score;
        CheckVictory();
        RefreshBanner();
    }

    void OnPlayerKilled() override {
        if (m_status.matchComplete) return;
        ++m_status.opponentScore;
        CheckVictory();
        RefreshBanner();
    }

    const GameModeStatus& GetStatus() const override { return m_status; }

private:
    void CheckVictory() {
        if (m_status.score >= m_status.scoreTarget) {
            m_status.matchComplete = true;
            m_status.playerWon = true;
        } else if (m_status.opponentScore >= m_status.scoreTarget) {
            m_status.matchComplete = true;
            m_status.playerWon = false;
        }
    }

    void RefreshBanner() {
        char buf[128];
        if (m_cfg.timeLimitSec > 0.0f) {
            const std::string clk = FormatClock(m_status.timeRemainingSec);
            std::snprintf(buf, sizeof(buf), "DOM  BLUE %d - %d RED  |  ZONES %d/%d  |  %s",
                          m_status.score, m_status.opponentScore, m_blueZones, m_totalZones, clk.c_str());
        } else {
            std::snprintf(buf, sizeof(buf), "DOM  BLUE %d - %d RED  |  ZONES %d/%d (TO %d)",
                          m_status.score, m_status.opponentScore, m_blueZones, m_totalZones, m_status.scoreTarget);
        }
        m_status.bannerText = buf;
        m_status.subBannerText.clear();
    }

    GameModeConfig m_cfg{};
    GameModeStatus m_status{};
    int m_blueZones = 0;
    int m_redZones = 0;
    int m_totalZones = 0;
    float m_tickAccum = 0.0f;
};

class CampaignMode final : public IGameMode {
public:
    void OnMatchStart(const GameModeConfig& cfg, int initialEnemyCount) override {
        m_cfg = cfg;
        m_status = {};
        m_status.type = GameModeType::Campaign;
        m_status.enemiesAlive = initialEnemyCount;
        m_status.enemiesAutoRespawn = false;
        m_status.objectivesComplete = false;
        m_initialEnemies = initialEnemyCount;
        m_blueZones = 0;
        m_totalZones = 0;
        m_hasEndPoint = false;
        EvaluateObjectives();
        RefreshBanner();
    }

    void SetHasLevelEndPoint(bool hasEndPoint) override {
        m_hasEndPoint = hasEndPoint;
        EvaluateObjectives();
        RefreshBanner();
    }

    void OnFixedUpdate(float, int aliveEnemyCount) override {
        m_status.enemiesAlive = aliveEnemyCount;
        if (m_status.matchComplete) return;
        EvaluateObjectives();
        RefreshBanner();
    }

    void OnObjectivesUpdated(int blueOwned, int, int totalZones, int, int) override {
        m_blueZones = blueOwned;
        m_totalZones = totalZones;
        if (m_status.matchComplete) return;
        EvaluateObjectives();
        RefreshBanner();
    }

    void OnEnemyKilled(uint32_t, bool) override {
        if (m_status.matchComplete) return;
        ++m_status.score;
        EvaluateObjectives();
        RefreshBanner();
    }

    void OnPlayerKilled() override {
        if (m_status.matchComplete) return;
        ++m_status.opponentScore;
        m_status.matchComplete = true;
        m_status.playerWon = false;
        RefreshBanner();
    }

    void OnLevelEndReached() override {
        if (m_status.matchComplete) return;
        if (m_status.objectivesComplete) {
            m_status.matchComplete = true;
            m_status.playerWon = true;
            RefreshBanner();
        }
    }

    const GameModeStatus& GetStatus() const override { return m_status; }

private:
    void EvaluateObjectives() {
        const bool enemiesDone = (m_initialEnemies <= 0 || m_status.enemiesAlive <= 0);
        const bool zonesDone   = (m_totalZones <= 0 || m_blueZones >= m_totalZones);
        m_status.objectivesComplete = (enemiesDone && zonesDone);
        if (m_status.objectivesComplete && !m_hasEndPoint && (m_initialEnemies > 0 || m_totalZones > 0)) {
            m_status.matchComplete = true;
            m_status.playerWon = true;
        }
    }

    void RefreshBanner() {
        char buf[128];
        if (m_status.objectivesComplete) {
            if (m_hasEndPoint) {
                std::snprintf(buf, sizeof(buf), "OBJECTIVES COMPLETE  |  REACH EXTRACTION POINT");
                m_status.bannerText = buf;
                m_status.subBannerText = "PROCEED TO THE GREEN EXTRACTION BEACON";
            } else {
                std::snprintf(buf, sizeof(buf), "MISSION COMPLETE");
                m_status.bannerText = buf;
                m_status.subBannerText.clear();
            }
        } else if (m_totalZones > 0 && m_initialEnemies > 0) {
            std::snprintf(buf, sizeof(buf), "OBJECTIVE  |  HOSTILES %d  |  ZONES %d/%d",
                          m_status.enemiesAlive, m_blueZones, m_totalZones);
            m_status.bannerText = buf;
            m_status.subBannerText = m_hasEndPoint ? "CLEAR AREA & SECURE ZONES TO UNLOCK EXTRACTION" : "";
        } else if (m_totalZones > 0) {
            std::snprintf(buf, sizeof(buf), "OBJECTIVE  |  SECURE ZONES %d / %d", m_blueZones, m_totalZones);
            m_status.bannerText = buf;
            m_status.subBannerText = m_hasEndPoint ? "CAPTURE ALL ZONES TO UNLOCK EXTRACTION" : "";
        } else {
            std::snprintf(buf, sizeof(buf), "OBJECTIVE  |  ELIMINATE HOSTILES (%d REMAINING)", m_status.enemiesAlive);
            m_status.bannerText = buf;
            m_status.subBannerText = m_hasEndPoint ? "CLEAR ALL HOSTILES TO UNLOCK EXTRACTION" : "";
        }
    }

    GameModeConfig m_cfg{};
    GameModeStatus m_status{};
    int m_initialEnemies = 0;
    int m_blueZones = 0;
    int m_totalZones = 0;
    bool m_hasEndPoint = false;
};

} // namespace

std::unique_ptr<IGameMode> CreateGameMode(const GameModeConfig& cfg) {
    switch (cfg.type) {
        case GameModeType::CoopWaves:      return std::make_unique<CoopWavesMode>();
        case GameModeType::TeamDeathmatch: return std::make_unique<TeamDeathmatchMode>();
        case GameModeType::FreeForAll:     return std::make_unique<FreeForAllMode>();
        case GameModeType::Domination:     return std::make_unique<DominationMode>();
        case GameModeType::Campaign:       return std::make_unique<CampaignMode>();
        case GameModeType::FiringRange:
        default:                           return std::make_unique<FiringRangeMode>();
    }
}

} // namespace fps::gameplay
