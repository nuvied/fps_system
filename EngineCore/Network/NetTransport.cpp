#include "Network/NetTransport.h"
#include "Core/Log.h"

#include <enet/enet.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidNativeSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using NativeSocket = int;
constexpr NativeSocket kInvalidNativeSocket = -1;
#endif

#include <algorithm>
#include <atomic>
#include <cstring>
#include <unordered_map>

namespace fps::net {

namespace {
std::atomic<int> g_enetRefCount{0};

void CloseNativeSocket(NativeSocket& s) {
    if (s == kInvalidNativeSocket) return;
#if defined(_WIN32)
    closesocket(s);
#else
    close(s);
#endif
    s = kInvalidNativeSocket;
}

void SetSocketNonBlocking(NativeSocket s) {
#if defined(_WIN32)
    u_long mode = 1;
    ioctlsocket(s, FIONBIO, &mode);
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(s, F_SETFL, flags | O_NONBLOCK);
    }
#endif
}
} // namespace

struct NetTransport::Impl {
    ENetHost* host = nullptr;
    ENetPeer* serverPeer = nullptr; // Client-only handle to connected server
    bool isServer = false;
    bool clientConnected = false;
    uint16_t localPort = 0;
    uint32_t nextPeerId = 1;
    std::unordered_map<uint32_t, ENetPeer*> peersById;

    NativeSocket lanBroadcastSock = kInvalidNativeSocket;
    NativeSocket lanListenSock = kInvalidNativeSocket;
};

NetTransport::NetTransport() : m_impl(std::make_unique<Impl>()) {}

NetTransport::~NetTransport() {
    Shutdown();
}

bool NetTransport::InitializeGlobal() {
    if (g_enetRefCount.fetch_add(1) == 0) {
        if (enet_initialize() != 0) {
            g_enetRefCount.fetch_sub(1);
            FPS_LOG_ERROR("[NET] enet_initialize() failed");
            return false;
        }
        FPS_LOG_INFO("[NET] ENet initialized");
    }
    return true;
}

void NetTransport::ShutdownGlobal() {
    if (g_enetRefCount.fetch_sub(1) == 1) {
        enet_deinitialize();
        FPS_LOG_INFO("[NET] ENet deinitialized");
    }
}

bool NetTransport::HostServer(uint16_t port, size_t maxClients) {
    Shutdown();
    if (!InitializeGlobal()) return false;

    ENetAddress addr{};
    addr.host = ENET_HOST_ANY;
    addr.port = port;

    m_impl->host = enet_host_create(&addr, maxClients, kChannelCount, 0, 0);
    if (!m_impl->host) {
        FPS_LOG_ERROR("[NET] Failed to create ENet server on UDP port %u", static_cast<unsigned>(port));
        return false;
    }

    m_impl->isServer = true;
    m_impl->clientConnected = false;
    m_impl->localPort = port;
    m_impl->nextPeerId = 1;
    m_impl->peersById.clear();

    // Open UDP broadcast socket for LAN discovery beacons
    m_impl->lanBroadcastSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_impl->lanBroadcastSock != kInvalidNativeSocket) {
        int bcast = 1;
        setsockopt(m_impl->lanBroadcastSock, SOL_SOCKET, SO_BROADCAST,
                   reinterpret_cast<const char*>(&bcast), sizeof(bcast));
        SetSocketNonBlocking(m_impl->lanBroadcastSock);
    }

    FPS_LOG_INFO("[NET] Hosting ENet server on UDP port %u (max %zu peers)", static_cast<unsigned>(port), maxClients);
    return true;
}

bool NetTransport::ConnectClient(const std::string& hostIp, uint16_t port) {
    Shutdown();
    if (!InitializeGlobal()) return false;

    m_impl->host = enet_host_create(nullptr, 1, kChannelCount, 0, 0);
    if (!m_impl->host) {
        FPS_LOG_ERROR("[NET] Failed to create ENet client host");
        return false;
    }

    ENetAddress addr{};
    if (enet_address_set_host(&addr, hostIp.c_str()) != 0) {
        FPS_LOG_ERROR("[NET] Failed to resolve host '%s'", hostIp.c_str());
        Shutdown();
        return false;
    }
    addr.port = port;

    m_impl->serverPeer = enet_host_connect(m_impl->host, &addr, kChannelCount, 0);
    if (!m_impl->serverPeer) {
        FPS_LOG_ERROR("[NET] Failed to initiate ENet connection to %s:%u", hostIp.c_str(), static_cast<unsigned>(port));
        Shutdown();
        return false;
    }

    m_impl->isServer = false;
    m_impl->clientConnected = false;
    m_impl->localPort = port;
    m_impl->serverPeer->data = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
    m_impl->peersById.clear();
    m_impl->peersById[1] = m_impl->serverPeer;

    FPS_LOG_INFO("[NET] Connecting to %s:%u...", hostIp.c_str(), static_cast<unsigned>(port));
    return true;
}

void NetTransport::Shutdown() {
    StopLanBeaconListener();
    CloseNativeSocket(m_impl->lanBroadcastSock);

    if (m_impl->host) {
        if (!m_impl->isServer && m_impl->serverPeer) {
            enet_peer_disconnect_now(m_impl->serverPeer, 0);
        } else if (m_impl->isServer) {
            for (auto& [id, peer] : m_impl->peersById) {
                if (peer) enet_peer_disconnect_now(peer, 0);
            }
        }
        enet_host_flush(m_impl->host);
        enet_host_destroy(m_impl->host);
        m_impl->host = nullptr;
    }
    m_impl->serverPeer = nullptr;
    m_impl->peersById.clear();
    m_impl->isServer = false;
    m_impl->clientConnected = false;
    m_impl->localPort = 0;
}

bool NetTransport::IsActive() const {
    return m_impl->host != nullptr;
}

bool NetTransport::IsServer() const {
    return m_impl->host != nullptr && m_impl->isServer;
}

bool NetTransport::IsClientConnected() const {
    return m_impl->host != nullptr && !m_impl->isServer && m_impl->clientConnected;
}

uint16_t NetTransport::GetLocalPort() const {
    return m_impl->localPort;
}

void NetTransport::SendToPeer(uint32_t peerId, const void* data, size_t size, bool reliable, uint8_t channel) {
    if (!m_impl->host || !data || size == 0) return;
    auto it = m_impl->peersById.find(peerId);
    if (it == m_impl->peersById.end() || !it->second) return;

    const enet_uint32 flags = reliable ? ENET_PACKET_FLAG_RELIABLE : 0u;
    ENetPacket* pkt = enet_packet_create(data, size, flags);
    if (pkt) {
        enet_peer_send(it->second, channel < kChannelCount ? channel : kChannelReliable, pkt);
    }
}

void NetTransport::Broadcast(const void* data, size_t size, bool reliable, uint8_t channel, uint32_t excludePeerId) {
    if (!m_impl->host || !m_impl->isServer || !data || size == 0) return;
    for (const auto& [id, peer] : m_impl->peersById) {
        if (!peer || id == excludePeerId) continue;
        const enet_uint32 flags = reliable ? ENET_PACKET_FLAG_RELIABLE : 0u;
        ENetPacket* pkt = enet_packet_create(data, size, flags);
        if (pkt) {
            enet_peer_send(peer, channel < kChannelCount ? channel : kChannelReliable, pkt);
        }
    }
}

void NetTransport::DisconnectPeer(uint32_t peerId) {
    auto it = m_impl->peersById.find(peerId);
    if (it != m_impl->peersById.end() && it->second) {
        enet_peer_disconnect(it->second, 0);
    }
}

void NetTransport::Poll(const std::function<void(const NetEvent&)>& callback) {
    if (!m_impl->host) return;

    ENetEvent ev{};
    while (enet_host_service(m_impl->host, &ev, 0) > 0) {
        switch (ev.type) {
            case ENET_EVENT_TYPE_CONNECT: {
                uint32_t pid = 1;
                if (m_impl->isServer) {
                    pid = m_impl->nextPeerId++;
                    ev.peer->data = reinterpret_cast<void*>(static_cast<uintptr_t>(pid));
                    m_impl->peersById[pid] = ev.peer;
                    char ipBuf[64] = {};
                    enet_address_get_host_ip(&ev.peer->address, ipBuf, sizeof(ipBuf));
                    FPS_LOG_INFO("[NET] Peer #%u connected from %s:%u", pid, ipBuf, static_cast<unsigned>(ev.peer->address.port));
                } else {
                    m_impl->clientConnected = true;
                    pid = 1;
                    FPS_LOG_INFO("[NET] Connected to server");
                }
                if (callback) {
                    callback({NetEventKind::Connected, pid, 0, nullptr, 0});
                }
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE: {
                const uint32_t pid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ev.peer->data));
                if (callback && ev.packet && ev.packet->data && ev.packet->dataLength > 0) {
                    callback({NetEventKind::PacketReceived, pid, ev.channelID, ev.packet->data, ev.packet->dataLength});
                }
                enet_packet_destroy(ev.packet);
                break;
            }
            case ENET_EVENT_TYPE_DISCONNECT: {
                const uint32_t pid = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ev.peer->data));
                if (m_impl->isServer) {
                    m_impl->peersById.erase(pid);
                    FPS_LOG_INFO("[NET] Peer #%u disconnected", pid);
                } else {
                    m_impl->clientConnected = false;
                    m_impl->serverPeer = nullptr;
                    m_impl->peersById.clear();
                    FPS_LOG_INFO("[NET] Disconnected from server");
                }
                ev.peer->data = nullptr;
                if (callback) {
                    callback({NetEventKind::Disconnected, pid, 0, nullptr, 0});
                }
                break;
            }
            default:
                break;
        }
    }
}

uint32_t NetTransport::GetPeerPingMs(uint32_t peerId) const {
    auto it = m_impl->peersById.find(peerId);
    if (it != m_impl->peersById.end() && it->second) {
        return it->second->roundTripTime;
    }
    return 0;
}

bool NetTransport::StartLanBeaconListener() {
    if (m_impl->lanListenSock != kInvalidNativeSocket) return true;
    InitializeGlobal();

    NativeSocket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidNativeSocket) return false;

    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(kLanDiscoveryPort);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        CloseNativeSocket(s);
        return false;
    }
    SetSocketNonBlocking(s);
    m_impl->lanListenSock = s;
    return true;
}

void NetTransport::StopLanBeaconListener() {
    CloseNativeSocket(m_impl->lanListenSock);
}

void NetTransport::SendLanBeacon(const LanBeaconPacket& beacon) {
    if (m_impl->lanBroadcastSock == kInvalidNativeSocket) return;
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(kLanDiscoveryPort);
    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    sendto(m_impl->lanBroadcastSock,
           reinterpret_cast<const char*>(&beacon),
           static_cast<int>(sizeof(beacon)),
           0,
           reinterpret_cast<const sockaddr*>(&dst),
           sizeof(dst));
}

void NetTransport::PollLanBeacons(float dt, std::vector<DiscoveredLanServer>& servers) {
    for (auto& s : servers) {
        s.timeSinceSeen += dt;
    }
    servers.erase(
        std::remove_if(servers.begin(), servers.end(),
                       [](const DiscoveredLanServer& s) { return s.timeSinceSeen > 4.0f; }),
        servers.end());

    if (m_impl->lanListenSock == kInvalidNativeSocket) return;

    for (int iter = 0; iter < 16; ++iter) {
        LanBeaconPacket pkt{};
        sockaddr_in from{};
#if defined(_WIN32)
        int fromLen = sizeof(from);
#else
        socklen_t fromLen = sizeof(from);
#endif
        const int n = recvfrom(m_impl->lanListenSock,
                               reinterpret_cast<char*>(&pkt),
                               static_cast<int>(sizeof(pkt)),
                               0,
                               reinterpret_cast<sockaddr*>(&from),
                               &fromLen);
        if (n < static_cast<int>(sizeof(LanBeaconPacket))) break;
        if (pkt.magic != kLanBeaconMagic || pkt.protocolVersion != kNetProtocolVersion) continue;

        char ipBuf[64] = {};
        inet_ntop(AF_INET, &from.sin_addr, ipBuf, sizeof(ipBuf));
        const std::string ipStr = ipBuf;

        pkt.hostName[sizeof(pkt.hostName) - 1] = '\0';
        pkt.sceneName[sizeof(pkt.sceneName) - 1] = '\0';

        auto it = std::find_if(servers.begin(), servers.end(), [&](const DiscoveredLanServer& s) {
            return s.ip == ipStr && s.port == pkt.gamePort;
        });
        if (it == servers.end()) {
            DiscoveredLanServer entry{};
            entry.ip = ipStr;
            entry.port = pkt.gamePort;
            entry.hostName = pkt.hostName;
            entry.sceneName = pkt.sceneName;
            entry.matchMode = static_cast<NetMatchMode>(pkt.matchMode);
            entry.playerCount = pkt.playerCount;
            entry.maxPlayers = pkt.maxPlayers;
            entry.matchStarted = (pkt.matchStarted != 0);
            entry.timeSinceSeen = 0.0f;
            servers.push_back(std::move(entry));
        } else {
            it->hostName = pkt.hostName;
            it->sceneName = pkt.sceneName;
            it->matchMode = static_cast<NetMatchMode>(pkt.matchMode);
            it->playerCount = pkt.playerCount;
            it->maxPlayers = pkt.maxPlayers;
            it->matchStarted = (pkt.matchStarted != 0);
            it->timeSinceSeen = 0.0f;
        }
    }
}

} // namespace fps::net
