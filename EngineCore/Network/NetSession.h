#pragma once

#include "Network/NetProtocol.h"
#include "Network/NetTransport.h"

#include <glm/vec3.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::net {

enum class NetRole : uint8_t {
    None = 0,
    ListenServer,
    DedicatedServer,
    Client
};

struct NetPlayerState {
    uint8_t playerId = 0;
    uint32_t peerId = 0; // 0 for local listen-server host
    std::string name = "Player";
    NetTeam team = NetTeam::Blue;
    bool ready = false;
    bool isHost = false;
    bool alive = true;

    glm::vec3 pos{0.0f, 1.0f, 0.0f};
    glm::vec3 prevPos{0.0f, 1.0f, 0.0f};
    glm::vec3 vel{0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float prevYaw = 0.0f;
    float interpAlpha = 1.0f;

    uint8_t flags = NetFlag_Alive;
    uint8_t weaponSlot = 0;
    float health = 100.0f;
    float maxHealth = 100.0f;
    float armor = 50.0f;
    float maxArmor = 100.0f;
    float respawnTimer = 0.0f;
    int16_t kills = 0;
    int16_t deaths = 0;
    uint16_t pingMs = 0;
};

struct NetReplicatedShot {
    uint8_t shooterId = 0;
    uint8_t weaponSlot = 0;
    bool hasHit = false;
    glm::vec3 origin{0.0f};
    glm::vec3 dir{0.0f, 0.0f, -1.0f};
    glm::vec3 hitPoint{0.0f};
};

struct NetReplicatedDamage {
    uint8_t victimId = 0;
    uint8_t attackerId = 0;
    bool isHeadshot = false;
    bool isKill = false;
    float damage = 0.0f;
    float remainingHealth = 100.0f;
    float remainingArmor = 50.0f;
    glm::vec3 sourcePos{0.0f};
};

struct NetReplicatedRespawn {
    uint8_t playerId = 0;
    glm::vec3 spawnPos{0.0f};
    float yaw = 0.0f;
};

struct NetSpawnPoint {
    glm::vec3 position{0.0f, 1.0f, 0.0f};
    float yaw = 0.0f;
    NetTeam team = NetTeam::None; // None = Any / FFA, Blue = Blue Team, Red = Red Team
};

class NetSession {
public:
    NetSession();
    ~NetSession();

    // Lifecycle
    bool StartListenServer(const std::string& hostName, const std::string& sceneName,
                           NetMatchMode mode = NetMatchMode::PvP_TDM, uint16_t port = kDefaultServerPort);
    bool StartDedicatedServer(const std::string& serverName, const std::string& sceneName,
                              NetMatchMode mode = NetMatchMode::PvP_TDM, uint16_t port = kDefaultServerPort);
    bool ConnectToServer(const std::string& playerName, const std::string& hostIp, uint16_t port = kDefaultServerPort);
    void Disconnect();

    // LAN Discovery (for Lobby browser when not hosting)
    void StartLanDiscovery();
    void StopLanDiscovery();
    [[nodiscard]] const std::vector<DiscoveredLanServer>& GetDiscoveredServers() const { return m_lanServers; }

    // Fixed-step update (call at 60-120 Hz)
    void FixedUpdate(float fixedDt);

    // Lobby controls
    void SetSceneName(const std::string& sceneName);
    void SetSpawnPoints(std::vector<NetSpawnPoint> spawns);
    void SetMatchMode(NetMatchMode mode);
    void CycleMatchMode();
    void ToggleReady();
    void SwitchTeam();
    void StartMatch();

    // Gameplay replication (local player -> server/network)
    void SubmitLocalPlayerState(const glm::vec3& pos, const glm::vec3& vel, float yaw, float pitch,
                                uint8_t flags, uint8_t weaponSlot);
    void SubmitLocalFireEvent(const glm::vec3& origin, const glm::vec3& dir,
                              bool hasHit, const glm::vec3& hitPoint,
                              uint8_t hitPlayerId, bool isHeadshot, float damage, uint8_t weaponSlot);

    // Event consumers for GameRuntime
    bool ConsumeMatchStart(std::string& outSceneName, NetMatchMode& outMode);
    int ConsumeReplicatedShots(NetReplicatedShot* outBuf, int maxCount);
    int ConsumeReplicatedDamages(NetReplicatedDamage* outBuf, int maxCount);
    int ConsumeReplicatedRespawns(NetReplicatedRespawn* outBuf, int maxCount);
    bool ConsumeMatchEnd(NetTeam& outWinnerTeam, uint8_t& outWinnerPlayerId);

    // Queries
    [[nodiscard]] NetRole GetRole() const { return m_role; }
    [[nodiscard]] bool IsActive() const { return m_role != NetRole::None; }
    [[nodiscard]] bool IsServer() const { return m_role == NetRole::ListenServer || m_role == NetRole::DedicatedServer; }
    [[nodiscard]] bool IsConnected() const;
    [[nodiscard]] bool IsMatchStarted() const { return m_matchStarted; }
    [[nodiscard]] uint8_t GetLocalPlayerId() const { return m_localPlayerId; }
    [[nodiscard]] NetMatchMode GetMatchMode() const { return m_matchMode; }
    [[nodiscard]] const std::string& GetSceneName() const { return m_sceneName; }
    [[nodiscard]] const std::string& GetStatusText() const { return m_statusText; }
    [[nodiscard]] int16_t GetBlueScore() const { return m_blueScore; }
    [[nodiscard]] int16_t GetRedScore() const { return m_redScore; }
    [[nodiscard]] uint8_t GetScoreLimit() const { return m_scoreLimit; }
    [[nodiscard]] const std::vector<NetPlayerState>& GetPlayers() const { return m_players; }
    [[nodiscard]] const NetPlayerState* FindPlayer(uint8_t playerId) const;
    [[nodiscard]] glm::vec3 GetInterpolatedPlayerPos(const NetPlayerState& p) const;

private:
    void HandleNetEvent(const NetEvent& ev);
    void HandleServerPacket(uint32_t peerId, const uint8_t* data, size_t size);
    void HandleClientPacket(const uint8_t* data, size_t size);
    void ServerBroadcastLobbyState();
    void ServerBroadcastWorldSnapshot();
    void ServerApplyHit(uint8_t attackerId, uint8_t victimId, float damage, bool isHeadshot, const glm::vec3& sourcePos);
    void ServerStartMatchInternal();
    NetTeam PickBalancedTeam() const;
    NetSpawnPoint PickSpawnTransform(uint8_t playerId, NetTeam team) const;
    glm::vec3 PickSpawnPoint(uint8_t playerId, NetTeam team) const;
    NetPlayerState* FindPlayerMutable(uint8_t playerId);
    NetPlayerState* FindPlayerByPeer(uint32_t peerId);

    NetTransport m_transport;
    NetRole m_role = NetRole::None;
    std::string m_localName = "Player";
    std::string m_sceneName = "CityBlocks";
    std::string m_statusText = "IDLE";
    NetMatchMode m_matchMode = NetMatchMode::PvP_TDM;
    uint8_t m_scoreLimit = 15;
    int16_t m_blueScore = 0;
    int16_t m_redScore = 0;
    bool m_matchStarted = false;
    bool m_matchStartPending = false;
    bool m_matchEndPending = false;
    NetTeam m_winnerTeam = NetTeam::None;
    uint8_t m_winnerPlayerId = 0;

    uint8_t m_localPlayerId = 0;
    uint8_t m_nextPlayerId = 1;
    uint32_t m_tickCounter = 0;
    float m_snapshotTimer = 0.0f;
    float m_lobbySyncTimer = 0.0f;
    float m_lanBeaconTimer = 0.0f;

    std::vector<NetPlayerState> m_players;
    std::vector<NetSpawnPoint> m_spawnPoints;
    std::vector<DiscoveredLanServer> m_lanServers;
    std::vector<NetReplicatedShot> m_pendingShots;
    std::vector<NetReplicatedDamage> m_pendingDamages;
    std::vector<NetReplicatedRespawn> m_pendingRespawns;
};

} // namespace fps::net
