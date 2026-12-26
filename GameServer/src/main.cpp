#include "Core/Log.h"
#include "Network/NetSession.h"
#include "Scene/LevelData.h"
#include "Scene/ProjectData.h"

#include <glm/trigonometric.hpp>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

namespace {
std::atomic<bool> g_serverRunning{true};

void HandleSignal(int) {
    g_serverRunning.store(false);
}
} // namespace

int main(int argc, char* argv[]) {
    std::signal(SIGINT, HandleSignal);
    std::signal(SIGTERM, HandleSignal);

    uint16_t port = fps::net::kDefaultServerPort;
    std::string sceneName = "CityBlocks";
    std::string serverName = "IronOps Server";
    fps::net::NetMatchMode mode = fps::net::NetMatchMode::PvP_TDM;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--scene") == 0 && i + 1 < argc) {
            sceneName = argv[++i];
        } else if (std::strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            serverName = argv[++i];
        } else if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            const std::string m = argv[++i];
            if (m == "coop") mode = fps::net::NetMatchMode::CoopPvE;
            else if (m == "ffa") mode = fps::net::NetMatchMode::PvP_FFA;
            else mode = fps::net::NetMatchMode::PvP_TDM;
        }
    }

    fps::net::NetSession session;
    if (!session.StartDedicatedServer(serverName, sceneName, mode, port)) {
        FPS_LOG_ERROR("[SERVER] Failed to start headless GameServer on port %u", static_cast<unsigned>(port));
        return 1;
    }

    // Load scene-authored PlayerSpawn points if level data is available on disk
    {
        fps::scene::LevelData lvl{};
        bool loadedLvl = false;
        fps::scene::ProjectData proj{};
        if (fps::scene::LoadProjectJson("project.fpsproj.json", proj)) {
            for (const auto& sc : proj.scenes) {
                if (sc.name == sceneName) {
                    if (!sc.packedPath.empty() && fps::scene::LoadBinaryArchive(sc.packedPath, lvl)) loadedLvl = true;
                    else if (!sc.jsonPath.empty() && fps::scene::LoadLevelJson(sc.jsonPath, lvl)) loadedLvl = true;
                    break;
                }
            }
        }
        if (loadedLvl) {
            std::vector<fps::net::NetSpawnPoint> spawns;
            for (const auto& e : lvl.entities) {
                if (e.type != fps::scene::EntityType::PlayerSpawn) continue;
                if (!lvl.IsEntityEffectivelyEnabled(e)) continue;
                const glm::mat4 world = lvl.ComputeEntityWorldMatrix(e);
                fps::net::NetSpawnPoint sp{};
                sp.position = glm::vec3(world[3]);
                sp.yaw = glm::radians(e.rotationDeg.y);
                sp.team = static_cast<fps::net::NetTeam>(std::min<uint8_t>(e.spawnTeam, 2u));
                spawns.push_back(sp);
            }
            if (!spawns.empty()) {
                session.SetSpawnPoints(std::move(spawns));
                FPS_LOG_INFO("[SERVER] Loaded %zu PlayerSpawn point(s) from scene '%s'", spawns.size(), sceneName.c_str());
            }
        }
    }

    FPS_LOG_INFO("[SERVER] Headless GameServer running: name='%s' scene='%s' mode='%s' port=%u (Ctrl+C to stop)",
                 serverName.c_str(), sceneName.c_str(), fps::net::GetNetMatchModeName(mode), static_cast<unsigned>(port));

    constexpr float kFixedDt = 1.0f / 60.0f;
    using Clock = std::chrono::steady_clock;
    auto nextTick = Clock::now();

    while (g_serverRunning.load()) {
        session.FixedUpdate(kFixedDt);
        nextTick += std::chrono::microseconds(16667);
        std::this_thread::sleep_until(nextTick);
    }

    FPS_LOG_INFO("[SERVER] Shutting down GameServer...");
    session.Disconnect();
    fps::net::NetTransport::ShutdownGlobal();
    return 0;
}
