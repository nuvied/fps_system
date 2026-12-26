#include "Network/NetSession.h"
#include "Core/Log.h"

#include <glm/common.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace fps::net {

NetSession::NetSession() = default;

NetSession::~NetSession() {
    Disconnect();
}

bool NetSession::StartListenServer(const std::string& hostName, const std::string& sceneName,
                                   NetMatchMode mode, uint16_t port) {
    Disconnect();
    if (!m_transport.HostServer(port, kMaxNetPlayers)) {
        m_statusText = "FAILED TO HOST ON PORT " + std::to_string(port);
        return false;
    }

    m_role = NetRole::ListenServer;
    m_localName = hostName.empty() ? "Host" : hostName;
    m_sceneName = sceneName.empty() ? "CityBlocks" : sceneName;
    m_matchMode = mode;
    m_matchStarted = false;
    m_blueScore = 0;
    m_redScore = 0;
    m_nextPlayerId = 2;
    m_localPlayerId = 1;
    m_players.clear();

    NetPlayerState hostP{};
    hostP.playerId = 1;
    hostP.peerId = 0;
    hostP.name = m_localName;
    hostP.team = (mode == NetMatchMode::PvP_FFA) ? NetTeam::None : NetTeam::Blue;
    hostP.ready = true;
    hostP.isHost = true;
    hostP.alive = true;
    hostP.pos = PickSpawnPoint(1, hostP.team);
    hostP.prevPos = hostP.pos;
    m_players.push_back(std::move(hostP));

    m_statusText = "HOSTING LAN/IP :" + std::to_string(port);
    FPS_LOG_INFO("[NET] Listen server started (%s, scene=%s, port=%u)",
                 GetNetMatchModeName(mode), m_sceneName.c_str(), static_cast<unsigned>(port));
    return true;
}

bool NetSession::StartDedicatedServer(const std::string& serverName, const std::string& sceneName,
                                      NetMatchMode mode, uint16_t port) {
    Disconnect();
    if (!m_transport.HostServer(port, kMaxNetPlayers)) {
        m_statusText = "FAILED TO HOST DEDICATED SERVER";
        return false;
    }

    m_role = NetRole::DedicatedServer;
    m_localName = serverName.empty() ? "DedicatedServer" : serverName;
    m_sceneName = sceneName.empty() ? "CityBlocks" : sceneName;
    m_matchMode = mode;
    m_matchStarted = true; // Dedicated server is immediately joinable in-match
    m_blueScore = 0;
    m_redScore = 0;
    m_nextPlayerId = 1;
    m_localPlayerId = 0;
    m_players.clear();
    m_statusText = "DEDICATED SERVER :" + std::to_string(port);
    FPS_LOG_INFO("[NET] Dedicated server started (%s, scene=%s, port=%u)",
                 GetNetMatchModeName(mode), m_sceneName.c_str(), static_cast<unsigned>(port));
    return true;
}

bool NetSession::ConnectToServer(const std::string& playerName, const std::string& hostIp, uint16_t port) {
    Disconnect();
    if (!m_transport.ConnectClient(hostIp, port)) {
        m_statusText = "FAILED TO CONNECT TO " + hostIp;
        return false;
    }

    m_role = NetRole::Client;
    m_localName = playerName.empty() ? "Soldier" : playerName;
    m_matchStarted = false;
    m_localPlayerId = 0;
    m_players.clear();
    m_statusText = "CONNECTING TO " + hostIp + ":" + std::to_string(port) + "...";
    return true;
}

void NetSession::Disconnect() {
    m_transport.Shutdown();
    m_role = NetRole::None;
    m_matchStarted = false;
    m_matchStartPending = false;
    m_matchEndPending = false;
    m_localPlayerId = 0;
    m_blueScore = 0;
    m_redScore = 0;
    m_players.clear();
    m_pendingShots.clear();
    m_pendingDamages.clear();
    m_pendingRespawns.clear();
    m_statusText = "OFFLINE";
}

void NetSession::StartLanDiscovery() {
    m_transport.StartLanBeaconListener();
}

void NetSession::StopLanDiscovery() {
    m_transport.StopLanBeaconListener();
    m_lanServers.clear();
}

bool NetSession::IsConnected() const {
    if (IsServer()) return m_transport.IsActive();
    if (m_role == NetRole::Client) return m_transport.IsClientConnected() && m_localPlayerId != 0;
    return false;
}

void NetSession::SetSceneName(const std::string& sceneName) {
    if (!IsServer() || sceneName.empty()) return;
    m_sceneName = sceneName;
    ServerBroadcastLobbyState();
}

void NetSession::SetSpawnPoints(std::vector<NetSpawnPoint> spawns) {
    m_spawnPoints = std::move(spawns);
    if (IsServer() && m_matchStarted && !m_spawnPoints.empty()) {
        // Assign proper scene-authored team spawn points to all connected players
        for (auto& p : m_players) {
            const NetSpawnPoint sp = PickSpawnTransform(p.playerId, p.team);
            p.pos = sp.position;
            p.prevPos = sp.position;
            p.yaw = sp.yaw;
            PktS2C_RespawnEvent rp{};
            rp.playerId = p.playerId;
            rp.spawnPos[0] = sp.position.x;
            rp.spawnPos[1] = sp.position.y;
            rp.spawnPos[2] = sp.position.z;
            rp.yaw = sp.yaw;
            m_transport.Broadcast(&rp, sizeof(rp), true, kChannelReliable);
            if (m_role == NetRole::ListenServer) {
                m_pendingRespawns.push_back({p.playerId, sp.position, sp.yaw});
            }
        }
    }
}

void NetSession::SetMatchMode(NetMatchMode mode) {
    if (!IsServer()) return;
    m_matchMode = mode;
    for (size_t i = 0; i < m_players.size(); ++i) {
        if (mode == NetMatchMode::CoopPvE) m_players[i].team = NetTeam::Blue;
        else if (mode == NetMatchMode::PvP_FFA) m_players[i].team = NetTeam::None;
        else m_players[i].team = (i % 2 == 0) ? NetTeam::Blue : NetTeam::Red;
    }
    ServerBroadcastLobbyState();
}

void NetSession::CycleMatchMode() {
    if (!IsServer()) return;
    const uint8_t next = static_cast<uint8_t>((static_cast<uint8_t>(m_matchMode) + 1) % 3);
    SetMatchMode(static_cast<NetMatchMode>(next));
}

void NetSession::ToggleReady() {
    if (m_role == NetRole::ListenServer) {
        if (auto* p = FindPlayerMutable(m_localPlayerId)) {
            p->ready = !p->ready;
            ServerBroadcastLobbyState();
        }
    } else if (m_role == NetRole::Client && IsConnected()) {
        PktC2S_LobbyAction pkt{};
        pkt.action = static_cast<uint8_t>(LobbyActionKind::ToggleReady);
        m_transport.SendToPeer(1, &pkt, sizeof(pkt), true, kChannelReliable);
    }
}

void NetSession::SwitchTeam() {
    if (m_matchMode != NetMatchMode::PvP_TDM) return;
    if (m_role == NetRole::ListenServer) {
        if (auto* p = FindPlayerMutable(m_localPlayerId)) {
            p->team = (p->team == NetTeam::Blue) ? NetTeam::Red : NetTeam::Blue;
            ServerBroadcastLobbyState();
        }
    } else if (m_role == NetRole::Client && IsConnected()) {
        PktC2S_LobbyAction pkt{};
        pkt.action = static_cast<uint8_t>(LobbyActionKind::SwitchTeam);
        m_transport.SendToPeer(1, &pkt, sizeof(pkt), true, kChannelReliable);
    }
}

void NetSession::StartMatch() {
    if (!IsServer()) return;
    ServerStartMatchInternal();
}

void NetSession::ServerStartMatchInternal() {
    m_matchStarted = true;
    m_blueScore = 0;
    m_redScore = 0;
    for (auto& p : m_players) {
        p.kills = 0;
        p.deaths = 0;
        p.health = p.maxHealth;
        p.armor = 50.0f;
        p.alive = true;
        p.respawnTimer = 0.0f;
        p.flags |= NetFlag_Alive;
        p.pos = PickSpawnPoint(p.playerId, p.team);
        p.prevPos = p.pos;
    }

    PktS2C_MatchStart pkt{};
    pkt.matchMode = static_cast<uint8_t>(m_matchMode);
    pkt.scoreLimit = m_scoreLimit;
    pkt.matchSeed = m_tickCounter + 1u;
    CopyFixedStr(pkt.sceneName, sizeof(pkt.sceneName), m_sceneName.c_str());
    m_transport.Broadcast(&pkt, sizeof(pkt), true, kChannelReliable);

    if (m_role == NetRole::ListenServer) {
        m_matchStartPending = true;
    }
    ServerBroadcastLobbyState();
    FPS_LOG_INFO("[NET] Match started (%s on %s, %zu player(s))",
                 GetNetMatchModeName(m_matchMode), m_sceneName.c_str(), m_players.size());
}

void NetSession::FixedUpdate(float fixedDt) {
    ++m_tickCounter;

    // Poll LAN discovery beacons whenever not hosting
    if (!IsServer()) {
        m_transport.PollLanBeacons(fixedDt, m_lanServers);
    }

    if (!m_transport.IsActive()) return;

    m_transport.Poll([this](const NetEvent& ev) { HandleNetEvent(ev); });

    // Smooth remote player interpolation
    for (auto& p : m_players) {
        if (p.playerId != m_localPlayerId) {
            p.interpAlpha = std::min(1.0f, p.interpAlpha + fixedDt * 22.0f);
        }
    }

    if (IsServer()) {
        // Update peer pings & respawn timers
        for (auto& p : m_players) {
            if (p.peerId != 0) {
                p.pingMs = static_cast<uint16_t>(std::min<uint32_t>(999u, m_transport.GetPeerPingMs(p.peerId)));
            }
            if (m_matchStarted && !p.alive) {
                p.respawnTimer -= fixedDt;
                if (p.respawnTimer <= 0.0f) {
                    p.alive = true;
                    p.health = p.maxHealth;
                    p.armor = 50.0f;
                    p.flags |= NetFlag_Alive;
                    const NetSpawnPoint sp = PickSpawnTransform(p.playerId, p.team);
                    p.pos = sp.position;
                    p.prevPos = sp.position;
                    p.yaw = sp.yaw;

                    PktS2C_RespawnEvent rp{};
                    rp.playerId = p.playerId;
                    rp.spawnPos[0] = sp.position.x;
                    rp.spawnPos[1] = sp.position.y;
                    rp.spawnPos[2] = sp.position.z;
                    rp.yaw = sp.yaw;
                    m_transport.Broadcast(&rp, sizeof(rp), true, kChannelReliable);
                    if (m_role == NetRole::ListenServer) {
                        m_pendingRespawns.push_back({p.playerId, sp.position, sp.yaw});
                    }
                }
            }
        }

        // Broadcast LAN beacon every 1.0s so local PC & Android clients see this host
        m_lanBeaconTimer += fixedDt;
        if (m_lanBeaconTimer >= 1.0f) {
            m_lanBeaconTimer = 0.0f;
            LanBeaconPacket beacon{};
            beacon.gamePort = m_transport.GetLocalPort();
            beacon.playerCount = static_cast<uint8_t>(m_players.size());
            beacon.maxPlayers = kMaxNetPlayers;
            beacon.matchMode = static_cast<uint8_t>(m_matchMode);
            beacon.matchStarted = m_matchStarted ? 1u : 0u;
            CopyFixedStr(beacon.hostName, sizeof(beacon.hostName), m_localName.c_str());
            CopyFixedStr(beacon.sceneName, sizeof(beacon.sceneName), m_sceneName.c_str());
            m_transport.SendLanBeacon(beacon);
        }

        // Broadcast world state snapshots at ~30 Hz during match
        if (m_matchStarted) {
            m_snapshotTimer += fixedDt;
            if (m_snapshotTimer >= (1.0f / 30.0f)) {
                m_snapshotTimer = 0.0f;
                ServerBroadcastWorldSnapshot();
            }
        } else {
            m_lobbySyncTimer += fixedDt;
            if (m_lobbySyncTimer >= 0.5f) {
                m_lobbySyncTimer = 0.0f;
                ServerBroadcastLobbyState();
            }
        }
    }
}

void NetSession::SubmitLocalPlayerState(const glm::vec3& pos, const glm::vec3& vel, float yaw, float pitch,
                                        uint8_t flags, uint8_t weaponSlot) {
    if (!IsActive() || m_localPlayerId == 0) return;

    if (auto* lp = FindPlayerMutable(m_localPlayerId)) {
        lp->prevPos = lp->pos;
        lp->pos = pos;
        lp->vel = vel;
        lp->yaw = yaw;
        lp->pitch = pitch;
        lp->flags = flags;
        lp->weaponSlot = weaponSlot;
        lp->interpAlpha = 1.0f;
    }

    if (m_role == NetRole::Client && IsConnected()) {
        // Send client state at ~30 Hz (every 2-4 ticks)
        if ((m_tickCounter % 2u) == 0u) {
            PktC2S_PlayerState pkt{};
            pkt.clientTick = m_tickCounter;
            pkt.pos[0] = pos.x; pkt.pos[1] = pos.y; pkt.pos[2] = pos.z;
            pkt.vel[0] = vel.x; pkt.vel[1] = vel.y; pkt.vel[2] = vel.z;
            pkt.yaw = yaw;
            pkt.pitch = pitch;
            pkt.flags = flags;
            pkt.weaponSlot = weaponSlot;
            m_transport.SendToPeer(1, &pkt, sizeof(pkt), false, kChannelUnreliable);
        }
    }
}

void NetSession::SubmitLocalFireEvent(const glm::vec3& origin, const glm::vec3& dir,
                                      bool hasHit, const glm::vec3& hitPoint,
                                      uint8_t hitPlayerId, bool isHeadshot, float damage, uint8_t weaponSlot) {
    if (!IsActive() || m_localPlayerId == 0) return;

    if (m_role == NetRole::ListenServer) {
        PktS2C_FireEvent out{};
        out.shooterId = m_localPlayerId;
        out.weaponSlot = weaponSlot;
        out.hasHit = hasHit ? 1u : 0u;
        out.origin[0] = origin.x; out.origin[1] = origin.y; out.origin[2] = origin.z;
        out.dir[0] = dir.x; out.dir[1] = dir.y; out.dir[2] = dir.z;
        out.hitPoint[0] = hitPoint.x; out.hitPoint[1] = hitPoint.y; out.hitPoint[2] = hitPoint.z;
        m_transport.Broadcast(&out, sizeof(out), false, kChannelUnreliable);

        if (hitPlayerId != 0 && hitPlayerId != m_localPlayerId) {
            ServerApplyHit(m_localPlayerId, hitPlayerId, damage, isHeadshot, origin);
        }
    } else if (m_role == NetRole::Client && IsConnected()) {
        PktC2S_FireEvent pkt{};
        pkt.clientTick = m_tickCounter;
        pkt.origin[0] = origin.x; pkt.origin[1] = origin.y; pkt.origin[2] = origin.z;
        pkt.dir[0] = dir.x; pkt.dir[1] = dir.y; pkt.dir[2] = dir.z;
        pkt.hitPoint[0] = hitPoint.x; pkt.hitPoint[1] = hitPoint.y; pkt.hitPoint[2] = hitPoint.z;
        pkt.hasHit = hasHit ? 1u : 0u;
        pkt.hitPlayerId = hitPlayerId;
        pkt.isHeadshot = isHeadshot ? 1u : 0u;
        pkt.weaponSlot = weaponSlot;
        pkt.damage = damage;
        m_transport.SendToPeer(1, &pkt, sizeof(pkt), true, kChannelReliable);
    }
}

void NetSession::HandleNetEvent(const NetEvent& ev) {
    if (IsServer()) {
        if (ev.kind == NetEventKind::Disconnected) {
            auto it = std::find_if(m_players.begin(), m_players.end(),
                                   [&](const NetPlayerState& p) { return p.peerId == ev.peerId; });
            if (it != m_players.end()) {
                FPS_LOG_INFO("[NET] Player '%s' (id=%u) left", it->name.c_str(), static_cast<unsigned>(it->playerId));
                m_players.erase(it);
                ServerBroadcastLobbyState();
            }
        } else if (ev.kind == NetEventKind::PacketReceived) {
            HandleServerPacket(ev.peerId, ev.data, ev.size);
        }
    } else if (m_role == NetRole::Client) {
        if (ev.kind == NetEventKind::Connected) {
            PktC2S_Hello hello{};
            hello.protocolVersion = kNetProtocolVersion;
            CopyFixedStr(hello.playerName, sizeof(hello.playerName), m_localName.c_str());
            m_transport.SendToPeer(1, &hello, sizeof(hello), true, kChannelReliable);
            m_statusText = "HANDSHAKING...";
        } else if (ev.kind == NetEventKind::Disconnected) {
            m_localPlayerId = 0;
            m_matchStarted = false;
            m_players.clear();
            m_statusText = "DISCONNECTED FROM SERVER";
        } else if (ev.kind == NetEventKind::PacketReceived) {
            HandleClientPacket(ev.data, ev.size);
        }
    }
}

void NetSession::HandleServerPacket(uint32_t peerId, const uint8_t* data, size_t size) {
    if (!data || size < sizeof(NetPacketHeader)) return;
    const auto* hdr = reinterpret_cast<const NetPacketHeader*>(data);

    switch (hdr->type) {
        case NetPacketType::C2S_Hello: {
            if (size < sizeof(PktC2S_Hello)) return;
            PktC2S_Hello hello{};
            std::memcpy(&hello, data, sizeof(hello));
            if (hello.protocolVersion != kNetProtocolVersion || m_players.size() >= kMaxNetPlayers) {
                m_transport.DisconnectPeer(peerId);
                return;
            }
            hello.playerName[sizeof(hello.playerName) - 1] = '\0';

            NetPlayerState np{};
            np.playerId = m_nextPlayerId++;
            np.peerId = peerId;
            np.name = (hello.playerName[0] != '\0') ? std::string(hello.playerName) : ("Player" + std::to_string(np.playerId));
            np.team = PickBalancedTeam();
            np.ready = false;
            np.isHost = false;
            np.alive = true;
            np.pos = PickSpawnPoint(np.playerId, np.team);
            np.prevPos = np.pos;
            m_players.push_back(np);

            PktS2C_Welcome welcome{};
            welcome.assignedPlayerId = np.playerId;
            welcome.matchMode = static_cast<uint8_t>(m_matchMode);
            welcome.matchStarted = m_matchStarted ? 1u : 0u;
            welcome.maxPlayers = kMaxNetPlayers;
            CopyFixedStr(welcome.sceneName, sizeof(welcome.sceneName), m_sceneName.c_str());
            m_transport.SendToPeer(peerId, &welcome, sizeof(welcome), true, kChannelReliable);

            if (m_matchStarted) {
                PktS2C_MatchStart ms{};
                ms.matchMode = static_cast<uint8_t>(m_matchMode);
                ms.scoreLimit = m_scoreLimit;
                ms.matchSeed = m_tickCounter;
                CopyFixedStr(ms.sceneName, sizeof(ms.sceneName), m_sceneName.c_str());
                m_transport.SendToPeer(peerId, &ms, sizeof(ms), true, kChannelReliable);

                const NetSpawnPoint sp = PickSpawnTransform(np.playerId, np.team);
                PktS2C_RespawnEvent rp{};
                rp.playerId = np.playerId;
                rp.spawnPos[0] = sp.position.x;
                rp.spawnPos[1] = sp.position.y;
                rp.spawnPos[2] = sp.position.z;
                rp.yaw = sp.yaw;
                m_transport.SendToPeer(peerId, &rp, sizeof(rp), true, kChannelReliable);
            }

            ServerBroadcastLobbyState();
            FPS_LOG_INFO("[NET] Player '%s' joined as id=%u (team=%u)",
                         np.name.c_str(), static_cast<unsigned>(np.playerId), static_cast<unsigned>(np.team));
            break;
        }
        case NetPacketType::C2S_LobbyAction: {
            if (size < sizeof(PktC2S_LobbyAction)) return;
            PktC2S_LobbyAction act{};
            std::memcpy(&act, data, sizeof(act));
            if (auto* p = FindPlayerByPeer(peerId)) {
                const auto kind = static_cast<LobbyActionKind>(act.action);
                if (kind == LobbyActionKind::ToggleReady) {
                    p->ready = !p->ready;
                } else if (kind == LobbyActionKind::SwitchTeam && m_matchMode == NetMatchMode::PvP_TDM) {
                    p->team = (p->team == NetTeam::Blue) ? NetTeam::Red : NetTeam::Blue;
                }
                ServerBroadcastLobbyState();
            }
            break;
        }
        case NetPacketType::C2S_PlayerState: {
            if (size < sizeof(PktC2S_PlayerState)) return;
            PktC2S_PlayerState st{};
            std::memcpy(&st, data, sizeof(st));
            if (auto* p = FindPlayerByPeer(peerId)) {
                p->prevPos = p->pos;
                p->pos = {st.pos[0], st.pos[1], st.pos[2]};
                p->vel = {st.vel[0], st.vel[1], st.vel[2]};
                p->prevYaw = p->yaw;
                p->yaw = st.yaw;
                p->pitch = st.pitch;
                p->flags = st.flags;
                p->weaponSlot = st.weaponSlot;
                p->interpAlpha = 0.0f;
            }
            break;
        }
        case NetPacketType::C2S_FireEvent: {
            if (size < sizeof(PktC2S_FireEvent)) return;
            PktC2S_FireEvent fe{};
            std::memcpy(&fe, data, sizeof(fe));
            auto* shooter = FindPlayerByPeer(peerId);
            if (!shooter || !shooter->alive) return;

            PktS2C_FireEvent out{};
            out.shooterId = shooter->playerId;
            out.weaponSlot = fe.weaponSlot;
            out.hasHit = fe.hasHit;
            std::memcpy(out.origin, fe.origin, sizeof(out.origin));
            std::memcpy(out.dir, fe.dir, sizeof(out.dir));
            std::memcpy(out.hitPoint, fe.hitPoint, sizeof(out.hitPoint));
            m_transport.Broadcast(&out, sizeof(out), false, kChannelUnreliable, peerId);

            if (m_role == NetRole::ListenServer) {
                m_pendingShots.push_back({
                    shooter->playerId, fe.weaponSlot, fe.hasHit != 0,
                    {fe.origin[0], fe.origin[1], fe.origin[2]},
                    {fe.dir[0], fe.dir[1], fe.dir[2]},
                    {fe.hitPoint[0], fe.hitPoint[1], fe.hitPoint[2]}
                });
            }

            if (fe.hitPlayerId != 0 && fe.hitPlayerId != shooter->playerId) {
                ServerApplyHit(shooter->playerId, fe.hitPlayerId, fe.damage, fe.isHeadshot != 0,
                               {fe.origin[0], fe.origin[1], fe.origin[2]});
            }
            break;
        }
        default:
            break;
    }
}

void NetSession::HandleClientPacket(const uint8_t* data, size_t size) {
    if (!data || size < sizeof(NetPacketHeader)) return;
    const auto* hdr = reinterpret_cast<const NetPacketHeader*>(data);

    switch (hdr->type) {
        case NetPacketType::S2C_Welcome: {
            if (size < sizeof(PktS2C_Welcome)) return;
            PktS2C_Welcome w{};
            std::memcpy(&w, data, sizeof(w));
            w.sceneName[sizeof(w.sceneName) - 1] = '\0';
            m_localPlayerId = w.assignedPlayerId;
            m_matchMode = static_cast<NetMatchMode>(w.matchMode);
            m_sceneName = w.sceneName;
            m_statusText = "CONNECTED (PLAYER #" + std::to_string(m_localPlayerId) + ")";
            FPS_LOG_INFO("[NET] Welcome received: id=%u, scene=%s, mode=%s",
                         static_cast<unsigned>(m_localPlayerId), m_sceneName.c_str(), GetNetMatchModeName(m_matchMode));
            break;
        }
        case NetPacketType::S2C_LobbyState: {
            if (size < sizeof(PktS2C_LobbyState)) return;
            PktS2C_LobbyState ls{};
            std::memcpy(&ls, data, sizeof(ls));
            ls.sceneName[sizeof(ls.sceneName) - 1] = '\0';
            m_matchMode = static_cast<NetMatchMode>(ls.matchMode);
            m_sceneName = ls.sceneName;
            m_scoreLimit = ls.scoreLimit;
            m_blueScore = ls.blueScore;
            m_redScore = ls.redScore;
            const int cnt = std::min<int>(ls.playerCount, kMaxNetPlayers);

            std::vector<NetPlayerState> updated;
            updated.reserve(static_cast<size_t>(cnt));
            for (int i = 0; i < cnt; ++i) {
                const auto& le = ls.players[i];
                NetPlayerState ps{};
                if (const auto* existing = FindPlayer(le.playerId)) {
                    ps = *existing;
                }
                ps.playerId = le.playerId;
                ps.team = static_cast<NetTeam>(le.team);
                ps.ready = (le.ready != 0);
                ps.isHost = (le.isHost != 0);
                ps.kills = le.kills;
                ps.deaths = le.deaths;
                ps.pingMs = le.pingMs;
                char nameBuf[25] = {};
                std::memcpy(nameBuf, le.name, 24);
                ps.name = nameBuf;
                updated.push_back(std::move(ps));
            }
            m_players = std::move(updated);
            break;
        }
        case NetPacketType::S2C_MatchStart: {
            if (size < sizeof(PktS2C_MatchStart)) return;
            PktS2C_MatchStart ms{};
            std::memcpy(&ms, data, sizeof(ms));
            ms.sceneName[sizeof(ms.sceneName) - 1] = '\0';
            m_matchMode = static_cast<NetMatchMode>(ms.matchMode);
            m_scoreLimit = ms.scoreLimit;
            m_sceneName = ms.sceneName;
            m_matchStarted = true;
            m_matchStartPending = true;
            FPS_LOG_INFO("[NET] S2C_MatchStart: scene=%s, mode=%s", m_sceneName.c_str(), GetNetMatchModeName(m_matchMode));
            break;
        }
        case NetPacketType::S2C_WorldSnapshot: {
            if (size < sizeof(PktS2C_WorldSnapshot)) return;
            PktS2C_WorldSnapshot ws{};
            std::memcpy(&ws, data, sizeof(ws));
            m_blueScore = ws.blueScore;
            m_redScore = ws.redScore;
            const int cnt = std::min<int>(ws.playerCount, kMaxNetPlayers);
            for (int i = 0; i < cnt; ++i) {
                const auto& sp = ws.players[i];
                NetPlayerState* dst = FindPlayerMutable(sp.playerId);
                if (!dst) {
                    NetPlayerState np{};
                    np.playerId = sp.playerId;
                    np.name = "Player" + std::to_string(sp.playerId);
                    m_players.push_back(np);
                    dst = &m_players.back();
                }
                dst->team = static_cast<NetTeam>(sp.team);
                dst->kills = sp.kills;
                dst->deaths = sp.deaths;
                dst->health = static_cast<float>(sp.health);
                dst->armor = static_cast<float>(sp.armor);
                dst->alive = (sp.flags & NetFlag_Alive) != 0;
                if (sp.playerId != m_localPlayerId) {
                    dst->prevPos = GetInterpolatedPlayerPos(*dst);
                    dst->pos = {sp.pos[0], sp.pos[1], sp.pos[2]};
                    dst->prevYaw = dst->yaw;
                    dst->yaw = sp.yaw;
                    dst->pitch = sp.pitch;
                    dst->flags = sp.flags;
                    dst->weaponSlot = sp.weaponSlot;
                    dst->interpAlpha = 0.0f;
                }
            }
            break;
        }
        case NetPacketType::S2C_FireEvent: {
            if (size < sizeof(PktS2C_FireEvent)) return;
            PktS2C_FireEvent fe{};
            std::memcpy(&fe, data, sizeof(fe));
            if (fe.shooterId != m_localPlayerId) {
                m_pendingShots.push_back({
                    fe.shooterId, fe.weaponSlot, fe.hasHit != 0,
                    {fe.origin[0], fe.origin[1], fe.origin[2]},
                    {fe.dir[0], fe.dir[1], fe.dir[2]},
                    {fe.hitPoint[0], fe.hitPoint[1], fe.hitPoint[2]}
                });
            }
            break;
        }
        case NetPacketType::S2C_DamageEvent: {
            if (size < sizeof(PktS2C_DamageEvent)) return;
            PktS2C_DamageEvent de{};
            std::memcpy(&de, data, sizeof(de));
            m_pendingDamages.push_back({
                de.victimId, de.attackerId, de.isHeadshot != 0, de.isKill != 0,
                de.damage, de.remainingHealth, de.remainingArmor,
                {de.sourcePos[0], de.sourcePos[1], de.sourcePos[2]}
            });
            break;
        }
        case NetPacketType::S2C_RespawnEvent: {
            if (size < sizeof(PktS2C_RespawnEvent)) return;
            PktS2C_RespawnEvent re{};
            std::memcpy(&re, data, sizeof(re));
            if (auto* p = FindPlayerMutable(re.playerId)) {
                p->alive = true;
                p->health = p->maxHealth;
                p->armor = 50.0f;
                p->pos = {re.spawnPos[0], re.spawnPos[1], re.spawnPos[2]};
                p->prevPos = p->pos;
            }
            m_pendingRespawns.push_back({re.playerId, {re.spawnPos[0], re.spawnPos[1], re.spawnPos[2]}, re.yaw});
            break;
        }
        case NetPacketType::S2C_MatchEnd: {
            if (size < sizeof(PktS2C_MatchEnd)) return;
            PktS2C_MatchEnd me{};
            std::memcpy(&me, data, sizeof(me));
            m_winnerTeam = static_cast<NetTeam>(me.winnerTeam);
            m_winnerPlayerId = me.winnerPlayerId;
            m_blueScore = me.blueScore;
            m_redScore = me.redScore;
            m_matchEndPending = true;
            break;
        }
        default:
            break;
    }
}

void NetSession::ServerBroadcastLobbyState() {
    if (!IsServer()) return;
    PktS2C_LobbyState ls{};
    ls.matchMode = static_cast<uint8_t>(m_matchMode);
    ls.matchStarted = m_matchStarted ? 1u : 0u;
    ls.scoreLimit = m_scoreLimit;
    ls.blueScore = m_blueScore;
    ls.redScore = m_redScore;
    CopyFixedStr(ls.sceneName, sizeof(ls.sceneName), m_sceneName.c_str());

    const int cnt = std::min<int>(static_cast<int>(m_players.size()), kMaxNetPlayers);
    ls.playerCount = static_cast<uint8_t>(cnt);
    for (int i = 0; i < cnt; ++i) {
        const auto& p = m_players[static_cast<size_t>(i)];
        auto& out = ls.players[i];
        out.playerId = p.playerId;
        out.team = static_cast<uint8_t>(p.team);
        out.ready = p.ready ? 1u : 0u;
        out.isHost = p.isHost ? 1u : 0u;
        out.kills = p.kills;
        out.deaths = p.deaths;
        out.pingMs = p.pingMs;
        CopyFixedStr(out.name, sizeof(out.name), p.name.c_str());
    }
    m_transport.Broadcast(&ls, sizeof(ls), true, kChannelReliable);
}

void NetSession::ServerBroadcastWorldSnapshot() {
    if (!IsServer()) return;
    PktS2C_WorldSnapshot ws{};
    ws.serverTick = m_tickCounter;
    ws.blueScore = m_blueScore;
    ws.redScore = m_redScore;
    const int cnt = std::min<int>(static_cast<int>(m_players.size()), kMaxNetPlayers);
    ws.playerCount = static_cast<uint8_t>(cnt);
    for (int i = 0; i < cnt; ++i) {
        const auto& p = m_players[static_cast<size_t>(i)];
        auto& out = ws.players[i];
        out.playerId = p.playerId;
        out.team = static_cast<uint8_t>(p.team);
        out.flags = p.alive ? (p.flags | NetFlag_Alive) : (p.flags & ~NetFlag_Alive);
        out.weaponSlot = p.weaponSlot;
        out.pos[0] = p.pos.x; out.pos[1] = p.pos.y; out.pos[2] = p.pos.z;
        out.yaw = p.yaw;
        out.pitch = p.pitch;
        out.health = static_cast<uint8_t>(std::clamp(p.health + 0.5f, 0.0f, 255.0f));
        out.armor = static_cast<uint8_t>(std::clamp(p.armor + 0.5f, 0.0f, 255.0f));
        out.kills = p.kills;
        out.deaths = p.deaths;
    }
    m_transport.Broadcast(&ws, sizeof(ws), false, kChannelUnreliable);
}

void NetSession::ServerApplyHit(uint8_t attackerId, uint8_t victimId, float damage, bool isHeadshot, const glm::vec3& sourcePos) {
    if (!IsServer() || m_matchMode == NetMatchMode::CoopPvE) return;
    NetPlayerState* attacker = FindPlayerMutable(attackerId);
    NetPlayerState* victim = FindPlayerMutable(victimId);
    if (!attacker || !victim || !victim->alive) return;

    // No friendly fire in TDM
    if (m_matchMode == NetMatchMode::PvP_TDM && attacker->team == victim->team && attacker->team != NetTeam::None) {
        return;
    }

    const float clampedDmg = std::clamp(damage, 1.0f, 150.0f);
    float hpDmg = clampedDmg;
    if (victim->armor > 0.0f) {
        const float absorb = std::min(victim->armor, clampedDmg * 0.70f);
        victim->armor = std::max(0.0f, victim->armor - absorb);
        hpDmg = std::max(0.0f, clampedDmg - absorb);
    }
    victim->health = std::max(0.0f, victim->health - hpDmg);

    bool isKill = false;
    if (victim->health <= 0.0f) {
        isKill = true;
        victim->alive = false;
        victim->flags &= ~NetFlag_Alive;
        victim->respawnTimer = 3.0f;
        ++victim->deaths;
        ++attacker->kills;
        if (m_matchMode == NetMatchMode::PvP_TDM) {
            if (attacker->team == NetTeam::Blue) ++m_blueScore;
            else if (attacker->team == NetTeam::Red) ++m_redScore;
        }
    }

    PktS2C_DamageEvent de{};
    de.victimId = victimId;
    de.attackerId = attackerId;
    de.isHeadshot = isHeadshot ? 1u : 0u;
    de.isKill = isKill ? 1u : 0u;
    de.damage = clampedDmg;
    de.remainingHealth = victim->health;
    de.remainingArmor = victim->armor;
    de.sourcePos[0] = sourcePos.x; de.sourcePos[1] = sourcePos.y; de.sourcePos[2] = sourcePos.z;
    m_transport.Broadcast(&de, sizeof(de), true, kChannelReliable);

    if (m_role == NetRole::ListenServer) {
        m_pendingDamages.push_back({
            victimId, attackerId, isHeadshot, isKill, clampedDmg, victim->health, victim->armor, sourcePos
        });
    }

    // Check score limit win condition
    if (isKill) {
        bool won = false;
        NetTeam winTeam = NetTeam::None;
        uint8_t winPlayer = 0;
        if (m_matchMode == NetMatchMode::PvP_TDM && (m_blueScore >= m_scoreLimit || m_redScore >= m_scoreLimit)) {
            won = true;
            winTeam = (m_blueScore >= m_scoreLimit) ? NetTeam::Blue : NetTeam::Red;
        } else if (m_matchMode == NetMatchMode::PvP_FFA && attacker->kills >= m_scoreLimit) {
            won = true;
            winPlayer = attacker->playerId;
        }
        if (won) {
            PktS2C_MatchEnd me{};
            me.winnerTeam = static_cast<uint8_t>(winTeam);
            me.winnerPlayerId = winPlayer;
            me.blueScore = m_blueScore;
            me.redScore = m_redScore;
            m_transport.Broadcast(&me, sizeof(me), true, kChannelReliable);
            if (m_role == NetRole::ListenServer) {
                m_winnerTeam = winTeam;
                m_winnerPlayerId = winPlayer;
                m_matchEndPending = true;
            }
        }
    }
}

NetTeam NetSession::PickBalancedTeam() const {
    if (m_matchMode == NetMatchMode::CoopPvE) return NetTeam::Blue;
    if (m_matchMode == NetMatchMode::PvP_FFA) return NetTeam::None;
    int blueCount = 0;
    int redCount = 0;
    for (const auto& p : m_players) {
        if (p.team == NetTeam::Blue) ++blueCount;
        else if (p.team == NetTeam::Red) ++redCount;
    }
    return (blueCount <= redCount) ? NetTeam::Blue : NetTeam::Red;
}

NetSpawnPoint NetSession::PickSpawnTransform(uint8_t playerId, NetTeam team) const {
    if (!m_spawnPoints.empty()) {
        std::vector<const NetSpawnPoint*> candidates;
        if (m_matchMode == NetMatchMode::PvP_TDM && team != NetTeam::None) {
            for (const auto& sp : m_spawnPoints) {
                if (sp.team == team) candidates.push_back(&sp);
            }
            if (candidates.empty()) {
                for (const auto& sp : m_spawnPoints) {
                    if (sp.team == NetTeam::None) candidates.push_back(&sp);
                }
            }
        }
        if (candidates.empty()) {
            for (const auto& sp : m_spawnPoints) candidates.push_back(&sp);
        }

        // Anti-spawn-camp: pick the candidate with the largest minimum distance to alive opponents
        const NetSpawnPoint* best = candidates[static_cast<size_t>(playerId) % candidates.size()];
        float bestMinEnemyDistSq = -1.0f;
        for (const NetSpawnPoint* cand : candidates) {
            float minDistSq = 1e9f;
            bool hasOpponent = false;
            for (const auto& other : m_players) {
                if (other.playerId == playerId || !other.alive) continue;
                if (m_matchMode == NetMatchMode::PvP_TDM && other.team == team && team != NetTeam::None) continue;
                hasOpponent = true;
                const glm::vec3 d = other.pos - cand->position;
                minDistSq = std::min(minDistSq, d.x * d.x + d.z * d.z);
            }
            if (!hasOpponent) {
                return *candidates[static_cast<size_t>(playerId) % candidates.size()];
            }
            if (minDistSq > bestMinEnemyDistSq) {
                bestMinEnemyDistSq = minDistSq;
                best = cand;
            }
        }
        if (best) return *best;
    }

    // Fallback when no scene PlayerSpawn entities were supplied
    const float angle = static_cast<float>(playerId) * 1.15f;
    const float radius = 4.0f + static_cast<float>(playerId % 3) * 1.5f;
    const float teamOffsetX = (team == NetTeam::Red) ? 14.0f : ((team == NetTeam::Blue) ? -14.0f : 0.0f);
    return {{teamOffsetX + std::cos(angle) * radius, 1.2f, std::sin(angle) * radius}, 0.0f, team};
}

glm::vec3 NetSession::PickSpawnPoint(uint8_t playerId, NetTeam team) const {
    return PickSpawnTransform(playerId, team).position;
}

bool NetSession::ConsumeMatchStart(std::string& outSceneName, NetMatchMode& outMode) {
    if (!m_matchStartPending) return false;
    m_matchStartPending = false;
    outSceneName = m_sceneName;
    outMode = m_matchMode;
    return true;
}

int NetSession::ConsumeReplicatedShots(NetReplicatedShot* outBuf, int maxCount) {
    if (!outBuf || maxCount <= 0 || m_pendingShots.empty()) return 0;
    const int n = std::min<int>(static_cast<int>(m_pendingShots.size()), maxCount);
    for (int i = 0; i < n; ++i) outBuf[i] = m_pendingShots[static_cast<size_t>(i)];
    m_pendingShots.erase(m_pendingShots.begin(), m_pendingShots.begin() + n);
    return n;
}

int NetSession::ConsumeReplicatedDamages(NetReplicatedDamage* outBuf, int maxCount) {
    if (!outBuf || maxCount <= 0 || m_pendingDamages.empty()) return 0;
    const int n = std::min<int>(static_cast<int>(m_pendingDamages.size()), maxCount);
    for (int i = 0; i < n; ++i) outBuf[i] = m_pendingDamages[static_cast<size_t>(i)];
    m_pendingDamages.erase(m_pendingDamages.begin(), m_pendingDamages.begin() + n);
    return n;
}

int NetSession::ConsumeReplicatedRespawns(NetReplicatedRespawn* outBuf, int maxCount) {
    if (!outBuf || maxCount <= 0 || m_pendingRespawns.empty()) return 0;
    const int n = std::min<int>(static_cast<int>(m_pendingRespawns.size()), maxCount);
    for (int i = 0; i < n; ++i) outBuf[i] = m_pendingRespawns[static_cast<size_t>(i)];
    m_pendingRespawns.erase(m_pendingRespawns.begin(), m_pendingRespawns.begin() + n);
    return n;
}

bool NetSession::ConsumeMatchEnd(NetTeam& outWinnerTeam, uint8_t& outWinnerPlayerId) {
    if (!m_matchEndPending) return false;
    m_matchEndPending = false;
    outWinnerTeam = m_winnerTeam;
    outWinnerPlayerId = m_winnerPlayerId;
    return true;
}

const NetPlayerState* NetSession::FindPlayer(uint8_t playerId) const {
    for (const auto& p : m_players) {
        if (p.playerId == playerId) return &p;
    }
    return nullptr;
}

NetPlayerState* NetSession::FindPlayerMutable(uint8_t playerId) {
    for (auto& p : m_players) {
        if (p.playerId == playerId) return &p;
    }
    return nullptr;
}

NetPlayerState* NetSession::FindPlayerByPeer(uint32_t peerId) {
    for (auto& p : m_players) {
        if (p.peerId == peerId) return &p;
    }
    return nullptr;
}

glm::vec3 NetSession::GetInterpolatedPlayerPos(const NetPlayerState& p) const {
    return glm::mix(p.prevPos, p.pos, std::clamp(p.interpAlpha, 0.0f, 1.0f));
}

} // namespace fps::net
