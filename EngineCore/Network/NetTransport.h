#pragma once

#include "Network/NetProtocol.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fps::net {

enum class NetEventKind : uint8_t {
    Connected,
    Disconnected,
    PacketReceived
};

struct NetEvent {
    NetEventKind kind = NetEventKind::PacketReceived;
    uint32_t peerId = 0;
    uint8_t channel = 0;
    const uint8_t* data = nullptr;
    size_t size = 0;
};

struct DiscoveredLanServer {
    std::string ip;
    uint16_t port = kDefaultServerPort;
    std::string hostName;
    std::string sceneName;
    NetMatchMode matchMode = NetMatchMode::PvP_TDM;
    uint8_t playerCount = 0;
    uint8_t maxPlayers = kMaxNetPlayers;
    bool matchStarted = false;
    float timeSinceSeen = 0.0f;
};

class NetTransport {
public:
    NetTransport();
    ~NetTransport();

    NetTransport(const NetTransport&) = delete;
    NetTransport& operator=(const NetTransport&) = delete;

    static bool InitializeGlobal();
    static void ShutdownGlobal();

    bool HostServer(uint16_t port = kDefaultServerPort, size_t maxClients = kMaxNetPlayers);
    bool ConnectClient(const std::string& hostIp, uint16_t port = kDefaultServerPort);
    void Shutdown();

    [[nodiscard]] bool IsActive() const;
    [[nodiscard]] bool IsServer() const;
    [[nodiscard]] bool IsClientConnected() const;
    [[nodiscard]] uint16_t GetLocalPort() const;

    void SendToPeer(uint32_t peerId, const void* data, size_t size, bool reliable, uint8_t channel = kChannelReliable);
    void Broadcast(const void* data, size_t size, bool reliable, uint8_t channel = kChannelReliable, uint32_t excludePeerId = 0);
    void DisconnectPeer(uint32_t peerId);

    void Poll(const std::function<void(const NetEvent&)>& callback);
    [[nodiscard]] uint32_t GetPeerPingMs(uint32_t peerId) const;

    // Lightweight LAN UDP broadcast discovery (port 27016)
    bool StartLanBeaconListener();
    void StopLanBeaconListener();
    void SendLanBeacon(const LanBeaconPacket& beacon);
    void PollLanBeacons(float dt, std::vector<DiscoveredLanServer>& servers);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace fps::net
