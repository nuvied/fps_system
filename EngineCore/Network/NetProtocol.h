#pragma once

#include <glm/vec3.hpp>
#include <cstdint>
#include <cstring>

namespace fps::net {

constexpr uint16_t kNetProtocolVersion = 1u;
constexpr uint16_t kDefaultServerPort  = 27015u;
constexpr uint16_t kLanDiscoveryPort   = 27016u;
constexpr uint32_t kLanBeaconMagic     = 0x4650534Cu; // "FPSL"
constexpr int      kMaxNetPlayers      = 8;

constexpr uint8_t kChannelReliable   = 0;
constexpr uint8_t kChannelUnreliable = 1;
constexpr uint8_t kChannelCount      = 2;

enum class NetMatchMode : uint8_t {
    CoopPvE = 0,
    PvP_TDM = 1,
    PvP_FFA = 2
};

inline const char* GetNetMatchModeName(NetMatchMode m) {
    switch (m) {
        case NetMatchMode::CoopPvE: return "CO-OP PVE";
        case NetMatchMode::PvP_TDM: return "PVP: TEAM DEATHMATCH";
        case NetMatchMode::PvP_FFA: return "PVP: FREE FOR ALL";
    }
    return "CO-OP PVE";
}

enum class NetTeam : uint8_t {
    None = 0,
    Blue = 1,
    Red  = 2
};

enum NetPlayerFlags : uint8_t {
    NetFlag_None      = 0,
    NetFlag_Crouching = 1 << 0,
    NetFlag_Sprinting = 1 << 1,
    NetFlag_Sliding   = 1 << 2,
    NetFlag_Ads       = 1 << 3,
    NetFlag_Firing    = 1 << 4,
    NetFlag_Reloading = 1 << 5,
    NetFlag_Alive     = 1 << 6
};

enum class NetPacketType : uint8_t {
    C2S_Hello        = 1,
    S2C_Welcome      = 2,
    S2C_LobbyState   = 3,
    C2S_LobbyAction  = 4,
    S2C_MatchStart   = 5,
    C2S_PlayerState  = 6,
    S2C_WorldSnapshot = 7,
    C2S_FireEvent    = 8,
    S2C_FireEvent    = 9,
    S2C_DamageEvent  = 10,
    S2C_RespawnEvent = 11,
    S2C_MatchEnd     = 12
};

#pragma pack(push, 1)

struct NetPacketHeader {
    NetPacketType type = NetPacketType::C2S_Hello;
    uint8_t reserved = 0;
};

struct PktC2S_Hello {
    NetPacketHeader hdr{NetPacketType::C2S_Hello, 0};
    uint16_t protocolVersion = kNetProtocolVersion;
    char playerName[24] = {};
};

struct PktS2C_Welcome {
    NetPacketHeader hdr{NetPacketType::S2C_Welcome, 0};
    uint8_t assignedPlayerId = 0;
    uint8_t matchMode = 0;
    uint8_t matchStarted = 0;
    uint8_t maxPlayers = kMaxNetPlayers;
    char sceneName[32] = {};
};

struct NetLobbyPlayerEntry {
    uint8_t playerId = 0;
    uint8_t team = 0;
    uint8_t ready = 0;
    uint8_t isHost = 0;
    int16_t kills = 0;
    int16_t deaths = 0;
    uint16_t pingMs = 0;
    char name[24] = {};
};

struct PktS2C_LobbyState {
    NetPacketHeader hdr{NetPacketType::S2C_LobbyState, 0};
    uint8_t matchMode = 0;
    uint8_t matchStarted = 0;
    uint8_t playerCount = 0;
    uint8_t scoreLimit = 15;
    int16_t blueScore = 0;
    int16_t redScore = 0;
    char sceneName[32] = {};
    NetLobbyPlayerEntry players[kMaxNetPlayers]{};
};

enum class LobbyActionKind : uint8_t {
    ToggleReady = 0,
    SwitchTeam  = 1,
    CycleMode   = 2,
    StartMatch  = 3
};

struct PktC2S_LobbyAction {
    NetPacketHeader hdr{NetPacketType::C2S_LobbyAction, 0};
    uint8_t action = 0;
    uint8_t param = 0;
};

struct PktS2C_MatchStart {
    NetPacketHeader hdr{NetPacketType::S2C_MatchStart, 0};
    uint8_t matchMode = 0;
    uint8_t scoreLimit = 15;
    uint32_t matchSeed = 1;
    char sceneName[32] = {};
};

struct PktC2S_PlayerState {
    NetPacketHeader hdr{NetPacketType::C2S_PlayerState, 0};
    uint32_t clientTick = 0;
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float vel[3] = {0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    uint8_t flags = NetFlag_Alive;
    uint8_t weaponSlot = 0;
};

struct NetPlayerSnapshot {
    uint8_t playerId = 0;
    uint8_t team = 0;
    uint8_t flags = 0;
    uint8_t weaponSlot = 0;
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    uint8_t health = 100;
    uint8_t armor = 50;
    int16_t kills = 0;
    int16_t deaths = 0;
};

struct PktS2C_WorldSnapshot {
    NetPacketHeader hdr{NetPacketType::S2C_WorldSnapshot, 0};
    uint32_t serverTick = 0;
    int16_t blueScore = 0;
    int16_t redScore = 0;
    uint8_t playerCount = 0;
    NetPlayerSnapshot players[kMaxNetPlayers]{};
};

struct PktC2S_FireEvent {
    NetPacketHeader hdr{NetPacketType::C2S_FireEvent, 0};
    uint32_t clientTick = 0;
    float origin[3] = {0.0f, 0.0f, 0.0f};
    float dir[3] = {0.0f, 0.0f, -1.0f};
    float hitPoint[3] = {0.0f, 0.0f, 0.0f};
    uint8_t hasHit = 0;
    uint8_t hitPlayerId = 0; // Non-zero if client hit a remote player hitbox
    uint8_t isHeadshot = 0;
    uint8_t weaponSlot = 0;
    float damage = 28.0f;
};

struct PktS2C_FireEvent {
    NetPacketHeader hdr{NetPacketType::S2C_FireEvent, 0};
    uint8_t shooterId = 0;
    uint8_t weaponSlot = 0;
    uint8_t hasHit = 0;
    uint8_t reserved = 0;
    float origin[3] = {0.0f, 0.0f, 0.0f};
    float dir[3] = {0.0f, 0.0f, -1.0f};
    float hitPoint[3] = {0.0f, 0.0f, 0.0f};
};

struct PktS2C_DamageEvent {
    NetPacketHeader hdr{NetPacketType::S2C_DamageEvent, 0};
    uint8_t victimId = 0;
    uint8_t attackerId = 0;
    uint8_t isHeadshot = 0;
    uint8_t isKill = 0;
    float damage = 0.0f;
    float remainingHealth = 100.0f;
    float remainingArmor = 50.0f;
    float sourcePos[3] = {0.0f, 0.0f, 0.0f};
};

struct PktS2C_RespawnEvent {
    NetPacketHeader hdr{NetPacketType::S2C_RespawnEvent, 0};
    uint8_t playerId = 0;
    uint8_t reserved[3] = {};
    float spawnPos[3] = {0.0f, 0.0f, 0.0f};
    float yaw = 0.0f;
};

struct PktS2C_MatchEnd {
    NetPacketHeader hdr{NetPacketType::S2C_MatchEnd, 0};
    uint8_t winnerTeam = 0;
    uint8_t winnerPlayerId = 0;
    int16_t blueScore = 0;
    int16_t redScore = 0;
};

// Lightweight LAN discovery UDP beacon packet
struct LanBeaconPacket {
    uint32_t magic = kLanBeaconMagic;
    uint16_t protocolVersion = kNetProtocolVersion;
    uint16_t gamePort = kDefaultServerPort;
    uint8_t playerCount = 0;
    uint8_t maxPlayers = kMaxNetPlayers;
    uint8_t matchMode = 0;
    uint8_t matchStarted = 0;
    char hostName[24] = {};
    char sceneName[32] = {};
};

#pragma pack(pop)

inline void CopyFixedStr(char* dst, size_t dstCap, const char* src) {
    if (!dst || dstCap == 0) return;
    std::memset(dst, 0, dstCap);
    if (!src) return;
    std::strncpy(dst, src, dstCap - 1);
}

} // namespace fps::net
