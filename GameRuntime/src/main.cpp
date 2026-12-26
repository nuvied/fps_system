#include "Audio/AudioSystem.h"
#include "Core/Application.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Core/Log.h"
#include "Core/ScreenEffects.h"
#include "Navigation/NavMesh.h"
#include "Network/NetSession.h"
#include "Physics/CharacterController.h"
#include "Physics/PhysicsWorld.h"
#include "Platform/AimAssist.h"
#include "Renderer/Camera.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/LightmapBaker.h"
#include "Renderer/MaterialManager.h"
#include "Renderer/VfxSystem.h"
#include "Renderer/Viewmodel.h"
#include "Scene/CombatSystem.h"
#include "Scene/GameplaySystem.h"
#include "Scene/LevelData.h"
#include "Scene/LevelScene.h"
#include "Scene/ModelManager.h"
#include "Scene/ProjectData.h"
#include "Gameplay/CampaignDataManager.h"
#include "Gameplay/CampaignProgress.h"
#include "Gameplay/GameMode.h"
#include "Shooting/GrenadeSystem.h"
#include "Shooting/WeaponAttachment.h"
#include "Shooting/WeaponConfig.h"
#include "Shooting/WeaponStateMachine.h"
#include "UI/UILayout.h"
#include "UI/UIRenderer.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_messagebox.h>
#if defined(__ANDROID__)
#include <SDL3/SDL_system.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

namespace {

enum class MatchState {
    MainMenu,
    LevelSelect,
    MultiplayerLobby,
    Loadout,
    Playing,
    Paused,
    LevelClear,
    PlayerDead
};

std::string ResolveAssetPath(const std::string& relativePath) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(relativePath, ec)) {
        return relativePath;
    }
    // Strip absolute dev-machine prefixes like "E:/Work/dev/fps_system/Assets/..." -> "Assets/..."
    std::string rel = relativePath;
    {
        std::string norm = relativePath;
        std::replace(norm.begin(), norm.end(), '\\', '/');
        const size_t pos = norm.find("/Assets/");
        if (pos != std::string::npos) {
            rel = norm.substr(pos + 1);
        } else if (norm.size() >= 7 && norm.compare(norm.size() - 7, 7, "/Assets") == 0) {
            rel = "Assets";
        }
        if (rel != relativePath && fs::exists(rel, ec)) {
            return rel;
        }
    }
    if (const char* basePath = SDL_GetBasePath()) {
        const fs::path exeRel = fs::path(basePath) / rel;
        if (fs::exists(exeRel, ec)) {
            return exeRel.string();
        }
        const fs::path repoRel = fs::path(basePath) / ".." / ".." / ".." / rel;
        if (fs::exists(repoRel, ec)) {
            return repoRel.string();
        }
    }
    const fs::path up1 = fs::path("..") / rel;
    if (fs::exists(up1, ec)) {
        return up1.string();
    }
    const fs::path up3 = fs::path("..") / ".." / ".." / rel;
    if (fs::exists(up3, ec)) {
        return up3.string();
    }
    return rel;
}

fps::core::WeaponSoundKind GetSoundKindForWeapon(const std::string& id) {
    if (id == "pistol_m9") return fps::core::WeaponSoundKind::Pistol;
    if (id == "sniper_m24") return fps::core::WeaponSoundKind::Sniper;
    return fps::core::WeaponSoundKind::Rifle;
}

} // namespace

class GameRuntimeApp final : public fps::core::Application {
public:
    explicit GameRuntimeApp(std::string binaryArchiveArg = {})
        : fps::core::Application({
              .title = "FPS Engine - GameRuntime",
              .width = 1280,
              .height = 720,
#if defined(__ANDROID__)
              .fixedHz = 60.0,
#else
              .fixedHz = 120.0,
#endif
              .vsync = true
          })
        , m_binaryArchiveArg(std::move(binaryArchiveArg)) {}

protected:
    void PresentLoadingScreen(const char* statusText, float progress, const char* assetName = nullptr) {
        int dw = 1280, dh = 720;
        GetWindow().GetDrawableSize(dw, dh);
        m_uiRenderer.RenderLoadingScreen(dw, dh, "BLACK COMMANDO // IRON OPS", statusText, progress, assetName);
        GetWindow().SwapBuffers();
        SDL_PumpEvents();
    }

#if defined(__ANDROID__)
    void ExtractAndroidBundledAssets() {
        namespace fs = std::filesystem;
        const char* intDirRaw = SDL_GetAndroidInternalStoragePath();
        if (!intDirRaw || intDirRaw[0] == '\0') {
            FPS_LOG_ERROR("Android internal storage path unavailable");
            return;
        }
        const fs::path rootDir(intDirRaw);
        size_t manifestSize = 0;
        void* manifestData = SDL_LoadFile("asset_manifest.txt", &manifestSize);
        if (!manifestData || manifestSize == 0) {
            FPS_LOG_WARN("Android asset_manifest.txt not found in APK; using default fallback.");
            if (manifestData) SDL_free(manifestData);
            chdir(intDirRaw);
            return;
        }
        std::string manifestStr(static_cast<const char*>(manifestData), manifestSize);
        SDL_free(manifestData);

        std::istringstream iss(manifestStr);
        std::string stampLine;
        std::getline(iss, stampLine);
        if (!stampLine.empty() && stampLine.back() == '\r') stampLine.pop_back();

        std::vector<std::string> files;
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) files.push_back(line);
        }

        const fs::path stampFile = rootDir / "asset_manifest.stamp";
        std::string existingStamp;
        {
            std::ifstream sis(stampFile);
            if (sis.is_open()) std::getline(sis, existingStamp);
        }

        if (existingStamp != stampLine || !fs::exists(rootDir / "project.fpsproj.json")) {
            FPS_LOG_INFO("Extracting %zu bundled APK assets to %s...", files.size(), intDirRaw);
            std::error_code ec;
            // Remove previously extracted bundled assets first: on Android, SDL_LoadFile() checks
            // internal storage BEFORE the APK's AAssetManager, so leftover files would otherwise
            // shadow updated APK assets and cause stale scenes/UI to be copied back over themselves.
            fs::remove_all(rootDir / "Assets", ec);
            fs::remove(rootDir / "project.fpsproj.json", ec);
            for (size_t i = 0; i < files.size(); ++i) {
                const std::string& rel = files[i];
                if ((i % 16) == 0 || i + 1 == files.size()) {
                    const float frac = 0.12f + 0.12f * (static_cast<float>(i + 1) / static_cast<float>(std::max<size_t>(1, files.size())));
                    PresentLoadingScreen("UNPACKING GAME ASSETS...", frac);
                }
                const fs::path dst = rootDir / rel;
                fs::remove(dst, ec);
                size_t fileSz = 0;
                void* fileBuf = SDL_LoadFile(rel.c_str(), &fileSz);
                if (!fileBuf) continue;
                fs::create_directories(dst.parent_path(), ec);
                std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
                if (ofs.is_open() && fileSz > 0) {
                    ofs.write(static_cast<const char*>(fileBuf), static_cast<std::streamsize>(fileSz));
                }
                SDL_free(fileBuf);
            }
            std::ofstream sos(stampFile, std::ios::trunc);
            if (sos.is_open()) sos << stampLine << "\n";
            FPS_LOG_INFO("Extracted %zu APK assets successfully.", files.size());
        } else {
            FPS_LOG_INFO("Android bundled assets up-to-date (%zu files).", files.size());
        }
        chdir(intDirRaw);
    }
#endif

    bool OnInit() override {
        if (!m_renderer.Initialize() || !m_uiRenderer.Initialize()) {
            FPS_LOG_ERROR("Renderer / UIRenderer initialization failed");
            return false;
        }
        PresentLoadingScreen("INITIALIZING ENGINE SYSTEMS...", 0.12f);

#if defined(__ANDROID__)
        ExtractAndroidBundledAssets();
#endif

        if (!m_viewmodel.Initialize() || !m_vfx.Initialize() ||
            !m_combat.InitializeResources() || !m_gameplay.InitializeResources() ||
            !m_grenades.InitializeResources()) {
            FPS_LOG_ERROR("Combat/VFX/Gameplay initialization failed");
            return false;
        }
        if (!m_physics.Initialize()) {
            FPS_LOG_ERROR("PhysicsWorld initialization failed");
            return false;
        }
        if (!m_scene.InitializeResources()) {
            FPS_LOG_ERROR("LevelScene resources initialization failed");
            return false;
        }
        m_remoteBodyMesh = fps::renderer::Mesh::CreateBox({0.52f, 1.15f, 0.34f}, 1.0f);
        m_remoteHeadMesh = fps::renderer::Mesh::CreateBox({0.30f, 0.30f, 0.30f}, 1.0f);
        {
            const uint8_t whitePx[4] = {255, 255, 255, 255};
            m_remoteTex.CreateRGBA8(1, 1, whitePx, false);
        }

        PresentLoadingScreen("LOADING ENEMY CHARACTER...", 0.20f);
        m_combat.LoadEnemyCharacterConfig("Assets/Characters/enemy_soldier.json");
        m_combat.LoadArchetypePresets("Assets/Characters/enemy_archetypes.json");

        PresentLoadingScreen("INITIALIZING PROJECT & AUDIO...", 0.25f);
        // Resolve project & Assets root BEFORE AudioSystem::Initialize() so audio clips are decoded only ONCE
        const std::string projPath = ResolveAssetPath("project.fpsproj.json");
        if (fps::scene::LoadProjectJson(projPath, m_project) && !m_project.scenes.empty()) {
            m_hasProject = true;
            m_activeSceneIndex = m_project.startSceneIndex;
            std::error_code ec;
            if (!m_project.assetsDir.empty() && std::filesystem::exists(m_project.assetsDir, ec)) {
                m_assetsDir = m_project.assetsDir;
            } else {
                m_assetsDir = ResolveAssetPath("Assets");
            }
        } else {
            m_assetsDir = ResolveAssetPath("Assets");
        }
        m_models.SetAssetsRoot(m_assetsDir);
        m_materials.SetAssetsRoot(m_assetsDir);
        m_uiRenderer.SetAssetsRoot(m_assetsDir);
        m_vfx.SetAssetsRoot(m_assetsDir);
        m_audio.SetAssetsRoot(m_assetsDir);

        m_audio.Initialize();
        m_audio.BindEvents(m_eventBus);
        m_vfx.BindEvents(m_eventBus);
        m_eventBus.Subscribe<fps::core::EntityKilledEvent>([this](const fps::core::EntityKilledEvent& e) {
            if (!e.isPlayer && !e.isFriendly) {
                ++m_killCount;
                if (!m_gameMode && m_killCount >= m_killTarget && m_matchState == MatchState::Playing) {
                    MarkSceneCleared(m_activeSceneIndex);
                    m_matchState = MatchState::LevelClear;
                    GetWindow().SetRelativeMouseMode(false);
                    FPS_LOG_INFO("[MATCH] Victory! Reached %d kills.", m_killCount);
                }
            }
        });

        m_eventBus.Subscribe<fps::core::EntityDamagedEvent>([this](const fps::core::EntityDamagedEvent& e) {
            if (e.isPlayer) {
                static uint32_t s_hitCounter = 0;
                ++s_hitCounter;
                const float altSign = (s_hitCounter & 1u) ? 1.0f : -1.0f;
                if (e.isMelee) {
                    const float sideSign = (glm::dot(e.impulseDir, m_camera.GetRight()) >= 0.0f) ? 1.0f : -1.0f;
                    m_screenEffects.AddImpactPunch(sideSign * 0.11f, 0.12f, sideSign * 0.17f, 0.98f, 0.085f, 6.0f);
                    m_camera.AddLookDelta(sideSign * 0.06f, -0.055f);
                    m_player.ApplyImpulse(e.impulseDir * 7.5f + glm::vec3{0.0f, 3.0f, 0.0f});
                } else {
                    const float dmgScale = std::clamp(e.damage / 12.0f, 0.7f, 2.0f);
                    m_screenEffects.AddImpactPunch(altSign * 0.032f * dmgScale,
                                                   0.044f * dmgScale,
                                                   altSign * 0.048f * dmgScale,
                                                   0.48f * dmgScale,
                                                   0.050f * dmgScale,
                                                   2.8f * dmgScale);
                    // Real FPS aim punch recoil: disturb camera aim upward & slightly sideways on hit
                    m_camera.AddLookDelta(altSign * 0.018f * dmgScale, -0.026f * dmgScale);
                }
            }
        });

        FPS_LOG_INFO("Active Assets Root: %s", m_assetsDir.c_str());
        LoadRuntimeSettings();
        m_campaignProgress.LoadFromJson("campaign_progress.json");
        m_campaignData.LoadFromJson(ResolveInAssets("Campaign/missions.json"));
        LoadLastServerAddress();
        m_renderer.SetRenderScale(m_renderScale);
        m_audio.SetMasterVolume(m_masterVolume);

        // Load Main Menu UI layout immediately (level loads only when player clicks Play!)
        if (!fps::ui::LoadUILayoutJson(ResolveMainMenuPath(), m_mainMenuLayout)) {
            m_mainMenuLayout = fps::ui::CreateDefaultMainMenuLayout();
        }

        m_levelLoaded = false;
        m_matchState = MatchState::MainMenu;
        m_screenEffects.StartFadeIn(0.45f);
        GetWindow().SetRelativeMouseMode(false);

        int w = 0;
        int h = 0;
        GetWindow().GetDrawableSize(w, h);
        OnResize(w, h);

        m_eventBus.Subscribe<fps::core::HitConfirmedEvent>([this](const fps::core::HitConfirmedEvent& e) {
            if (e.isKill) {
                if (e.isHeadshot) ++m_headshotCount;
                std::string msg = "ELIMINATED TARGET #" + std::to_string(e.entityId);
                if (e.isHeadshot) msg += " [HS]";
                m_killFeed.insert(m_killFeed.begin(), {std::move(msg), e.isHeadshot, 4.2f});
                if (m_killFeed.size() > 4) m_killFeed.resize(4);
                if (m_gameMode) {
                    m_gameMode->OnEnemyKilled(e.entityId, e.isHeadshot);
                }
            }
        });
        m_eventBus.Subscribe<fps::core::EntityKilledEvent>([this](const fps::core::EntityKilledEvent& e) {
            if (e.isPlayer && m_gameMode) {
                m_gameMode->OnPlayerKilled();
            } else if (!e.isPlayer && !e.isFriendly) {
                m_gameplay.SpawnRandomLootDrop(e.position);
                if (e.killedByAlly) {
                    std::string msg = "[ALLY] ELIMINATED HOSTILE #" + std::to_string(e.entityId);
                    m_killFeed.insert(m_killFeed.begin(), {std::move(msg), false, 4.2f});
                    if (m_killFeed.size() > 4) m_killFeed.resize(4);
                    if (m_gameMode) {
                        m_gameMode->OnEnemyKilled(e.entityId, false);
                    }
                }
            }
        });

        // Load modular weapon attachment catalog + optional loadout
        if (!fps::shooting::LoadAttachmentsCatalogJson(ResolveAssetPath("Assets/Weapons/attachments.json"), m_attachmentCatalog)) {
            m_attachmentCatalog = fps::shooting::CreateDefaultAttachmentsCatalog();
        }
        if (!fps::shooting::LoadWeaponLoadoutJson("runtime_loadout.json", m_weaponLoadout)) {
            fps::shooting::LoadWeaponLoadoutJson(ResolveAssetPath("Assets/Weapons/loadout.json"), m_weaponLoadout);
        }
        FPS_LOG_INFO("Controls: Click PLAY or Enter=Load & Deploy, WASD=Move, Ctrl/C=Crouch/Slide, Space=Jump/Mantle, G=Grenade, V=Melee, R=Reload, 1-5=Weapons, F1=TouchHUD, F2=AutoFire, F3=Profiler, F5=Hot-Reload.");
        return true;
    }

    void LoadSceneAtIndex(int sceneIndex, bool enterPlaying) {
        std::string archivePath;
        std::string jsonPath;
        if (!m_binaryArchiveArg.empty()) {
            archivePath = m_binaryArchiveArg;
        } else if (m_hasProject && !m_project.scenes.empty()) {
            m_activeSceneIndex = ((sceneIndex % static_cast<int>(m_project.scenes.size())) + static_cast<int>(m_project.scenes.size())) % static_cast<int>(m_project.scenes.size());
            archivePath = ResolveAssetPath(m_project.scenes[m_activeSceneIndex].packedPath);
            jsonPath = ResolveAssetPath(m_project.scenes[m_activeSceneIndex].jsonPath);
        } else {
            archivePath = ResolveAssetPath("Assets/Packed/level.fpsbin");
        }

        m_materials.Clear();
        m_models.Clear();
        m_level = {};

        auto loadWeaponsFromDir = [&]() {
            namespace fs = std::filesystem;
            const std::string weaponsDir = ResolveInAssets("Weapons");
            std::vector<std::string> files;
            std::error_code ec;
            if (fs::exists(weaponsDir, ec) && fs::is_directory(weaponsDir, ec)) {
                for (const auto& entry : fs::directory_iterator(weaponsDir, ec)) {
                    if (entry.is_regular_file(ec) && entry.path().extension() == ".json") {
                        files.push_back(entry.path().generic_string());
                    }
                }
            }
            std::sort(files.begin(), files.end());
            if (files.empty()) {
                const char* defaults[] = {"Weapons/pistol_m9.json", "Weapons/rifle_m4.json", "Weapons/sniper_m24.json"};
                for (const char* relPath : defaults) files.push_back(ResolveInAssets(relPath));
            }
            for (const auto& f : files) {
                fps::shooting::WeaponConfig cfg;
                if (fps::shooting::LoadWeaponConfigFromFile(f, cfg)) m_level.weapons.push_back(std::move(cfg));
            }
        };

        PresentLoadingScreen("LOADING LEVEL ARCHIVE...", 0.20f, archivePath.c_str());
        if (fps::scene::LoadBinaryArchive(archivePath, m_level)) {
            m_scene.ApplyPackedTextures(m_level);
            const size_t totalMats = m_level.materials.size();
            size_t matIdx = 0;
            for (const auto& [matPath, matAsset] : m_level.materials) {
                if ((matIdx % 4) == 0 || matIdx + 1 == totalMats) {
                    const float p = 0.28f + 0.18f * (static_cast<float>(matIdx + 1) / static_cast<float>(std::max<size_t>(1, totalMats)));
                    PresentLoadingScreen("LOADING MATERIALS & TEXTURES...", p, matPath.c_str());
                }
                m_materials.RegisterFromAsset(matPath, matAsset);
                ++matIdx;
            }
            FPS_LOG_INFO("Loaded packed binary level '%s' (%zu entities)", m_level.name.c_str(), m_level.entities.size());
        } else if (!jsonPath.empty() && fps::scene::LoadLevelJson(jsonPath, m_level)) {
            loadWeaponsFromDir();
            FPS_LOG_INFO("Loaded scene JSON '%s' (%zu entities)", m_level.name.c_str(), m_level.entities.size());
        } else {
            m_level = fps::scene::CreateDefaultGrayboxLevel();
            loadWeaponsFromDir();
        }

        PresentLoadingScreen("UPLOADING LIGHTMAPS & HUD...", 0.52f);
        {
            const auto& env = m_level.environment;
            fps::renderer::EnvironmentConfig ecfg{};
            ecfg.usePanorama = (env.skyMode == fps::scene::SkyMode::Panorama);
            ecfg.panoramaPath = env.skyboxPath.empty() ? "" : m_models.ResolvePath(env.skyboxPath, false);
            ecfg.skyZenithColor = env.skyZenithColor;
            ecfg.skyHorizonColor = env.skyHorizonColor;
            ecfg.groundColor = env.groundColor;
            ecfg.sunDirection = env.sunDirection;
            ecfg.sunColor = env.sunColor;
            ecfg.sunIntensity = env.sunIntensity;
            ecfg.ambientIntensity = env.ambientIntensity;
            ecfg.reflectionIntensity = env.reflectionIntensity;
            ecfg.skyExposure = env.skyExposure;
            ecfg.skyRotationDeg = env.skyRotationDeg;
            ecfg.fogEnabled = env.fogEnabled;
            ecfg.fogColor = env.fogColor;
            ecfg.fogStart = env.fogStart;
            ecfg.fogEnd = env.fogEnd;
            ecfg.tonemapEnabled = env.tonemapEnabled;
            ecfg.tonemapExposure = env.tonemapExposure;
            ecfg.colorSaturation = env.colorSaturation;
            ecfg.colorTemperature = env.colorTemperature;
            ecfg.shadowNearDistance = env.shadowNearDistance;
            ecfg.shadowFarDistance = env.shadowFarDistance;
            ecfg.shadowNearResolution = env.shadowNearResolution;
            ecfg.shadowFarResolution = env.shadowFarResolution;
            m_renderer.SetEnvironment(ecfg);
            const bool finalShadows = m_hasUserShadowOverride ? m_userShadowsEnabled : env.realtimeShadows;
            m_renderer.SetShadowsEnabled(finalShadows);
            m_renderer.SetSkyboxEnabled(true);
        }
        if (!m_level.externalLightmapFiles.empty() && m_level.bakedLightmapPages.empty()) {
            for (size_t pi = 0; pi < m_level.externalLightmapFiles.size(); ++pi) {
                if (!m_level.externalLightmapFiles[pi].empty()) {
                    const std::string resPath = m_models.ResolvePath(m_level.externalLightmapFiles[pi], false);
                    fps::renderer::LightmapBaker::LoadExternalLightmapPage(m_level, static_cast<int>(pi), resPath);
                }
            }
        }
        if (!m_level.bakedLightmapPages.empty()) {
            m_scene.UploadBakedLightmapPages(m_level.bakedLightmapPages);
            FPS_LOG_INFO("Uploaded %zu baked lightmap page(s) to GPU", m_level.bakedLightmapPages.size());
        } else if (m_level.bakedLightmapSize > 0 && !m_level.bakedLightmapRGBA.empty()) {
            m_scene.UploadBakedLightmap(static_cast<int>(m_level.bakedLightmapSize),
                                        static_cast<int>(m_level.bakedLightmapSize),
                                        m_level.bakedLightmapRGBA.data());
        }

        if (m_level.hasPackedHudLayout) {
            m_hudLayout = m_level.hudLayout;
        } else if (!fps::ui::LoadUILayoutJson(ResolveHudPath(), m_hudLayout)) {
            m_hudLayout = fps::ui::CreateDefaultHudLayout();
        }
        fps::ui::EnsureDefaultHudWidgets(m_hudLayout);
        {
            int dw = 1280, dh = 720;
            GetWindow().GetDrawableSize(dw, dh);
            GetInput().SyncTouchButtonsFromLayout(m_hudLayout, dw, dh);
            m_lastHudSyncW = dw;
            m_lastHudSyncH = dh;
        }

        // Pre-warm unique 3D models with live progress bar updates so Windows never flags the window as unresponsive
        {
            std::vector<std::pair<std::string, std::string>> uniqueModels;
            for (const auto& e : m_level.entities) {
                if (e.modelPath.empty()) continue;
                bool dup = false;
                for (const auto& um : uniqueModels) {
                    if (um.first == e.modelPath && um.second == e.modelTexturePath) { dup = true; break; }
                }
                if (!dup) uniqueModels.emplace_back(e.modelPath, e.modelTexturePath);
            }
            for (size_t mi = 0; mi < uniqueModels.size(); ++mi) {
                const float p = 0.56f + 0.18f * (static_cast<float>(mi) / static_cast<float>(std::max<size_t>(1, uniqueModels.size())));
                PresentLoadingScreen("LOADING 3D MODELS...", p, uniqueModels[mi].first.c_str());
                m_models.GetOrLoad(uniqueModels[mi].first, uniqueModels[mi].second);
            }
        }

        PresentLoadingScreen("BUILDING PHYSICS COLLIDERS...", 0.76f);
        FPS_LOG_INFO("[Load] Building physics & loading 3D models...");
        fps::core::FlushLogFile();
        m_player.Shutdown();
        m_physics.Shutdown();
        m_physics.Initialize();
        m_scene.BuildPhysicsFromLevel(m_physics, m_level, false, &m_models);
        {
            int loadedUv2 = 0;
            if (!m_level.uv2CacheFile.empty()) {
                const std::string uv2Abs = m_models.ResolvePath(m_level.uv2CacheFile, false);
                loadedUv2 = fps::renderer::LightmapBaker::LoadUv2Cache(&m_models, uv2Abs);
                if (loadedUv2 == 0) {
                    loadedUv2 = fps::renderer::LightmapBaker::LoadUv2Cache(
                        &m_models, m_models.ResolvePath("Levels/" + m_level.uv2CacheFile, false));
                }
            }
            if (loadedUv2 == 0) {
                namespace fs = std::filesystem;
                const std::string stem = !jsonPath.empty()
                    ? fs::path(jsonPath).stem().string()
                    : fs::path(archivePath).stem().string();
                if (!stem.empty()) {
                    const std::string autoUv2 = ResolveInAssets("Levels/Lightmaps/" + stem + "_uv2.bin");
                    loadedUv2 = fps::renderer::LightmapBaker::LoadUv2Cache(&m_models, autoUv2);
                }
            }
            FPS_LOG_INFO("[Load] UV2 cache result: %d submeshes (cacheField='%s')", loadedUv2, m_level.uv2CacheFile.c_str());
        }
        fps::core::FlushLogFile();

        PresentLoadingScreen("BUILDING NAVIGATION MESH...", 0.85f);
        FPS_LOG_INFO("[Load] Building/loading navigation mesh...");
        fps::core::FlushLogFile();
        if (!m_level.packedNavMesh.empty()) {
            m_navMesh.LoadFromBinary(m_level.packedNavMesh);
        } else {
            m_navMesh.BuildFromLevel(m_level, {}, &m_models);
        }
        fps::core::FlushLogFile();

        PresentLoadingScreen("SPAWNING ENTITIES & WEAPONS...", 0.95f);
        FPS_LOG_INFO("[Load] Spawning entities & weapons...");
        fps::core::FlushLogFile();
        m_levelLoaded = true;
        m_loadedSceneName = (m_hasProject && m_activeSceneIndex >= 0 && m_activeSceneIndex < static_cast<int>(m_project.scenes.size()))
            ? m_project.scenes[static_cast<size_t>(m_activeSceneIndex)].name
            : m_level.name;
        m_missionRestoreState = fps::gameplay::CampaignDataManager::CaptureRestoreState(m_level);
        if (enterPlaying) {
            RestartMatch(true);
        }
        FPS_LOG_INFO("[Load] LoadSceneAtIndex finished!");
        fps::core::FlushLogFile();
    }

    [[nodiscard]] bool HasCampaignMissions() const {
        return !m_campaignData.missions.empty();
    }

    int FindProjectSceneIndexByName(const std::string& sceneName) const {
        if (!m_hasProject || m_project.scenes.empty() || sceneName.empty()) return 0;
        for (int i = 0; i < static_cast<int>(m_project.scenes.size()); ++i) {
            if (m_project.scenes[static_cast<size_t>(i)].name == sceneName) return i;
        }
        return 0;
    }

    void LaunchMission(int missionIndex) {
        if (!HasCampaignMissions()) {
            if (!m_levelLoaded || missionIndex != m_activeSceneIndex) {
                LoadSceneAtIndex(missionIndex, true);
            } else {
                RestartMatch(true);
            }
            return;
        }

        const int count = static_cast<int>(m_campaignData.missions.size());
        const int clampedIdx = ((missionIndex % count) + count) % count;
        const auto& mission = m_campaignData.missions[static_cast<size_t>(clampedIdx)];
        const int targetSceneIdx = FindProjectSceneIndexByName(mission.linkedSceneName);
        const std::string targetSceneName = (m_hasProject && targetSceneIdx >= 0 && targetSceneIdx < static_cast<int>(m_project.scenes.size()))
            ? m_project.scenes[static_cast<size_t>(targetSceneIdx)].name
            : mission.linkedSceneName;

        const bool canHotSwap = m_levelLoaded && !targetSceneName.empty() && (m_loadedSceneName == targetSceneName);
        if (canHotSwap) {
            FPS_LOG_INFO("[CAMPAIGN] Hot-swapping to mission '%s' (%s) on already-loaded scene '%s' (zero asset reload)",
                         mission.name.c_str(), mission.id.c_str(), m_loadedSceneName.c_str());
            fps::gameplay::CampaignDataManager::RestoreLevelState(m_level, m_missionRestoreState);
            m_campaignData.ApplyMissionToLevel(mission, m_level);

            // Rebuild lightweight physics colliders for newly enabled/disabled mission entities
            m_player.Shutdown();
            m_physics.Shutdown();
            m_physics.Initialize();
            m_scene.BuildPhysicsFromLevel(m_physics, m_level, false, &m_models);
        } else {
            LoadSceneAtIndex(targetSceneIdx, false);
            m_campaignData.ApplyMissionToLevel(mission, m_level);
            // Rebuild physics with mission-filtered entities
            m_player.Shutdown();
            m_physics.Shutdown();
            m_physics.Initialize();
            m_scene.BuildPhysicsFromLevel(m_physics, m_level, false, &m_models);
        }

        m_activeMissionIndex = clampedIdx;
        RestartMatch(true);

        if (mission.introCutsceneId != 0) {
            m_gameplay.StartCutscene(mission.introCutsceneId);
        }
        if (mission.onStartActionListId != 0) {
            m_gameplay.TriggerActionList(mission.onStartActionListId);
        }
        PresentLoadingScreen("READY", 1.0f);
        m_screenEffects.StartFadeIn(0.45f);
    }

    void SwitchSceneWithFade(int targetIndex) {
        if (m_screenEffects.IsFading()) return;
        m_screenEffects.StartFadeOut(0.40f, {0.0f, 0.0f, 0.0f}, [this, targetIndex]() {
            LoadSceneAtIndex(targetIndex, true);
        });
    }

    [[nodiscard]] bool IsMultiplayerPvP() const {
        return m_netSession.IsActive() && m_netSession.GetMatchMode() != fps::net::NetMatchMode::CoopPvE;
    }

    void PushLevelSpawnPointsToNetSession() {
        std::vector<fps::net::NetSpawnPoint> spawns;
        for (const auto& e : m_level.entities) {
            if (e.type != fps::scene::EntityType::PlayerSpawn) continue;
            if (!m_level.IsEntityEffectivelyEnabled(e)) continue;
            const glm::mat4 world = m_level.ComputeEntityWorldMatrix(e);
            fps::net::NetSpawnPoint sp{};
            sp.position = glm::vec3(world[3]);
            sp.yaw = glm::radians(e.rotationDeg.y);
            sp.team = static_cast<fps::net::NetTeam>(std::min<uint8_t>(e.spawnTeam, 2u));
            spawns.push_back(sp);
        }
        m_netSession.SetSpawnPoints(std::move(spawns));
    }

    void RestartMatch(bool enterPlaying) {
        m_killCount = 0;
        m_headshotCount = 0;
        m_missionElapsedSec = 0.0f;
        m_hitmarkerTimer = 0.0f;
        m_mpWaitingRespawn = false;
        m_mpRespawnCountdown = 0.0f;
        m_vfx.Reset();
        m_grenades.Reset();
        m_gameplay.RestoreDoorTransforms(m_level);

        const bool isPvP = IsMultiplayerPvP();
        if (isPvP) {
            // PvP Mode: strictly exclude campaign objectives, extraction points, cutscenes, triggers, and campaign AI
            m_gameplay.Reset();
            m_combat.ClearAgents();
            m_gameMode.reset();
            PushLevelSpawnPointsToNetSession();
        } else {
            FPS_LOG_INFO("[Load] Building gameplay from level...");
            fps::core::FlushLogFile();
            m_gameplay.BuildFromLevel(m_level, &m_physics);
            FPS_LOG_INFO("[Load] Spawning combat agents...");
            fps::core::FlushLogFile();
            m_combat.SetDifficulty(m_difficulty);
            m_combat.SpawnFromLevel(m_physics, m_level);
            if (!m_gameplay.GetObjectives().empty()) {
                glm::vec3 objPts[8];
                const int oc = std::min(static_cast<int>(m_gameplay.GetObjectives().size()), 8);
                for (int oi = 0; oi < oc; ++oi) objPts[oi] = m_gameplay.GetObjectives()[static_cast<size_t>(oi)].center;
                m_combat.SetObjectiveTargets(objPts, oc);
            }
        }
        FPS_LOG_INFO("[Load] Initializing player & weapons...");
        fps::core::FlushLogFile();
        glm::vec3 initialSpawn = m_scene.FindPlayerSpawn(m_level);
        float initialYaw = 0.0f;
        if (isPvP) {
            if (const auto* lp = m_netSession.FindPlayer(m_netSession.GetLocalPlayerId())) {
                initialSpawn = lp->pos;
                initialYaw = lp->yaw;
            }
        }
        m_player.Initialize(m_physics, initialSpawn);

        RebuildWeaponsFromLoadout(true);

        // Start level-configured GameMode only for Single-Player / Co-op PvE
        if (!isPvP) {
            m_gameMode = fps::gameplay::CreateGameMode(m_level.gameMode);
            if (m_gameMode) {
                m_gameMode->OnMatchStart(m_level.gameMode, m_combat.GetAliveEnemyCount());
                m_gameMode->SetHasLevelEndPoint(m_gameplay.HasLevelEndPoint());
                m_combat.SetAutoRespawn(m_gameMode->GetStatus().enemiesAutoRespawn);
                const bool lockEnd = (m_level.gameMode.type == fps::gameplay::GameModeType::Campaign &&
                                      !m_gameMode->GetStatus().objectivesComplete);
                m_gameplay.SetLevelEndUnlocked(!lockEnd);
            }
        }
        int defaultSlot = -1;
        for (int wi = 0; wi < static_cast<int>(m_level.weapons.size()); ++wi) {
            if (m_level.weapons[wi].id == "ak47") {
                defaultSlot = wi;
                break;
            }
        }
        if (defaultSlot >= 0) {
            m_weapons.EquipSlot(defaultSlot, true);
        } else if (!m_weapons.EquipSlot(1, true)) {
            m_weapons.EquipSlot(0, true);
        }

        m_camera.SetYawPitch(initialYaw, 0.0f);
        m_camera.SetPosition(m_player.GetInterpolatedEyePosition(1.0f));
        if (enterPlaying) {
            m_matchState = MatchState::Playing;
            if (!isPvP) {
                m_gameplay.StartIntroCutsceneIfAny();
            }
            m_screenEffects.StartFadeIn(0.40f);
            GetWindow().SetRelativeMouseMode(true);
        }
    }

    void LoadFromCheckpoint() {
        if (!m_gameplay.HasCheckpoint()) {
            RestartMatch(true);
            return;
        }
        const fps::scene::CheckpointSnapshot cp = m_gameplay.GetCheckpoint();
        m_hitmarkerTimer = 0.0f;
        m_vfx.Reset();
        m_grenades.Reset();
        m_player.Initialize(m_physics, cp.playerPos);
        m_camera.SetYawPitch(cp.playerYaw, 0.0f);
        m_camera.SetPosition(m_player.GetInterpolatedEyePosition(1.0f));
        m_combat.SetDifficulty(m_difficulty);
        m_combat.RestorePlayerState(std::max(cp.playerHealth, 65.0f), cp.playerArmor);
        m_gameplay.RestoreFromCheckpoint(cp);
        m_matchState = MatchState::Playing;
        m_screenEffects.StartFadeIn(0.35f);
        GetWindow().SetRelativeMouseMode(true);
    }

    std::string ResolveInAssets(const std::string& subPath) const {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!m_assetsDir.empty()) {
            const fs::path p = fs::path(m_assetsDir) / subPath;
            if (fs::exists(p, ec)) {
                return p.generic_string();
            }
        }
        return ResolveAssetPath("Assets/" + subPath);
    }

    std::string ResolveHudPath() const {
        std::error_code ec;
        if (m_hasProject && !m_project.hudUiPath.empty() && std::filesystem::exists(m_project.hudUiPath, ec)) {
            return m_project.hudUiPath;
        }
        return ResolveInAssets("UI/hud.ui.json");
    }

    std::string ResolveMainMenuPath() const {
        return ResolveInAssets("UI/main_menu.ui.json");
    }

    void HotReloadWeaponsAndHud() {
        namespace fs = std::filesystem;
        const std::string weaponsDir = ResolveInAssets("Weapons");
        std::vector<std::string> files;
        std::error_code ec;
        if (fs::exists(weaponsDir, ec) && fs::is_directory(weaponsDir, ec)) {
            for (const auto& entry : fs::directory_iterator(weaponsDir, ec)) {
                if (entry.is_regular_file(ec) && entry.path().extension() == ".json") {
                    files.push_back(entry.path().generic_string());
                }
            }
        }
        std::sort(files.begin(), files.end());

        int updated = 0;
        for (const auto& f : files) {
            fps::shooting::WeaponConfig cfg;
            if (!fps::shooting::LoadWeaponConfigFromFile(f, cfg)) continue;

            // Update matching weapon slot in-place (preserving current slot & ammo)
            bool matched = false;
            for (int i = 0; i < m_weapons.GetWeaponCount(); ++i) {
                if (auto* existing = m_weapons.GetMutableWeaponConfig(i)) {
                    if (existing->id == cfg.id) {
                        *existing = cfg;
                        matched = true;
                        ++updated;
                        break;
                    }
                }
            }
            if (!matched) {
                m_weapons.AddWeapon(cfg);
                ++updated;
            }
            for (auto& lw : m_level.weapons) {
                if (lw.id == cfg.id) {
                    lw = cfg;
                    break;
                }
            }
        }

        // Also hot-reload HUD & Main Menu layout JSONs if present
        fps::ui::UILayout reloadedHud;
        if (fps::ui::LoadUILayoutJson(ResolveHudPath(), reloadedHud)) {
            fps::ui::EnsureDefaultHudWidgets(reloadedHud);
            m_hudLayout = std::move(reloadedHud);
            int dw = 1280, dh = 720;
            GetWindow().GetDrawableSize(dw, dh);
            GetInput().SyncTouchButtonsFromLayout(m_hudLayout, dw, dh);
        }
        fps::ui::UILayout reloadedMenu;
        if (fps::ui::LoadUILayoutJson(ResolveMainMenuPath(), reloadedMenu)) {
            m_mainMenuLayout = std::move(reloadedMenu);
        }

        FPS_LOG_INFO("[HOT-RELOAD] Reloaded %d weapon config(s), HUD & Main Menu (F5)", updated);
    }

    void OnFixedUpdate(float fixedDt) override {
        fps::platform::InputState input = GetInput().GetState();
        m_screenEffects.FixedUpdate(fixedDt);

        if (input.hotReloadPressed) {
            HotReloadWeaponsAndHud();
        }
        if (input.toggleShadowsPressed) {
            m_hasUserShadowOverride = true;
            m_userShadowsEnabled = !m_renderer.IsShadowsEnabled();
            m_renderer.SetShadowsEnabled(m_userShadowsEnabled);
            SaveRuntimeSettings();
            FPS_LOG_INFO("[Settings] Realtime Shadows %s", m_userShadowsEnabled ? "ON" : "OFF");
        }
        if (input.cycleRenderScalePressed) {
            if (m_renderScale > 0.90f) m_renderScale = 0.80f;
            else if (m_renderScale > 0.72f) m_renderScale = 0.65f;
            else m_renderScale = 1.0f;
            m_renderer.SetRenderScale(m_renderScale);
            SaveRuntimeSettings();
            FPS_LOG_INFO("[Settings] Render Scale: %d%%", static_cast<int>(m_renderScale * 100.0f + 0.5f));
        }

        // Loop menu music during pre-match menus (MainMenu / LevelSelect / MultiplayerLobby / pre-deploy Loadout)
        const bool wantMenuMusic = (m_matchState == MatchState::MainMenu ||
                                    m_matchState == MatchState::LevelSelect ||
                                    m_matchState == MatchState::MultiplayerLobby ||
                                    (m_matchState == MatchState::Loadout && !m_loadoutFromPause));
        const bool wantBattleAmbiance = (m_matchState == MatchState::Playing);
        if (wantMenuMusic) {
            m_audio.PlayLoopingMusic(fps::audio::SoundId::MenuMusic, 0.35f);
        } else if (wantBattleAmbiance) {
            m_audio.PlayLoopingMusic(fps::audio::SoundId::BattleAmbiance, 0.16f);
        } else if (m_audio.IsMusicPlaying()) {
            m_audio.StopMusic();
        }

        // Match menu state transitions: MainMenu -> LevelSelect -> Loadout -> Playing -> LevelClear / PlayerDead
        if (m_matchState == MatchState::MainMenu) {
            bool playRequested = input.menuConfirmPressed;
            if (input.uiClickPressed) {
                int dw = 1280, dh = 720;
                GetWindow().GetDrawableSize(dw, dh);
                const auto hit = fps::ui::HitTestLayout(
                    m_mainMenuLayout, input.uiClickPos.x, input.uiClickPos.y,
                    static_cast<float>(dw), static_cast<float>(dh));
                if (hit == fps::ui::UIBinding::MenuPlay) {
                    playRequested = true;
                } else if (hit == fps::ui::UIBinding::MenuMultiplayer) {
                    m_netSession.StartLanDiscovery();
                    m_matchState = MatchState::MultiplayerLobby;
                    m_audio.Play2D(fps::audio::SoundId::Equip, 0.50f, 0.02f);
                    return;
                } else if (hit == fps::ui::UIBinding::MenuQuit) {
                    SDL_Event quitEv{};
                    quitEv.type = SDL_EVENT_QUIT;
                    SDL_PushEvent(&quitEv);
                    return;
                }
            }
            if (playRequested) {
                m_pendingSceneIndex = HasCampaignMissions()
                    ? std::clamp(m_activeMissionIndex >= 0 ? m_activeMissionIndex : 0, 0, static_cast<int>(m_campaignData.missions.size()) - 1)
                    : m_activeSceneIndex;
                m_matchState = MatchState::LevelSelect;
                m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                return;
            }
            if (m_levelLoaded) {
                m_models.UpdateAnimations(fixedDt, m_level);
            }
            return;
        }
        if (m_matchState == MatchState::LevelSelect) {
            const int entryCount = HasCampaignMissions()
                ? static_cast<int>(m_campaignData.missions.size())
                : ((m_hasProject && !m_project.scenes.empty()) ? static_cast<int>(m_project.scenes.size()) : 1);
            if (input.uiClickPressed) {
                int dw = 1280, dh = 720;
                GetWindow().GetDrawableSize(dw, dh);
                const auto hit = fps::ui::UIRenderer::HitTestLevelSelectMenu(dw, dh, entryCount, input.uiClickPos.x, input.uiClickPos.y);
                if (hit.backPressed) {
                    m_matchState = MatchState::MainMenu;
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                    return;
                }
                if (hit.selectedIndex >= 0 && hit.selectedIndex < entryCount) {
                    m_pendingSceneIndex = hit.selectedIndex;
                    EnsureLoadoutWeaponsAvailable();
                    m_loadoutFromPause = false;
                    m_matchState = MatchState::Loadout;
                    m_audio.Play2D(fps::audio::SoundId::Equip, 0.50f, 0.02f);
                    return;
                }
            }
            if (input.menuConfirmPressed) {
                EnsureLoadoutWeaponsAvailable();
                m_loadoutFromPause = false;
                m_matchState = MatchState::Loadout;
                return;
            }
            return;
        }
        if (m_matchState == MatchState::MultiplayerLobby) {
            m_netSession.FixedUpdate(fixedDt);

            auto connectDirect = [&]() {
                std::string host;
                uint16_t port = fps::net::kDefaultServerPort;
                ParseHostPort(m_mpDirectIp, host, port);
                SaveLastServerAddress();
                if (m_mpEditingAddress) {
                    m_mpEditingAddress = false;
                    SDL_StopTextInput(GetWindow().GetHandle());
                }
                m_netSession.ConnectToServer("Operator_Client", host, port);
                m_audio.Play2D(fps::audio::SoundId::Equip, 0.55f, 0.02f);
            };

            if (m_mpEditingAddress) {
                auto appendFiltered = [&](const char* str) {
                    if (!str) return;
                    for (const char* p = str; *p != '\0' && m_mpDirectIp.size() < 64; ++p) {
                        const char c = *p;
                        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                            c == '.' || c == ':' || c == '-' || c == '_') {
                            m_mpDirectIp.push_back(c);
                        }
                    }
                };
                if (!input.textInputChars.empty()) {
                    appendFiltered(input.textInputChars.c_str());
                }
                if (input.textBackspacePressed && !m_mpDirectIp.empty()) {
                    m_mpDirectIp.pop_back();
                }
                if (input.textPastePressed) {
                    if (char* clip = SDL_GetClipboardText()) {
                        m_mpDirectIp.clear();
                        appendFiltered(clip);
                        SDL_free(clip);
                    }
                }
                if (input.menuConfirmPressed) {
                    connectDirect();
                    return;
                }
                if (input.pausePressed) {
                    m_mpEditingAddress = false;
                    SDL_StopTextInput(GetWindow().GetHandle());
                }
            }

            std::string netScene;
            fps::net::NetMatchMode netMode = fps::net::NetMatchMode::PvP_TDM;
            if (m_netSession.ConsumeMatchStart(netScene, netMode)) {
                if (m_mpEditingAddress) {
                    m_mpEditingAddress = false;
                    SDL_StopTextInput(GetWindow().GetHandle());
                }
                const int targetIdx = FindProjectSceneIndexByName(netScene);
                if (!m_levelLoaded || m_activeSceneIndex != targetIdx) {
                    LoadSceneAtIndex(targetIdx, false);
                }
                m_activeMissionIndex = -1;
                RestartMatch(true);
                SyncRemotePlayerHitboxes();
                return;
            }

            if (input.uiClickPressed) {
                int dw = 1280, dh = 720;
                GetWindow().GetDrawableSize(dw, dh);
                using MAct = fps::ui::MultiplayerMenuAction;
                const auto& lanSrvs = m_netSession.GetDiscoveredServers();
                const MAct act = fps::ui::UIRenderer::HitTestMultiplayerMenu(
                    dw, dh, m_netSession.IsActive(), m_netSession.IsServer(),
                    static_cast<int>(lanSrvs.size()), input.uiClickPos.x, input.uiClickPos.y);
                if (act != MAct::EditDirectAddress && m_mpEditingAddress) {
                    m_mpEditingAddress = false;
                    SDL_StopTextInput(GetWindow().GetHandle());
                    SaveLastServerAddress();
                }
                if (act == MAct::Back) {
                    m_netSession.Disconnect();
                    m_netSession.StopLanDiscovery();
                    m_matchState = MatchState::MainMenu;
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                    return;
                } else if (act == MAct::HostLan) {
                    const std::string hostScene = (m_hasProject && !m_project.scenes.empty())
                        ? m_project.scenes[static_cast<size_t>(m_mpSceneIdx % m_project.scenes.size())].name
                        : "CityBlocks";
                    m_netSession.StartListenServer("Operator_Host", hostScene, fps::net::NetMatchMode::PvP_TDM);
                    m_audio.Play2D(fps::audio::SoundId::Equip, 0.55f, 0.02f);
                } else if (act == MAct::EditDirectAddress) {
                    m_mpEditingAddress = true;
                    SDL_StartTextInput(GetWindow().GetHandle());
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.40f, 0.02f);
                } else if (act == MAct::JoinDirect) {
                    connectDirect();
                } else if (act == MAct::Disconnect) {
                    m_netSession.Disconnect();
                    m_netSession.StartLanDiscovery();
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                } else if (act == MAct::CycleMode) {
                    m_netSession.CycleMatchMode();
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                } else if (act == MAct::CycleScene && m_hasProject && !m_project.scenes.empty()) {
                    m_mpSceneIdx = (m_mpSceneIdx + 1) % static_cast<int>(m_project.scenes.size());
                    m_netSession.SetSceneName(m_project.scenes[static_cast<size_t>(m_mpSceneIdx)].name);
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                } else if (act == MAct::ToggleReady) {
                    m_netSession.ToggleReady();
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                } else if (act == MAct::SwitchTeam) {
                    m_netSession.SwitchTeam();
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                } else if (act == MAct::StartMatch) {
                    m_netSession.StartMatch();
                    m_audio.Play2D(fps::audio::SoundId::Equip, 0.60f, 0.02f);
                } else if (act >= MAct::JoinLan0 && act <= MAct::JoinLan3) {
                    const size_t idx = static_cast<size_t>(static_cast<uint8_t>(act) - static_cast<uint8_t>(MAct::JoinLan0));
                    if (idx < lanSrvs.size()) {
                        m_netSession.ConnectToServer("Operator_LAN", lanSrvs[idx].ip, lanSrvs[idx].port);
                        m_audio.Play2D(fps::audio::SoundId::Equip, 0.55f, 0.02f);
                    }
                }
            }
            return;
        }
        if (m_matchState == MatchState::LevelClear || m_matchState == MatchState::PlayerDead) {
            const bool isVictory = (m_matchState == MatchState::LevelClear);
            const int totalEntries = HasCampaignMissions()
                ? static_cast<int>(m_campaignData.missions.size())
                : ((m_hasProject && !m_project.scenes.empty()) ? static_cast<int>(m_project.scenes.size()) : 1);
            const int curEntryIdx = HasCampaignMissions() ? m_activeMissionIndex : m_activeSceneIndex;
            const bool hasNext = isVictory && (curEntryIdx >= 0 && curEntryIdx + 1 < totalEntries);

            if (input.uiClickPressed) {
                int dw = 1280, dh = 720;
                GetWindow().GetDrawableSize(dw, dh);
                using EAct = fps::ui::EndScreenAction;
                const EAct act = fps::ui::UIRenderer::HitTestEndScreen(dw, dh, input.uiClickPos.x, input.uiClickPos.y);
                if (act == EAct::Primary) {
                    if (isVictory && hasNext) {
                        m_pendingSceneIndex = curEntryIdx + 1;
                        LaunchMission(m_pendingSceneIndex);
                    } else if (!isVictory && m_gameplay.HasCheckpoint()) {
                        LoadFromCheckpoint();
                    } else {
                        RestartMatch(true);
                    }
                    return;
                } else if (act == EAct::Secondary) {
                    if (isVictory) {
                        RestartMatch(true);
                    } else if (m_gameplay.HasCheckpoint()) {
                        RestartMatch(true);
                    } else {
                        EnsureLoadoutWeaponsAvailable();
                        m_pendingSceneIndex = std::max(0, curEntryIdx);
                        m_loadoutFromPause = false;
                        m_matchState = MatchState::Loadout;
                    }
                    return;
                } else if (act == EAct::LevelSelect) {
                    m_matchState = MatchState::LevelSelect;
                    return;
                } else if (act == EAct::MainMenu) {
                    m_matchState = MatchState::MainMenu;
                    return;
                }
            }
            if (input.menuConfirmPressed) {
                if (isVictory && hasNext) {
                    m_pendingSceneIndex = curEntryIdx + 1;
                    LaunchMission(m_pendingSceneIndex);
                } else if (!isVictory && m_gameplay.HasCheckpoint()) {
                    LoadFromCheckpoint();
                } else {
                    RestartMatch(true);
                }
            }
            return;
        }
        if (m_matchState == MatchState::Paused) {
            if (input.uiClickPressed) {
                int dw = 1280, dh = 720;
                GetWindow().GetDrawableSize(dw, dh);
                using Act = fps::ui::SettingsMenuAction;
                const Act act = fps::ui::UIRenderer::HitTestSettingsMenu(dw, dh, input.uiClickPos.x, input.uiClickPos.y);
                bool changed = false;
                switch (act) {
                    case Act::SensDec: m_lookSensitivity = std::clamp(m_lookSensitivity - 0.1f, 0.3f, 2.5f); changed = true; break;
                    case Act::SensInc: m_lookSensitivity = std::clamp(m_lookSensitivity + 0.1f, 0.3f, 2.5f); changed = true; break;
                    case Act::FovDec:  m_baseFov = std::clamp(m_baseFov - 5.0f, 60.0f, 105.0f); changed = true; break;
                    case Act::FovInc:  m_baseFov = std::clamp(m_baseFov + 5.0f, 60.0f, 105.0f); changed = true; break;
                    case Act::VolDec:
                        m_masterVolume = std::clamp(m_masterVolume - 0.1f, 0.0f, 1.0f);
                        m_audio.SetMasterVolume(m_masterVolume);
                        changed = true;
                        break;
                    case Act::VolInc:
                        m_masterVolume = std::clamp(m_masterVolume + 0.1f, 0.0f, 1.0f);
                        m_audio.SetMasterVolume(m_masterVolume);
                        changed = true;
                        break;
                    case Act::ToggleShadows:
                        m_hasUserShadowOverride = true;
                        m_userShadowsEnabled = !m_renderer.IsShadowsEnabled();
                        m_renderer.SetShadowsEnabled(m_userShadowsEnabled);
                        changed = true;
                        break;
                    case Act::CycleRenderScale:
                        if (m_renderScale > 0.90f) m_renderScale = 0.80f;
                        else if (m_renderScale > 0.72f) m_renderScale = 0.65f;
                        else m_renderScale = 1.0f;
                        m_renderer.SetRenderScale(m_renderScale);
                        changed = true;
                        break;
                    case Act::ToggleAimAssist:
                        m_aimAssistEnabled = !m_aimAssistEnabled;
                        changed = true;
                        break;
                    case Act::CycleDifficulty: {
                        const uint8_t nextIdx = static_cast<uint8_t>((static_cast<uint8_t>(m_difficulty) + 1) % 3);
                        m_difficulty = static_cast<fps::scene::DifficultyPreset>(nextIdx);
                        m_combat.SetDifficulty(m_difficulty);
                        changed = true;
                        break;
                    }
                    case Act::Resume:
                        m_matchState = MatchState::Playing;
                        GetWindow().SetRelativeMouseMode(true);
                        return;
                    case Act::OpenLoadout:
                        if (m_weapons.HasActiveWeapon()) {
                            m_loadoutWeaponIdx = m_weapons.GetActiveSlot();
                        }
                        m_loadoutFromPause = true;
                        m_matchState = MatchState::Loadout;
                        m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                        return;
                    case Act::Restart:
                        RestartMatch(true);
                        return;
                    case Act::QuitToMenu:
                        if (m_mpWaitingRespawn) {
                char respMsg[64];
                std::snprintf(respMsg, sizeof(respMsg), "ELIMINATED  //  RESPAWNING IN %.1fS", m_mpRespawnCountdown);
                m_uiRenderer.RenderAlertBanner(dw, dh, respMsg, 1.0f, false);
            }
            if (m_netSession.IsActive()) {
                            ClearRemotePlayerHitboxes();
                            m_netSession.Disconnect();
                        }
                        m_matchState = MatchState::MainMenu;
                        GetWindow().SetRelativeMouseMode(false);
                        return;
                    default: break;
                }
                if (changed) {
                    SaveRuntimeSettings();
                    m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                }
            }
            if (GetWindow().IsRelativeMouseMode() || input.menuConfirmPressed) {
                m_matchState = MatchState::Playing;
                GetWindow().SetRelativeMouseMode(true);
            }
            return;
        }
        if (m_matchState == MatchState::Loadout) {
            if (input.uiClickPressed) {
                int dw = 1280, dh = 720;
                GetWindow().GetDrawableSize(dw, dh);
                using LAct = fps::ui::LoadoutMenuAction;
                const LAct act = fps::ui::UIRenderer::HitTestLoadoutMenu(dw, dh, input.uiClickPos.x, input.uiClickPos.y);
                const int wCount = static_cast<int>(m_level.weapons.size());
                switch (act) {
                    case LAct::PrevWeapon:
                        if (wCount > 0) m_loadoutWeaponIdx = (m_loadoutWeaponIdx + wCount - 1) % wCount;
                        m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                        break;
                    case LAct::NextWeapon:
                        if (wCount > 0) m_loadoutWeaponIdx = (m_loadoutWeaponIdx + 1) % wCount;
                        m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                        break;
                    case LAct::CycleOptic:    CycleLoadoutSlot(fps::shooting::AttachmentSlot::Optic); break;
                    case LAct::CycleMuzzle:   CycleLoadoutSlot(fps::shooting::AttachmentSlot::Muzzle); break;
                    case LAct::CycleGrip:     CycleLoadoutSlot(fps::shooting::AttachmentSlot::Grip); break;
                    case LAct::CycleMagazine: CycleLoadoutSlot(fps::shooting::AttachmentSlot::Magazine); break;
                    case LAct::Back:
                        m_matchState = m_loadoutFromPause ? MatchState::Paused : MatchState::LevelSelect;
                        m_audio.Play2D(fps::audio::SoundId::DryFire, 0.45f, 0.02f);
                        return;
                    case LAct::Deploy:
                        if (!m_loadoutFromPause) {
                            LaunchMission(m_pendingSceneIndex);
                        } else {
                            m_matchState = MatchState::Playing;
                            GetWindow().SetRelativeMouseMode(true);
                        }
                        return;
                    default: break;
                }
            }
            if (input.menuConfirmPressed) {
                if (!m_loadoutFromPause) {
                    LaunchMission(m_pendingSceneIndex);
                } else {
                    m_matchState = MatchState::Playing;
                    GetWindow().SetRelativeMouseMode(true);
                }
            }
            return;
        }

        // Entering pause if user pressed Esc and freed cursor (unless a cutscene is playing — Esc skips it!)
        if (m_gameplay.IsCutsceneActive()) {
            const auto& cs = m_gameplay.GetActiveCutscene();
            if (cs.skippable && (input.jumpPressed || input.menuConfirmPressed || input.pausePressed || !GetWindow().IsRelativeMouseMode())) {
                m_gameplay.SkipCutscene();
                GetWindow().SetRelativeMouseMode(true);
                m_screenEffects.StartFadeIn(0.28f);
                return;
            }
            m_gameplay.FixedUpdate(fixedDt, m_player.GetInterpolatedPosition(1.0f), &m_physics, &m_combat.GetAgents(), m_camera.GetForward(), false);
            m_gameplay.ApplyDoorUpdates(m_level, m_scene, m_physics);
            std::string csAudio;
            if (m_gameplay.ConsumeRadioAudio(csAudio) && !csAudio.empty()) {
                m_audio.PlayCustom2D(ResolveInAssets(csAudio), fps::audio::SoundId::Pickup, 0.85f, 0.0f);
            }
            m_models.UpdateAnimations(fixedDt, m_level);
            return;
        }
        if (!GetWindow().IsRelativeMouseMode() && !GetInput().GetTouchHud().visible) {
            m_matchState = MatchState::Paused;
            return;
        }

        if (m_mpWaitingRespawn) {
            m_mpRespawnCountdown = std::max(0.0f, m_mpRespawnCountdown - fixedDt);
            input.moveVec2 = {0.0f, 0.0f};
            input.fireHeld = false;
            input.firePressed = false;
            input.adsHeld = false;
            input.jumpPressed = false;
            input.sprintHeld = false;
            input.crouchHeld = false;
            input.grenadePressed = false;
            input.meleePressed = false;
            input.reloadPressed = false;
        }

        const float adsSensScale = (1.0f - m_weapons.GetAdsAlpha() * 0.45f) * m_lookSensitivity;
        const glm::vec2 rawLook = input.lookDelta * adsSensScale;

        glm::vec2 finalLook = rawLook;
        if (m_aimAssistEnabled) {
            const auto assist = m_aimAssist.Evaluate(
                m_physics,
                m_camera.GetPosition(),
                m_camera.GetForward(),
                m_camera.GetRight(),
                m_camera.GetUp(),
                rawLook,
                input.autoFireEnabled,
                fixedDt,
                [this](uint32_t entityId) { return m_combat.IsAliveHostile(entityId); });
            m_aimAssistLocked = assist.onTarget;
            finalLook = assist.adjustedLookDelta;
            if (assist.autoFireTriggered) {
                input.fireHeld = true;
                input.firePressed = true;
            }
        } else {
            m_aimAssistLocked = false;
        }

        m_camera.AddLookDelta(finalLook.x, finalLook.y);

        m_player.FixedUpdate(
            m_physics,
            fixedDt,
            input.moveVec2,
            m_camera.GetForwardFlat(),
            m_camera.GetRight(),
            input.jumpPressed,
            input.sprintHeld,
            m_weapons.GetMoveSpeedMultiplier(),
            input.crouchHeld);
        m_combat.SetPlayerInvulnerable(m_player.HasSlideIFrames());

        if (m_player.ConsumeFootstep()) {
            m_audio.Play2D(fps::audio::SoundId::Footstep, m_player.IsCrouching() ? 0.20f : 0.40f, 0.12f);
        }

        m_physics.Step(fixedDt);

        m_camera.SetPosition(m_player.GetInterpolatedEyePosition(1.0f));
        m_camera.SetRecoilOffset(m_weapons.GetRecoilRadians() + m_screenEffects.GetShakeYawPitchRad());
        m_camera.SetRollOffset(m_screenEffects.GetShakeRollRad());
        m_audio.SetListener(m_camera.GetPosition(), m_camera.GetRight());

        // Throwable Grenade (G)
        if (input.grenadePressed) {
            if (m_grenades.ThrowGrenade(m_camera.GetPosition(), m_camera.GetForward())) {
                m_audio.Play2D(fps::audio::SoundId::MeleeSwing, 0.55f, 0.08f);
            }
        }

        // Quick Melee (V)
        m_meleeCooldown = std::max(0.0f, m_meleeCooldown - fixedDt);
        if (input.meleePressed && m_meleeCooldown <= 0.0f) {
            m_meleeCooldown = 0.55f;
            m_audio.Play2D(fps::audio::SoundId::MeleeSwing, 0.70f, 0.08f);
            const auto meleeHit = m_physics.Raycast(m_camera.GetPosition(), m_camera.GetForward(), 2.3f, true);
            if (meleeHit.hit && meleeHit.isHitbox) {
                if (!m_gameplay.ApplyBarrelHit(m_physics, meleeHit.entityId, 65.0f)) {
                    m_combat.ApplyEnemyHit(m_physics, m_eventBus, meleeHit.entityId, meleeHit.zone, 65.0f, meleeHit.point, meleeHit.normal);
                }
                m_hitmarkerTimer = 0.22f;
                m_hitmarkerHeadshot = (meleeHit.zone == fps::physics::HitboxZone::Head);
            }
        }

        // Step active grenades & handle detonations
        fps::shooting::GrenadeExplosion explosions[4];
        const int expCount = m_grenades.FixedUpdate(m_physics, fixedDt, explosions, 4);
        for (int i = 0; i < expCount; ++i) {
            const auto& exp = explosions[i];
            m_audio.PlaySpatial(fps::audio::SoundId::Explosion, exp.position, 1.0f, 0.08f, 45.0f);
            m_vfx.SpawnExplosion(exp.position);
            m_vfx.SpawnImpactDecal(exp.position, {0.0f, 1.0f, 0.0f}, false, false, fps::physics::SurfaceType::Generic);
            const int enemiesHit = m_combat.ApplyRadialExplosion(m_physics, m_eventBus, exp.position, exp.radius, exp.maxDamage);
            m_gameplay.TriggerBarrelsInRadius(exp.position, exp.radius, 0.14f);
            if (enemiesHit > 0 && !exp.isEnemy) {
                m_hitmarkerTimer = 0.25f;
                m_hitmarkerHeadshot = true;
            }
            if (exp.isEnemy) {
                m_combat.ApplyPlayerRadialExplosion(m_physics, m_eventBus, exp.position, exp.radius, exp.maxDamage, m_camera.GetPosition());
            }
            const float distToPlayer = glm::length(m_camera.GetPosition() - exp.position);
            if (distToPlayer < 16.0f) {
                m_screenEffects.AddShake(1.0f - distToPlayer / 16.0f, 0.06f);
            }
        }

        const auto stepOut = m_weapons.FixedUpdate(
            fixedDt,
            input,
            m_physics,
            m_camera.GetPosition(),
            m_camera.GetForward(),
            m_camera.GetRight(),
            m_camera.GetUp(),
            m_player.GetHorizontalSpeed(),
            m_player.IsGrounded());

        if (stepOut.firedShot && m_weapons.HasActiveWeapon()) {
            const auto& active = m_weapons.GetActiveWeapon();
            fps::core::WeaponFiredEvent fe{};
            fe.soundKind = GetSoundKindForWeapon(active.config.id);
            fe.origin = m_camera.GetPosition();
            fe.direction = m_camera.GetForward();
            fe.isPlayer = true;
            fe.isSuppressed = active.config.isSuppressed;
            fe.hasCustomMuzzle = true;
            fe.muzzleViewPos = m_viewmodel.GetMuzzleViewSpacePos(m_weapons);
            fe.muzzleWorldPos = m_viewmodel.GetMuzzleWorldPos(
                m_weapons, m_camera.GetPosition(), m_camera.GetRight(), m_camera.GetUp(), m_camera.GetForward());
            fe.hasCustomShellEject = true;
            fe.shellEjectWorldPos = m_viewmodel.GetShellEjectWorldPos(
                m_weapons, m_camera.GetPosition(), m_camera.GetRight(), m_camera.GetUp(), m_camera.GetForward());
            fe.shellEjectWorldDir = m_viewmodel.GetShellEjectWorldDir(
                m_weapons, m_camera.GetRight(), m_camera.GetUp(), m_camera.GetForward());
            if (stepOut.hitCount > 0 && stepOut.hits[0].valid) {
                fe.hasHitPoint = true;
                fe.hitPoint = stepOut.hits[0].point;
            }
            if (!active.config.audio.fireSound.empty()) {
                fe.customFireSoundPath = active.config.audio.fireSound.c_str();
            }
            m_eventBus.Publish(fe);
            const glm::vec3 suppImpact = fe.hasHitPoint ? fe.hitPoint : (m_camera.GetPosition() + m_camera.GetForward() * 45.0f);
            m_combat.NotifyPlayerShot(m_camera.GetPosition(), suppImpact, active.config.isSuppressed);

            // Replicate shot & remote player hits in Multiplayer
            if (m_netSession.IsActive()) {
                uint8_t hitRemoteId = 0;
                bool hitHs = false;
                float hitDmg = active.config.ballistics.damage;
                for (int hi = 0; hi < stepOut.hitCount; ++hi) {
                    const auto& h = stepOut.hits[hi];
                    if (h.valid && h.hitTarget && h.entityId >= 950000u && h.entityId < 950100u) {
                        hitRemoteId = static_cast<uint8_t>(h.entityId - 950000u);
                        hitHs = (h.zone == fps::physics::HitboxZone::Head);
                        hitDmg = h.finalDamage;
                        break;
                    }
                }
                m_netSession.SubmitLocalFireEvent(
                    fe.origin, fe.direction, fe.hasHitPoint, fe.hitPoint,
                    hitRemoteId, hitHs, hitDmg,
                    static_cast<uint8_t>(std::max(0, m_weapons.GetActiveSlot())));
            }
        }
        if (stepOut.dryFired && m_weapons.HasActiveWeapon()) {
            const auto& au = m_weapons.GetActiveWeapon().config.audio;
            if (!au.dryFireSound.empty()) m_audio.PlayCustom2D(au.dryFireSound, fps::audio::SoundId::DryFire, 0.75f, 0.04f);
            else m_audio.Play2D(fps::audio::SoundId::DryFire, 0.75f, 0.04f);
        }
        if (stepOut.switchedWeapon && m_weapons.HasActiveWeapon()) {
            const auto& au = m_weapons.GetActiveWeapon().config.audio;
            if (!au.equipSound.empty()) m_audio.PlayCustom2D(au.equipSound, fps::audio::SoundId::Equip, 0.72f, 0.04f);
            else m_audio.Play2D(fps::audio::SoundId::Equip, 0.72f, 0.04f);
        }

        if ((stepOut.startedReload || stepOut.finishedReload) && m_weapons.HasActiveWeapon()) {
            const auto& active = m_weapons.GetActiveWeapon();
            const float reloadDur = (active.ammoInMag <= 0) ? active.config.ammo.emptyReloadSec : active.config.ammo.tacticalReloadSec;
            m_eventBus.Publish(fps::core::WeaponReloadedEvent{
                .ammoInMag = active.ammoInMag,
                .magSize = active.config.ammo.magSize,
                .started = stepOut.startedReload,
                .reloadDuration = reloadDur,
                .customStartSoundPath = active.config.audio.reloadStartSound.empty() ? nullptr : active.config.audio.reloadStartSound.c_str(),
                .customMidSoundPath = active.config.audio.reloadMidSound.empty() ? nullptr : active.config.audio.reloadMidSound.c_str(),
                .customEndSoundPath = active.config.audio.reloadEndSound.empty() ? nullptr : active.config.audio.reloadEndSound.c_str()
            });
        }

        for (int i = 0; i < stepOut.hitCount; ++i) {
            const auto& hit = stepOut.hits[i];
            if (!hit.valid) continue;

            if (hit.hitTarget) {
                if (hit.entityId >= 950000u && hit.entityId < 950100u) {
                    // Remote multiplayer player hit — validated by server via SubmitLocalFireEvent
                    m_hitmarkerTimer = 0.18f;
                    m_hitmarkerHeadshot = (hit.zone == fps::physics::HitboxZone::Head);
                } else if (m_gameplay.ApplyBarrelHit(m_physics, hit.entityId, hit.finalDamage)) {
                    m_eventBus.Publish(fps::core::HitConfirmedEvent{
                        .entityId = hit.entityId,
                        .zone = hit.zone,
                        .surfaceType = fps::physics::SurfaceType::Metal,
                        .damage = hit.finalDamage,
                        .hitPoint = hit.point,
                        .hitNormal = hit.normal,
                        .isHitbox = true,
                        .isHeadshot = false,
                        .isKill = false
                    });
                } else {
                    m_combat.ApplyEnemyHit(m_physics, m_eventBus, hit.entityId, hit.zone, hit.finalDamage, hit.point, hit.normal);
                }
                m_hitmarkerTimer = 0.18f;
                m_hitmarkerHeadshot = (hit.zone == fps::physics::HitboxZone::Head);
            } else {
                m_eventBus.Publish(fps::core::HitConfirmedEvent{
                    .entityId = 0,
                    .zone = fps::physics::HitboxZone::None,
                    .surfaceType = hit.surfaceType,
                    .damage = 0.0f,
                    .hitPoint = hit.point,
                    .hitNormal = hit.normal,
                    .isHitbox = false,
                    .isHeadshot = false,
                    .isKill = false
                });
            }
        }

        m_missionElapsedSec += fixedDt;

        // Interactive Pickups, Loot Drops, Explosive Barrels, Triggers, Interaction Points, Action Lists, Level End & Domination Objectives
        const auto gpEv = m_gameplay.FixedUpdate(
            fixedDt,
            m_player.GetInterpolatedPosition(1.0f),
            &m_physics,
            &m_combat.GetAgents(),
            m_camera.GetForward(),
            GetInput().GetState().interactPressed);
        {
            const auto& activeIp = m_gameplay.GetActiveInteraction();
            GetInput().SetTouchInteractAvailable(activeIp.active && !activeIp.prompt.empty());
        }
        {
            fps::scene::AiMoveCommand moveCmds[8];
            const int moveCmdCount = m_gameplay.ConsumeAiMoveCommands(moveCmds, 8);
            for (int mi = 0; mi < moveCmdCount; ++mi) {
                m_combat.CommandMoveAgentsTo(moveCmds[mi].aiEntityId,
                                             moveCmds[mi].filterTeam,
                                             moveCmds[mi].destination,
                                             moveCmds[mi].onlyIfNotEngaged,
                                             &m_navMesh);
            }
            fps::scene::SpawnEnemiesCommand spawnCmds[8];
            const int spawnCmdCount = m_gameplay.ConsumeSpawnEnemiesCommands(spawnCmds, 8);
            for (int si = 0; si < spawnCmdCount; ++si) {
                m_combat.SpawnEnemiesFromEvent(m_physics, spawnCmds[si].spawnEntityId, spawnCmds[si].filterTeam);
            }
            fps::scene::WaveSpawnCommand waveCmds[8];
            const int waveCmdCount = m_gameplay.ConsumeWaveSpawnCommands(waveCmds, 8);
            for (int wi = 0; wi < waveCmdCount; ++wi) {
                m_combat.SpawnWaveEnemyFromPoint(m_physics, waveCmds[wi].spawnPointEntityId, waveCmds[wi].waveManagerEntityId);
            }
            m_gameplay.ApplyDoorUpdates(m_level, m_scene, m_physics);
            std::string radioClip;
            if (m_gameplay.ConsumeRadioAudio(radioClip)) {
                if (!radioClip.empty()) {
                    m_audio.PlayCustom2D(ResolveInAssets(radioClip), fps::audio::SoundId::Pickup, 0.80f, 0.0f);
                } else {
                    m_audio.Play2D(fps::audio::SoundId::Pickup, 0.45f, 0.02f);
                }
            }
            glm::vec3 cpOverridePos{0.0f};
            bool cpUseOverride = false;
            std::string cpLabel;
            if (m_gameplay.ConsumePendingCheckpoint(cpOverridePos, cpUseOverride, cpLabel)) {
                fps::scene::CheckpointSnapshot snap{};
                snap.playerPos = cpUseOverride ? cpOverridePos : m_player.GetInterpolatedPosition(1.0f);
                snap.playerYaw = m_camera.GetYaw();
                snap.playerHealth = m_combat.GetPlayerHealth().health;
                snap.playerArmor = m_combat.GetPlayerHealth().armor;
                snap.label = cpLabel;
                m_gameplay.CommitCheckpoint(snap);
            }
        }
        if (gpEv.interacted) {
            m_audio.Play2D(fps::audio::SoundId::Pickup, 0.72f, 0.04f);
        }
        if (gpEv.pickedUpSupply || gpEv.pickedUpLoot) {
            if (gpEv.ammoRefills > 0) m_weapons.RefillAllAmmo();
            if (gpEv.grenadesAdded > 0) m_grenades.AddGrenades(gpEv.grenadesAdded);
            if (gpEv.healthAdded > 0.0f) m_combat.HealPlayer(gpEv.healthAdded);
            if (gpEv.armorAdded > 0.0f) m_combat.AddPlayerArmor(gpEv.armorAdded);
            m_audio.Play2D(fps::audio::SoundId::Pickup, 0.75f, 0.04f);
            if (gpEv.pickupLabel) {
                m_killFeed.insert(m_killFeed.begin(), {gpEv.pickupLabel, false, 2.8f});
                if (m_killFeed.size() > 4) m_killFeed.resize(4);
            }
        }
        fps::scene::ExplosiveBarrelDetonation barrelExps[4];
        const int bExpCount = m_gameplay.ConsumeBarrelDetonations(barrelExps, 4);
        for (int bi = 0; bi < bExpCount; ++bi) {
            const auto& be = barrelExps[bi];
            m_audio.PlaySpatial(fps::audio::SoundId::Explosion, be.position, 1.0f, 0.08f, 45.0f);
            m_vfx.SpawnExplosion(be.position);
            m_vfx.SpawnImpactDecal(be.position, {0.0f, 1.0f, 0.0f}, false, false, fps::physics::SurfaceType::Generic);
            const int enemiesHit = m_combat.ApplyRadialExplosion(m_physics, m_eventBus, be.position, be.radius, be.maxDamage);
            m_combat.ApplyPlayerRadialExplosion(m_physics, m_eventBus, be.position, be.radius, be.maxDamage * 0.55f, m_camera.GetPosition());
            if (enemiesHit > 0) {
                m_hitmarkerTimer = 0.28f;
                m_hitmarkerHeadshot = true;
            }
            const float dPlayer = glm::length(m_camera.GetPosition() - be.position);
            if (dPlayer < 18.0f) {
                m_screenEffects.AddShake(1.0f - dPlayer / 18.0f, 0.08f);
            }
        }
        if (m_gameMode && gpEv.totalObjectives > 0) {
            m_gameMode->OnObjectivesUpdated(gpEv.blueObjectivesOwned, gpEv.redObjectivesOwned, gpEv.totalObjectives,
                                            gpEv.blueObjectiveFlips, gpEv.redObjectiveFlips);
        }
        if (gpEv.enteredTrigger && gpEv.targetSceneName && m_hasProject && m_project.scenes.size() > 1) {
            const std::string target = gpEv.targetSceneName;
            if (target == "next") {
                SwitchSceneWithFade(m_activeSceneIndex + 1);
            } else {
                for (int si = 0; si < static_cast<int>(m_project.scenes.size()); ++si) {
                    if (m_project.scenes[si].name == target) {
                        SwitchSceneWithFade(si);
                        break;
                    }
                }
            }
        }

        glm::vec3 activeGrenades[8];
        const int activeGrenadeCount = m_grenades.GetActiveGrenadePositions(activeGrenades, 8);
        m_combat.NotifyActiveGrenades(activeGrenades, activeGrenadeCount);
        m_combat.FixedUpdate(m_physics, m_eventBus, fixedDt, m_camera.GetPosition(), &m_navMesh);
        fps::scene::EnemyGrenadeThrow enemyThrows[4];
        const int throwCount = m_combat.ConsumeEnemyGrenadeThrows(enemyThrows, 4);
        for (int ti = 0; ti < throwCount; ++ti) {
            m_grenades.ThrowEnemyGrenade(enemyThrows[ti].origin, enemyThrows[ti].velocity, 2.4f);
        }
        m_combatHudPulse += fixedDt;
        for (auto it = m_killFeed.begin(); it != m_killFeed.end(); ) {
            it->timeRemaining -= fixedDt;
            if (it->timeRemaining <= 0.0f) it = m_killFeed.erase(it);
            else ++it;
        }
        if (m_gameMode) {
            m_gameMode->OnFixedUpdate(fixedDt, m_combat.GetAliveEnemyCount());
            const bool isCampaign = (m_level.gameMode.type == fps::gameplay::GameModeType::Campaign);
            if (isCampaign) {
                m_gameplay.SetLevelEndUnlocked(m_gameMode->GetStatus().objectivesComplete);
            }
            if (gpEv.reachedLevelEnd) {
                if (isCampaign) {
                    m_gameMode->OnLevelEndReached();
                } else if (m_matchState == MatchState::Playing) {
                    MarkSceneCleared(m_activeSceneIndex);
                    m_matchState = MatchState::LevelClear;
                    GetWindow().SetRelativeMouseMode(false);
                }
            }
            const int nextWave = m_gameMode->ConsumeNextWaveRequest();
            if (nextWave > 0) {
                m_combat.StartWave(m_physics, nextWave);
                m_audio.Play2D(fps::audio::SoundId::Pickup, 0.8f, 0.02f);
            }
            if (m_gameMode->GetStatus().matchComplete && m_matchState == MatchState::Playing) {
                if (m_gameMode->GetStatus().playerWon) {
                    MarkSceneCleared(m_activeSceneIndex);
                    m_matchState = MatchState::LevelClear;
                } else {
                    m_matchState = MatchState::PlayerDead;
                }
                GetWindow().SetRelativeMouseMode(false);
            }
        } else if (gpEv.reachedLevelEnd && m_matchState == MatchState::Playing) {
            MarkSceneCleared(m_activeSceneIndex);
            m_matchState = MatchState::LevelClear;
            GetWindow().SetRelativeMouseMode(false);
        }
        if (m_combat.ConsumePlayerRespawnRequest()) {
            if (!IsMultiplayerPvP()) {
                const bool arenaRespawn = (m_level.gameMode.type == fps::gameplay::GameModeType::TeamDeathmatch ||
                                           m_level.gameMode.type == fps::gameplay::GameModeType::FreeForAll);
                if (arenaRespawn) {
                    m_player.Initialize(m_physics, m_scene.FindPlayerSpawn(m_level));
                    m_weapons.ResetAllWeaponsFull();
                    m_grenades.Reset();
                    m_screenEffects.StartFadeIn(0.35f, {0.4f, 0.02f, 0.02f});
                } else {
                    m_matchState = MatchState::PlayerDead;
                    GetWindow().SetRelativeMouseMode(false);
                }
            }
        }

        m_vfx.FixedUpdate(fixedDt);
        m_models.UpdateAnimations(fixedDt, m_level);
        {
            fps::renderer::ViewmodelMotionInput vmMotion{};
            vmMotion.lookDelta = input.lookDelta;
            vmMotion.moveInput = input.moveVec2;
            vmMotion.horizontalSpeed = m_player.GetHorizontalSpeed();
            vmMotion.grounded = m_player.IsGrounded();
            vmMotion.sprinting = input.sprintHeld;
            vmMotion.crouching = m_player.IsCrouching();
            vmMotion.sliding = m_player.IsSliding();
            m_viewmodel.Update(fixedDt, m_weapons, m_models, vmMotion);
        }
        m_hitmarkerTimer = std::max(0.0f, m_hitmarkerTimer - fixedDt);
        m_scene.FixedUpdate(fixedDt);

        // Multiplayer tick: send local state, sync remote player hitboxes, apply replicated shots/damage/respawns
        if (m_netSession.IsActive()) {
            uint8_t netFlags = fps::net::NetFlag_Alive;
            if (m_player.IsCrouching()) netFlags |= fps::net::NetFlag_Crouching;
            if (input.sprintHeld)       netFlags |= fps::net::NetFlag_Sprinting;
            if (m_player.IsSliding())   netFlags |= fps::net::NetFlag_Sliding;
            if (m_weapons.GetAdsAlpha() > 0.35f) netFlags |= fps::net::NetFlag_Ads;
            if (stepOut.firedShot)      netFlags |= fps::net::NetFlag_Firing;
            if (m_weapons.GetState() == fps::shooting::WeaponState::Reloading) netFlags |= fps::net::NetFlag_Reloading;

            m_netSession.SubmitLocalPlayerState(
                m_player.GetInterpolatedPosition(1.0f),
                glm::vec3{0.0f},
                m_camera.GetYaw(),
                m_camera.GetPitch(),
                netFlags,
                static_cast<uint8_t>(std::max(0, m_weapons.GetActiveSlot())));
            m_netSession.FixedUpdate(fixedDt);
            SyncRemotePlayerHitboxes();

            fps::net::NetReplicatedShot repShots[8];
            const int rShotCount = m_netSession.ConsumeReplicatedShots(repShots, 8);
            for (int si = 0; si < rShotCount; ++si) {
                const auto& rs = repShots[si];
                const glm::vec3 endPt = rs.hasHit ? rs.hitPoint : (rs.origin + rs.dir * 80.0f);
                m_vfx.SpawnTracer(rs.origin, endPt);
                m_audio.PlaySpatial(fps::audio::SoundId::ShotRifle, rs.origin, 0.85f, 0.06f, 55.0f);
            }

            fps::net::NetReplicatedDamage repDmgs[8];
            const int rDmgCount = m_netSession.ConsumeReplicatedDamages(repDmgs, 8);
            for (int di = 0; di < rDmgCount; ++di) {
                const auto& rd = repDmgs[di];
                if (rd.victimId == m_netSession.GetLocalPlayerId()) {
                    m_combat.ApplyDamageToPlayer(m_eventBus, rd.damage, rd.sourcePos, m_camera.GetPosition());
                    if (rd.isKill) {
                        m_mpWaitingRespawn = true;
                        m_mpRespawnCountdown = 3.0f;
                    }
                } else if (rd.attackerId == m_netSession.GetLocalPlayerId()) {
                    m_hitmarkerTimer = 0.22f;
                    m_hitmarkerHeadshot = rd.isHeadshot;
                    if (rd.isKill) {
                        ++m_killCount;
                        const auto* vp = m_netSession.FindPlayer(rd.victimId);
                        std::string msg = "ELIMINATED " + (vp ? vp->name : ("PLAYER #" + std::to_string(rd.victimId)));
                        if (rd.isHeadshot) msg += " [HS]";
                        m_killFeed.insert(m_killFeed.begin(), {std::move(msg), rd.isHeadshot, 4.2f});
                        if (m_killFeed.size() > 4) m_killFeed.resize(4);
                    }
                }
            }

            fps::net::NetReplicatedRespawn repResps[8];
            const int rRespCount = m_netSession.ConsumeReplicatedRespawns(repResps, 8);
            if (rRespCount > 0) {
                for (int ri = 0; ri < rRespCount; ++ri) {
                    if (repResps[ri].playerId == m_netSession.GetLocalPlayerId()) {
                        m_mpWaitingRespawn = false;
                        m_mpRespawnCountdown = 0.0f;
                        m_player.Initialize(m_physics, repResps[ri].spawnPos);
                        m_camera.SetYawPitch(repResps[ri].yaw, 0.0f);
                        m_combat.RestorePlayerState(100.0f, 50.0f);
                        m_weapons.ResetAllWeaponsFull();
                        m_grenades.Reset();
                        m_screenEffects.StartFadeIn(0.35f, {0.35f, 0.04f, 0.04f});
                    }
                }
            }

            fps::net::NetTeam winTeam = fps::net::NetTeam::None;
            uint8_t winPlayer = 0;
            if (m_netSession.ConsumeMatchEnd(winTeam, winPlayer)) {
                m_matchState = MatchState::LevelClear;
                GetWindow().SetRelativeMouseMode(false);
            }
        }
    }

    void OnRender(float alpha) override {
        const bool inCutscene = (m_matchState == MatchState::Playing && m_gameplay.IsCutsceneActive());
        if (inCutscene) {
            const auto& cs = m_gameplay.GetActiveCutscene();
            glm::vec3 dir = cs.camLookAt - cs.camPos;
            const float len = glm::length(dir);
            dir = (len > 1e-4f) ? (dir / len) : glm::vec3{0.0f, 0.0f, -1.0f};
            const float csYaw = std::atan2(dir.x, -dir.z);
            const float csPitch = std::asin(std::clamp(dir.y, -0.999f, 0.999f));
            m_camera.SetPosition(cs.camPos);
            m_camera.SetYawPitch(csYaw, csPitch);
            m_camera.SetRecoilOffset({0.0f, 0.0f});
            m_camera.SetRollOffset(0.0f);
            m_camera.SetFov(cs.camFovDeg);
        } else {
            const glm::vec2 recoil = m_weapons.GetRecoilRadians() + m_screenEffects.GetShakeYawPitchRad();

            const glm::vec3 bob = m_viewmodel.GetCameraBobOffset();
            const glm::vec3 eyePos = m_player.GetInterpolatedEyePosition(alpha)
                + m_camera.GetRight() * bob.x
                + glm::vec3{0.0f, bob.y, 0.0f};
            m_camera.SetPosition(eyePos);
            m_camera.SetRecoilOffset(recoil);
            m_camera.SetRollOffset(m_screenEffects.GetShakeRollRad());
            m_camera.SetFov(m_weapons.GetCurrentFov(m_baseFov) + m_screenEffects.GetFovKickDeg());
        }

        m_renderer.BeginFrame();
        if (m_levelLoaded) {
            m_scene.SubmitDraws(m_renderer, m_level, &m_weapons.GetBallistics(), false, 0, &m_materials);
            m_models.SubmitDraws(m_renderer, m_level, false, 0, -1, &m_materials, m_camera.GetPosition(), true, false, &m_scene.GetLightmapTexture(), &m_scene.GetLightmapPages());
            m_gameplay.SubmitDraws(m_renderer);
            m_grenades.SubmitDraws(m_renderer);
            m_combat.SubmitDraws(m_renderer, &m_level.lightProbes);
            if (m_netSession.IsActive()) {
                SubmitRemotePlayerDraws();
            }
            m_vfx.SubmitDraws(m_renderer);
            if (!inCutscene && !m_mpWaitingRespawn && (m_matchState == MatchState::Playing || m_matchState == MatchState::Paused ||
                (m_matchState == MatchState::Loadout && m_loadoutFromPause))) {
                fps::renderer::AmbientCubeProbe vmProbe{};
                if (m_level.lightProbes.IsValid()) {
                    const auto lp = m_level.lightProbes.SampleTrilinear(m_camera.GetPosition());
                    for (int f = 0; f < 6; ++f) vmProbe.faces[f] = lp.faces[f];
                    vmProbe.skyVisibility = lp.skyVisibility;
                    vmProbe.valid = true;
                }
                m_renderer.SetViewmodelProbe(vmProbe);
                m_viewmodel.SubmitDraws(m_renderer, m_weapons, &m_models, &m_materials);
            }
            m_renderer.Flush(m_camera, 60.0f);
        }

        int dw = 1280, dh = 720;
        GetWindow().GetDrawableSize(dw, dh);

        if (inCutscene) {
            const auto& cs = m_gameplay.GetActiveCutscene();
            const float prog = (cs.totalDurationSec > 0.01f) ? (cs.elapsedSec / cs.totalDurationSec) : 1.0f;
            m_uiRenderer.RenderCutsceneOverlay(dw, dh, cs.letterbox, cs.speaker.c_str(), cs.subtitle.c_str(), cs.skippable, prog);
        } else if (m_matchState == MatchState::Playing) {
            fps::renderer::HudParams hud{};
            hud.spreadDegrees = m_weapons.GetCurrentSpreadDegrees();
            hud.adsAlpha = m_weapons.GetAdsAlpha();
            hud.hitmarkerAlpha = std::clamp(m_hitmarkerTimer / 0.18f, 0.0f, 1.0f);
            hud.hitmarkerHeadshot = m_hitmarkerHeadshot;
            hud.playerHealthFrac = m_combat.GetPlayerHealth().GetFraction();
            hud.damageFlashAlpha = m_combat.GetPlayerDamageFlash();
            hud.aimAssistLocked = m_aimAssistLocked;
            if (m_weapons.HasActiveWeapon()) {
                const auto& active = m_weapons.GetActiveWeapon();
                hud.isSniperScope = (active.config.id == "sniper_m24");
                hud.ammoInMag = active.ammoInMag;
                hud.magSize = active.config.ammo.magSize;
                hud.reloading = (m_weapons.GetState() == fps::shooting::WeaponState::Reloading);
                hud.reloadProgress = m_weapons.GetStateProgress();
            }
            m_renderer.RenderHud(hud);

            fps::ui::UIContext uiCtx{};
            uiCtx.playerHealth = m_combat.GetPlayerHealth().health;
            uiCtx.playerMaxHealth = m_combat.GetPlayerHealth().maxHealth;
            uiCtx.playerArmor = m_combat.GetPlayerHealth().armor;
            uiCtx.playerMaxArmor = m_combat.GetPlayerHealth().maxArmor;
            uiCtx.kills = m_killCount;
            uiCtx.killTarget = m_killTarget;
            uiCtx.grenades = m_grenades.GetGrenadeCount();
            uiCtx.showMobileWidgets = GetInput().GetTouchHud().visible;
            uiCtx.realtimeShadowsEnabled = m_renderer.IsShadowsEnabled();
            uiCtx.renderScale = m_renderer.GetRenderScale();
            uiCtx.touchHud = &GetInput().GetTouchHud();
            if (dw != m_lastHudSyncW || dh != m_lastHudSyncH) {
                GetInput().SyncTouchButtonsFromLayout(m_hudLayout, dw, dh);
                m_lastHudSyncW = dw;
                m_lastHudSyncH = dh;
            }
            if (m_weapons.HasActiveWeapon()) {
                const auto& active = m_weapons.GetActiveWeapon();
                uiCtx.ammoInMag = active.ammoInMag;
                uiCtx.magSize = active.config.ammo.magSize;
                uiCtx.reserveAmmo = active.reserveAmmo;
                uiCtx.weaponName = active.config.name.c_str();
                uiCtx.reloading = (m_weapons.GetState() == fps::shooting::WeaponState::Reloading);
                uiCtx.reloadProgress = m_weapons.GetStateProgress();
            }
            m_uiRenderer.Render(m_hudLayout, dw, dh, uiCtx);

            // Directional damage indicator, incoming enemy grenade warning & kill feed
            fps::ui::CombatHudFeedback cfb{};
            auto computeRelAngle = [&](const glm::vec3& worldTarget) -> float {
                const glm::vec3 toSrc = worldTarget - m_camera.GetPosition();
                const glm::vec2 toXZ{toSrc.x, toSrc.z};
                const glm::vec3 camFwd = m_camera.GetForward();
                const glm::vec3 camRight = m_camera.GetRight();
                const glm::vec2 fwdXZ{camFwd.x, camFwd.z};
                const glm::vec2 rightXZ{camRight.x, camRight.z};
                const float f = glm::dot(toXZ, fwdXZ);
                const float r = glm::dot(toXZ, rightXZ);
                return std::atan2(r, f);
            };
            if (m_combat.HasRecentDamageSource()) {
                cfb.damageAlpha = m_combat.GetPlayerDamageFlash();
                cfb.damageAngleRad = computeRelAngle(m_combat.GetLastDamageSourcePos());
            }
            glm::vec3 nearGrenPos{0.0f};
            if (m_grenades.FindNearestEnemyGrenade(m_camera.GetPosition(), 8.5f, nearGrenPos)) {
                cfb.incomingGrenade = true;
                cfb.incomingGrenadeAngleRad = computeRelAngle(nearGrenPos);
                cfb.grenadePulsePhase = m_combatHudPulse;
            }
            if (m_weapons.HasActiveWeapon() && m_weapons.GetActiveWeapon().config.handling.adsFov <= 38.0f) {
                m_uiRenderer.RenderScopeOverlay(dw, dh, m_weapons.GetAdsAlpha());
            }
            const float hpFrac = m_combat.GetPlayerHealth().GetFraction();
            cfb.lowHealthAlpha = (hpFrac < 0.35f) ? std::clamp((0.35f - hpFrac) / 0.35f, 0.0f, 1.0f) : 0.0f;
            cfb.lowHealthPulsePhase = m_combatHudPulse;
            cfb.killFeed = m_killFeed.empty() ? nullptr : m_killFeed.data();
            cfb.killFeedCount = static_cast<int>(m_killFeed.size());
            m_uiRenderer.RenderCombatFeedback(dw, dh, cfb);
            if (m_mpWaitingRespawn) {
                char respMsg[64];
                std::snprintf(respMsg, sizeof(respMsg), "ELIMINATED  //  RESPAWNING IN %.1fS", m_mpRespawnCountdown);
                m_uiRenderer.RenderAlertBanner(dw, dh, respMsg, 1.0f, false);
            }
            if (m_netSession.IsActive()) {
                char mpBanner[96];
                if (m_netSession.GetMatchMode() == fps::net::NetMatchMode::PvP_TDM) {
                    std::snprintf(mpBanner, sizeof(mpBanner), "TDM  |  BLUE %d  -  %d RED  (FIRST TO %u)",
                                  m_netSession.GetBlueScore(), m_netSession.GetRedScore(),
                                  static_cast<unsigned>(m_netSession.GetScoreLimit()));
                } else if (m_netSession.GetMatchMode() == fps::net::NetMatchMode::PvP_FFA) {
                    std::snprintf(mpBanner, sizeof(mpBanner), "FREE FOR ALL  |  KILLS: %d / %u",
                                  m_killCount, static_cast<unsigned>(m_netSession.GetScoreLimit()));
                } else {
                    std::snprintf(mpBanner, sizeof(mpBanner), "CO-OP SQUAD  |  %zu OPERATORS ONLINE",
                                  m_netSession.GetPlayers().size());
                }
                m_uiRenderer.RenderGameModeBanner(dw, dh, mpBanner);
            } else if (m_gameMode) {
                const auto& st = m_gameMode->GetStatus();
                m_uiRenderer.RenderGameModeBanner(dw, dh, st.bannerText.c_str(), st.subBannerText.c_str());
            }
            if (!m_gameplay.GetObjectives().empty()) {
                fps::ui::ObjectiveHudEntry objEntries[6];
                const int oc = std::min(static_cast<int>(m_gameplay.GetObjectives().size()), 6);
                for (int oi = 0; oi < oc; ++oi) {
                    const auto& oz = m_gameplay.GetObjectives()[static_cast<size_t>(oi)];
                    objEntries[oi].label = oz.label.c_str();
                    objEntries[oi].owner = static_cast<uint8_t>(oz.owner);
                    objEntries[oi].progress = oz.progress;
                    objEntries[oi].contested = oz.contested;
                    objEntries[oi].playerInside = oz.playerInside;
                }
                m_uiRenderer.RenderObjectiveHud(dw, dh, objEntries, oc);
            }

            // 3D HUD Waypoints (Extraction, Objectives, and last <= 3 Hostiles)
            {
                fps::ui::WaypointMarker wps[12];
                int wpCount = 0;
                for (const auto& le : m_gameplay.GetLevelEnds()) {
                    if (wpCount >= 12) break;
                    if (!le.unlocked) continue;
                    wps[wpCount].worldPos = le.center + glm::vec3{0.0f, 1.8f, 0.0f};
                    wps[wpCount].label = "EXTRACT";
                    wps[wpCount].kind = 0;
                    wps[wpCount].pulse = true;
                    ++wpCount;
                }
                for (const auto& oz : m_gameplay.GetObjectives()) {
                    if (wpCount >= 12) break;
                    wps[wpCount].worldPos = oz.center + glm::vec3{0.0f, 2.2f, 0.0f};
                    wps[wpCount].label = oz.label.c_str();
                    wps[wpCount].kind = 1;
                    wps[wpCount].pulse = oz.contested;
                    ++wpCount;
                }
                for (const auto& sm : m_gameplay.GetScriptedMarkers()) {
                    if (wpCount >= 12) break;
                    wps[wpCount].worldPos = sm.worldPos + glm::vec3{0.0f, 1.8f, 0.0f};
                    wps[wpCount].label = sm.label.c_str();
                    wps[wpCount].kind = sm.kind;
                    wps[wpCount].pulse = true;
                    ++wpCount;
                }
                const int aliveHostiles = m_combat.GetAliveEnemyCount();
                if (aliveHostiles > 0 && aliveHostiles <= 3) {
                    for (const auto& ag : m_combat.GetAgents()) {
                        if (wpCount >= 12) break;
                        if (ag.health.alive && ag.team == fps::scene::AgentTeam::Hostile) {
                            wps[wpCount].worldPos = ag.position + glm::vec3{0.0f, 2.15f, 0.0f};
                            wps[wpCount].label = "TARGET";
                            wps[wpCount].kind = 2;
                            wps[wpCount].pulse = false;
                            ++wpCount;
                        }
                    }
                }
                if (wpCount > 0) {
                    const glm::mat4 vp = m_camera.GetProjectionMatrix() * m_camera.GetViewMatrix();
                    m_uiRenderer.RenderWaypoints(dw, dh, vp, m_camera.GetPosition(), wps, wpCount, m_combatHudPulse);
                }
            }

            // Scripted Danger / Objective Complete alert banner + Interaction prompt ([E] Name)
            {
                const auto& bn = m_gameplay.GetScriptedBanner();
                if (bn.active && !bn.message.empty()) {
                    const float fadeIn = std::clamp((bn.duration - bn.timer) / 0.2f, 0.0f, 1.0f);
                    const float fadeOut = std::clamp(bn.timer / 0.45f, 0.0f, 1.0f);
                    m_uiRenderer.RenderAlertBanner(dw, dh, bn.message.c_str(), std::min(fadeIn, fadeOut), bn.isCompletion);
                }
                const auto& ip = m_gameplay.GetActiveInteraction();
                if (ip.active && !ip.prompt.empty()) {
                    m_uiRenderer.RenderInteractionPrompt(dw, dh, "E", ip.prompt.c_str(), GetInput().GetTouchHud().visible);
                }
                const auto& rc = m_gameplay.GetRadioComms();
                if (rc.active && !rc.message.empty()) {
                    const float fadeIn = std::clamp((rc.duration - rc.timer) / 0.2f, 0.0f, 1.0f);
                    const float fadeOut = std::clamp(rc.timer / 0.45f, 0.0f, 1.0f);
                    m_uiRenderer.RenderRadioComms(dw, dh, rc.speaker.c_str(), rc.message.c_str(), std::min(fadeIn, fadeOut));
                }
                const auto& ct = m_gameplay.GetCheckpointToast();
                if (ct.active && !ct.label.empty()) {
                    const float fadeIn = std::clamp((ct.duration - ct.timer) / 0.2f, 0.0f, 1.0f);
                    const float fadeOut = std::clamp(ct.timer / 0.5f, 0.0f, 1.0f);
                    m_uiRenderer.RenderCheckpointToast(dw, dh, ct.label.c_str(), std::min(fadeIn, fadeOut));
                }
            }

            // Top-left Mission Objective Tracker & Tactical Radar (hidden when F3 profiler is open)
            if (!GetInput().IsProfilerVisible()) {
                if (!IsMultiplayerPvP()) {
                    fps::ui::MissionTrackerState mt{};
                    char detailBuf[64] = {};
                    const auto& scriptedObj = m_gameplay.GetScriptedObjectiveText();
                    const int aliveHostiles = m_combat.GetAliveEnemyCount();
                    bool extractionUnlocked = false;
                    for (const auto& le : m_gameplay.GetLevelEnds()) {
                        if (le.unlocked) { extractionUnlocked = true; break; }
                    }
                    if (scriptedObj.active && !scriptedObj.title.empty()) {
                        mt.objectiveTitle = scriptedObj.title.c_str();
                        mt.objectiveDetail = scriptedObj.detail.c_str();
                        mt.isExtractionReady = scriptedObj.completed;
                    } else if (extractionUnlocked && m_gameplay.HasLevelEndPoint() && aliveHostiles == 0) {
                        mt.objectiveTitle = "OBJECTIVE: REACH EXTRACTION";
                        std::snprintf(detailBuf, sizeof(detailBuf), "PROCEED TO GREEN WAYPOINT");
                        mt.isExtractionReady = true;
                        mt.objectiveDetail = detailBuf;
                    } else if (!m_gameplay.GetObjectives().empty()) {
                        mt.objectiveTitle = "OBJECTIVE: CAPTURE ZONES";
                        std::snprintf(detailBuf, sizeof(detailBuf), "HOSTILES ACTIVE: %d", aliveHostiles);
                        mt.objectiveDetail = detailBuf;
                    } else {
                        mt.objectiveTitle = "OBJECTIVE: ELIMINATE HOSTILES";
                        std::snprintf(detailBuf, sizeof(detailBuf), "REMAINING: %d  |  KILLS: %d", aliveHostiles, m_killCount);
                        mt.objectiveDetail = detailBuf;
                    }
                    m_uiRenderer.RenderMissionTracker(dw, dh, mt);
                }

                fps::ui::RadarBlip blips[48];
                int blipCount = 0;
                if (IsMultiplayerPvP()) {
                    const auto* localP = m_netSession.FindPlayer(m_netSession.GetLocalPlayerId());
                    const fps::net::NetTeam myTeam = localP ? localP->team : fps::net::NetTeam::None;
                    for (const auto& rp : m_netSession.GetPlayers()) {
                        if (blipCount >= 48) break;
                        if (rp.playerId == m_netSession.GetLocalPlayerId() || !rp.alive) continue;
                        const bool isTeammate = (m_netSession.GetMatchMode() == fps::net::NetMatchMode::PvP_TDM &&
                                                 myTeam != fps::net::NetTeam::None && rp.team == myTeam);
                        const glm::vec3 rpos = m_netSession.GetInterpolatedPlayerPos(rp);
                        blips[blipCount].worldX = rpos.x;
                        blips[blipCount].worldZ = rpos.z;
                        blips[blipCount].kind = isTeammate ? 1 : 0;
                        blips[blipCount].pulsing = (rp.flags & fps::net::NetFlag_Firing) != 0;
                        ++blipCount;
                    }
                } else {
                    for (const auto& ag : m_combat.GetAgents()) {
                        if (blipCount >= 48) break;
                        if (!ag.health.alive) continue;
                        blips[blipCount].worldX = ag.position.x;
                        blips[blipCount].worldZ = ag.position.z;
                        blips[blipCount].kind = (ag.team == fps::scene::AgentTeam::Friendly) ? 1 : 0;
                        blips[blipCount].pulsing = (ag.state == fps::scene::AiState::Engage || ag.state == fps::scene::AiState::PeekAndShoot);
                        ++blipCount;
                    }
                    for (const auto& le : m_gameplay.GetLevelEnds()) {
                        if (blipCount >= 48) break;
                        if (!le.unlocked) continue;
                        blips[blipCount].worldX = le.center.x;
                        blips[blipCount].worldZ = le.center.z;
                        blips[blipCount].kind = 2;
                        blips[blipCount].pulsing = true;
                        ++blipCount;
                    }
                    for (const auto& oz : m_gameplay.GetObjectives()) {
                        if (blipCount >= 48) break;
                        blips[blipCount].worldX = oz.center.x;
                        blips[blipCount].worldZ = oz.center.z;
                        blips[blipCount].kind = 3;
                        blips[blipCount].pulsing = oz.contested;
                        ++blipCount;
                    }
                    for (const auto& sm : m_gameplay.GetScriptedMarkers()) {
                        if (blipCount >= 48) break;
                        blips[blipCount].worldX = sm.worldPos.x;
                        blips[blipCount].worldZ = sm.worldPos.z;
                        blips[blipCount].kind = (sm.kind == 0) ? 2 : ((sm.kind == 2) ? 0 : 3);
                        blips[blipCount].pulsing = true;
                        ++blipCount;
                    }
                }
                const glm::vec3 camPos = m_camera.GetPosition();
                m_uiRenderer.RenderRadar(dw, dh, camPos.x, camPos.z, m_camera.GetYaw(), blips, blipCount, 45.0f, m_combatHudPulse);
                m_uiRenderer.RenderCompassBar(dw, dh, camPos.x, camPos.z, m_camera.GetYaw(), blips, blipCount);
            }
        } else if (m_matchState == MatchState::MainMenu) {
            fps::ui::UIContext menuCtx{};
            menuCtx.showCombatHud = false;
            menuCtx.showMobileWidgets = false;
            menuCtx.playerMaxArmor = 0.0f;
            m_uiRenderer.Render(m_mainMenuLayout, dw, dh, menuCtx);
        } else if (m_matchState == MatchState::LevelSelect) {
            fps::ui::LevelSelectEntry entries[6];
            int count = 0;
            if (HasCampaignMissions()) {
                count = std::min(static_cast<int>(m_campaignData.missions.size()), 6);
                for (int i = 0; i < count; ++i) {
                    const auto& m = m_campaignData.missions[static_cast<size_t>(i)];
                    entries[i].name = m.name.c_str();
                    const auto* rec = m_campaignProgress.FindMission(m.id);
                    entries[i].cleared = (rec && rec->cleared) || (i < static_cast<int>(m_clearedScenes.size()) && m_clearedScenes[static_cast<size_t>(i)]);
                    entries[i].bestStars = rec ? rec->bestStars : 0;
                    entries[i].bestTimeSec = rec ? rec->bestTimeSec : 0.0f;
                }
            } else if (m_hasProject && !m_project.scenes.empty()) {
                count = std::min(static_cast<int>(m_project.scenes.size()), 6);
                for (int i = 0; i < count; ++i) {
                    const std::string& sName = m_project.scenes[static_cast<size_t>(i)].name;
                    entries[i].name = sName.c_str();
                    const auto* rec = m_campaignProgress.FindMission(sName);
                    entries[i].cleared = (rec && rec->cleared) || (i < static_cast<int>(m_clearedScenes.size()) && m_clearedScenes[static_cast<size_t>(i)]);
                    entries[i].bestStars = rec ? rec->bestStars : 0;
                    entries[i].bestTimeSec = rec ? rec->bestTimeSec : 0.0f;
                }
            } else {
                count = 1;
                const std::string mKey = m_level.name.empty() ? "Mission 01" : m_level.name;
                entries[0].name = m_level.name.empty() ? "Mission 01" : m_level.name.c_str();
                const auto* rec = m_campaignProgress.FindMission(mKey);
                entries[0].cleared = (rec && rec->cleared) || (!m_clearedScenes.empty() && m_clearedScenes[0]);
                entries[0].bestStars = rec ? rec->bestStars : 0;
                entries[0].bestTimeSec = rec ? rec->bestTimeSec : 0.0f;
            }
            m_uiRenderer.RenderLevelSelectMenu(dw, dh, entries, count, m_pendingSceneIndex);
        } else if (m_matchState == MatchState::MultiplayerLobby) {
            fps::ui::MultiplayerMenuState ms{};
            ms.inSession = m_netSession.IsActive();
            ms.isHost = m_netSession.IsServer();
            ms.editingDirectAddress = m_mpEditingAddress;
            ms.statusText = m_netSession.GetStatusText().c_str();
            ms.modeName = fps::net::GetNetMatchModeName(m_netSession.GetMatchMode());
            ms.sceneName = m_netSession.GetSceneName().c_str();
            ms.directIp = m_mpDirectIp.c_str();

            const auto& lanSrvs = m_netSession.GetDiscoveredServers();
            fps::ui::MultiplayerLanEntry lanEntries[4];
            const int lanCnt = std::min<int>(static_cast<int>(lanSrvs.size()), 4);
            for (int i = 0; i < lanCnt; ++i) {
                lanEntries[i].hostName = lanSrvs[static_cast<size_t>(i)].hostName.c_str();
                lanEntries[i].ip = lanSrvs[static_cast<size_t>(i)].ip.c_str();
                lanEntries[i].sceneName = lanSrvs[static_cast<size_t>(i)].sceneName.c_str();
                lanEntries[i].modeName = fps::net::GetNetMatchModeName(lanSrvs[static_cast<size_t>(i)].matchMode);
                lanEntries[i].playerCount = lanSrvs[static_cast<size_t>(i)].playerCount;
                lanEntries[i].maxPlayers = lanSrvs[static_cast<size_t>(i)].maxPlayers;
            }
            ms.lanServers = lanCnt > 0 ? lanEntries : nullptr;
            ms.lanServerCount = lanCnt;

            const auto& players = m_netSession.GetPlayers();
            fps::ui::MultiplayerRosterEntry rEntries[fps::net::kMaxNetPlayers];
            const int rCnt = std::min<int>(static_cast<int>(players.size()), fps::net::kMaxNetPlayers);
            for (int i = 0; i < rCnt; ++i) {
                const auto& p = players[static_cast<size_t>(i)];
                rEntries[i].name = p.name.c_str();
                rEntries[i].teamLabel = (p.team == fps::net::NetTeam::Blue) ? "BLUE"
                    : ((p.team == fps::net::NetTeam::Red) ? "RED" : "FFA");
                rEntries[i].ready = p.ready;
                rEntries[i].isHost = p.isHost;
                rEntries[i].pingMs = p.pingMs;
            }
            ms.roster = rCnt > 0 ? rEntries : nullptr;
            ms.rosterCount = rCnt;
            m_uiRenderer.RenderMultiplayerMenu(dw, dh, ms);
        } else if (m_matchState == MatchState::Paused) {
            fps::ui::SettingsMenuState sm{};
            sm.sensitivity = m_lookSensitivity;
            sm.baseFov = m_baseFov;
            sm.masterVolume = m_masterVolume;
            sm.shadowsEnabled = m_renderer.IsShadowsEnabled();
            sm.renderScale = m_renderScale;
            sm.aimAssistEnabled = m_aimAssistEnabled;
            sm.difficultyIndex = static_cast<uint8_t>(m_difficulty);
            m_uiRenderer.RenderSettingsMenu(dw, dh, sm);
        } else if (m_matchState == MatchState::Loadout) {
            m_uiRenderer.RenderLoadoutMenu(dw, dh, BuildLoadoutMenuState());
        } else if (m_matchState == MatchState::LevelClear || m_matchState == MatchState::PlayerDead) {
            const int totalEntries = HasCampaignMissions()
                ? static_cast<int>(m_campaignData.missions.size())
                : ((m_hasProject && !m_project.scenes.empty()) ? static_cast<int>(m_project.scenes.size()) : 1);
            const int curEntryIdx = HasCampaignMissions() ? m_activeMissionIndex : m_activeSceneIndex;
            fps::ui::EndScreenState es{};
            es.isVictory = (m_matchState == MatchState::LevelClear);
            es.hasCheckpoint = m_gameplay.HasCheckpoint();
            if (HasCampaignMissions() && m_activeMissionIndex >= 0 && m_activeMissionIndex < totalEntries) {
                es.levelName = m_campaignData.missions[static_cast<size_t>(m_activeMissionIndex)].name.c_str();
            } else {
                es.levelName = (m_hasProject && m_activeSceneIndex >= 0 && m_activeSceneIndex < totalEntries)
                    ? m_project.scenes[static_cast<size_t>(m_activeSceneIndex)].name.c_str()
                    : m_level.name.c_str();
            }
            es.kills = m_killCount;
            es.headshots = m_headshotCount;
            es.elapsedSec = m_missionElapsedSec;
            es.hasNextLevel = (curEntryIdx >= 0 && curEntryIdx + 1 < totalEntries);
            if (es.isVictory) {
                es.earnedStars = m_lastMissionResult.earnedStars;
                es.starSpeed = m_lastMissionResult.starSpeed;
                es.starMarksman = m_lastMissionResult.starMarksman;
                es.unlockBanner = m_lastMissionResult.newlyUnlockedLabel.empty()
                    ? nullptr : m_lastMissionResult.newlyUnlockedLabel.c_str();
            }
            m_uiRenderer.RenderEndScreen(dw, dh, es);
        }

        if (GetInput().IsProfilerVisible()) {
            const auto& rs = m_renderer.GetLastFrameStats();
            fps::ui::ProfilerOverlayStats ps{};
            ps.fps = GetCurrentFps();
            ps.frameMs = GetFrameTimeMs();
            ps.submittedWorld = rs.submittedWorld;
            ps.culledWorld = rs.culledWorld;
            ps.shadowDrawCalls = rs.shadowDrawCalls;
            ps.worldDrawCalls = rs.worldDrawCalls;
            ps.viewmodelDrawCalls = rs.viewmodelDrawCalls;
            ps.vfxActive = m_vfx.GetTotalActiveCount();
            ps.vfxCapacity = m_vfx.GetTotalCapacity();
            ps.projActive = m_weapons.GetBallistics().GetProjectiles().GetActiveCount();
            ps.projCapacity = m_weapons.GetBallistics().GetProjectiles().GetCapacity();
            ps.grenadesActive = m_grenades.GetActivePoolCount();
            ps.grenadesCapacity = m_grenades.GetPoolCapacity();
            ps.audioVoicesActive = m_audio.GetActiveVoiceCount();
            ps.audioVoicesMax = fps::audio::AudioSystem::GetMaxVoices();
            ps.shadowsEnabled = m_renderer.IsShadowsEnabled();
            ps.renderScale = m_renderer.GetRenderScale();
            ps.sceneName = (m_levelLoaded && !m_level.name.empty())
                ? m_level.name.c_str()
                : ((m_matchState == MatchState::MainMenu) ? "MAIN MENU" : "NONE");
            m_uiRenderer.RenderProfilerOverlay(dw, dh, ps);
        }

        m_uiRenderer.RenderScreenFade(dw, dh, m_screenEffects.GetFadeOverlayColor());
    }

    void OnResize(int width, int height) override {
        if (width <= 0 || height <= 0) {
            return;
        }
        m_renderer.SetViewport(width, height);
        GetInput().SyncTouchButtonsFromLayout(m_hudLayout, width, height);
        m_lastHudSyncW = width;
        m_lastHudSyncH = height;
        m_camera.SetPerspective(m_weapons.GetCurrentFov(m_baseFov),
                                static_cast<float>(width) / static_cast<float>(height),
                                0.08f,
                                250.0f);
    }

    void OnShutdown() override {
        ClearRemotePlayerHitboxes();
        m_netSession.Disconnect();
        fps::net::NetTransport::ShutdownGlobal();
        m_remoteBodyMesh.Destroy();
        m_remoteHeadMesh.Destroy();
        m_remoteTex.Destroy();
        m_audio.Shutdown();
        m_eventBus.Clear();
        m_weapons.ClearWeapons();
        m_grenades.DestroyResources();
        m_gameplay.DestroyResources();
        m_combat.DestroyResources();
        m_navMesh.Destroy();
        m_models.Clear();
        m_materials.Clear();
        m_vfx.Destroy();
        m_player.Shutdown();
        m_scene.DestroyResources();
        m_physics.Shutdown();
        m_viewmodel.Destroy();
        m_uiRenderer.Shutdown();
        m_renderer.Shutdown();
    }

private:
    std::string m_binaryArchiveArg;
    MatchState m_matchState = MatchState::MainMenu;

    fps::core::EventBus m_eventBus;
    fps::core::ScreenEffects m_screenEffects;
    fps::audio::AudioSystem m_audio;
    fps::scene::ProjectData m_project;
    std::string m_assetsDir;
    bool m_hasProject = false;
    int m_activeSceneIndex = 0;
    fps::renderer::ForwardRenderer m_renderer;
    fps::ui::UIRenderer m_uiRenderer;
    fps::ui::UILayout m_hudLayout;
    fps::ui::UILayout m_mainMenuLayout;
    bool m_levelLoaded = false;
    fps::renderer::Viewmodel m_viewmodel;
    fps::renderer::VfxSystem m_vfx;
    fps::renderer::Camera m_camera;
    fps::physics::PhysicsWorld m_physics;
    fps::physics::CharacterController m_player;
    fps::scene::LevelData m_level;
    fps::scene::LevelScene m_scene;
    fps::renderer::MaterialManager m_materials;
    fps::scene::ModelManager m_models;
    fps::nav::NavMesh m_navMesh;
    fps::scene::CombatSystem m_combat;
    fps::scene::GameplaySystem m_gameplay;
    fps::shooting::WeaponStateMachine m_weapons;
    fps::shooting::GrenadeSystem m_grenades;
    fps::platform::AimAssist m_aimAssist;

    float m_hitmarkerTimer = 0.0f;
    float m_meleeCooldown = 0.0f;
    bool m_hitmarkerHeadshot = false;
    bool m_aimAssistLocked = false;
    float m_combatHudPulse = 0.0f;
    std::vector<fps::ui::KillFeedEntry> m_killFeed;
    std::unique_ptr<fps::gameplay::IGameMode> m_gameMode;
    std::vector<fps::shooting::WeaponAttachment> m_attachmentCatalog;
    fps::shooting::WeaponLoadout m_weaponLoadout;
    int m_loadoutWeaponIdx = 0;
    int m_pendingSceneIndex = 0;
    bool m_loadoutFromPause = false;
    int m_headshotCount = 0;
    float m_missionElapsedSec = 0.0f;
    std::vector<bool> m_clearedScenes;

    void MarkSceneCleared(int idx) {
        const int recordIdx = HasCampaignMissions() ? m_activeMissionIndex : idx;
        if (recordIdx < 0) return;
        if (m_clearedScenes.size() <= static_cast<size_t>(recordIdx)) {
            m_clearedScenes.resize(static_cast<size_t>(recordIdx) + 1, false);
        }
        m_clearedScenes[static_cast<size_t>(recordIdx)] = true;

        std::string missionKey = m_level.name.empty() ? "Mission 01" : m_level.name;
        if (HasCampaignMissions() && m_activeMissionIndex >= 0 &&
            m_activeMissionIndex < static_cast<int>(m_campaignData.missions.size())) {
            missionKey = m_campaignData.missions[static_cast<size_t>(m_activeMissionIndex)].id;
        } else if (m_hasProject && idx >= 0 && idx < static_cast<int>(m_project.scenes.size())) {
            missionKey = m_project.scenes[static_cast<size_t>(idx)].name;
        }
        m_lastMissionResult = m_campaignProgress.RecordMissionClear(
            missionKey,
            m_killCount,
            m_headshotCount,
            m_missionElapsedSec,
            m_combat.GetPlayerHealth().GetFraction());
        m_campaignProgress.SaveToJson("campaign_progress.json");
    }

    void EnsureLoadoutWeaponsAvailable() {
        if (!m_level.weapons.empty()) return;
        // Load weapons from disk so pre-mission Loadout works before the first scene is loaded
        const std::string wDir = m_assetsDir.empty() ? "Assets/Weapons" : (m_assetsDir + "/Weapons");
        const char* defaults[] = {"pistol_m9.json", "rifle_m4.json", "sniper_m24.json", "ak47.json"};
        for (const char* f : defaults) {
            fps::shooting::WeaponConfig cfg{};
            if (fps::shooting::LoadWeaponConfigFromFile(ResolveAssetPath("Assets/Weapons/" + std::string(f)), cfg)) {
                m_level.weapons.push_back(std::move(cfg));
            }
        }
        if (m_level.weapons.empty()) {
            m_level.weapons = fps::scene::CreateDefaultGrayboxLevel().weapons;
        }
    }

    fps::shooting::LoadoutWeaponEntry& GetOrCreateLoadoutEntry(const std::string& weaponId) {
        for (auto& le : m_weaponLoadout.weapons) {
            if (le.weaponId == weaponId) return le;
        }
        m_weaponLoadout.weapons.push_back({weaponId, {}});
        return m_weaponLoadout.weapons.back();
    }

    void RebuildWeaponsFromLoadout(bool clearOnly = false) {
        const int prevSlot = m_weapons.HasActiveWeapon() ? m_weapons.GetActiveSlot() : 0;
        m_weapons.ClearWeapons();
        for (const auto& w : m_level.weapons) {
            fps::shooting::WeaponConfig eff = w;
            for (const auto& le : m_weaponLoadout.weapons) {
                if (le.weaponId == w.id && !le.attachmentIds.empty()) {
                    eff = fps::shooting::ApplyAttachmentsToWeapon(w, m_attachmentCatalog, le.attachmentIds);
                    break;
                }
            }
            m_weapons.AddWeapon(eff);
        }
        if (!clearOnly && !m_level.weapons.empty()) {
            const int slot = std::clamp(prevSlot, 0, static_cast<int>(m_level.weapons.size()) - 1);
            m_weapons.EquipSlot(slot, true);
        }
    }

    void CycleLoadoutSlot(fps::shooting::AttachmentSlot slot) {
        if (m_level.weapons.empty()) return;
        const int wi = std::clamp(m_loadoutWeaponIdx, 0, static_cast<int>(m_level.weapons.size()) - 1);
        const std::string& wId = m_level.weapons[static_cast<size_t>(wi)].id;
        auto& entry = GetOrCreateLoadoutEntry(wId);

        std::vector<std::string> candidates;
        candidates.push_back(""); // NONE
        for (const auto& att : m_attachmentCatalog) {
            if (att.slot == slot && m_campaignProgress.IsAttachmentUnlocked(att.id)) {
                candidates.push_back(att.id);
            }
        }

        // Find currently equipped attachment in this slot
        std::string curId;
        for (const auto& id : entry.attachmentIds) {
            for (const auto& att : m_attachmentCatalog) {
                if (att.id == id && att.slot == slot) {
                    curId = id;
                    break;
                }
            }
        }

        size_t curIdx = 0;
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (candidates[i] == curId) { curIdx = i; break; }
        }
        const std::string nextId = candidates[(curIdx + 1) % candidates.size()];

        // Remove any previous attachment in this slot
        entry.attachmentIds.erase(
            std::remove_if(entry.attachmentIds.begin(), entry.attachmentIds.end(), [&](const std::string& id) {
                for (const auto& att : m_attachmentCatalog) {
                    if (att.id == id && att.slot == slot) return true;
                }
                return false;
            }),
            entry.attachmentIds.end());
        if (!nextId.empty()) {
            entry.attachmentIds.push_back(nextId);
        }

        RebuildWeaponsFromLoadout(false);
        fps::shooting::SaveWeaponLoadoutJson("runtime_loadout.json", m_weaponLoadout);
        m_audio.Play2D(fps::audio::SoundId::Equip, 0.55f, 0.03f);
    }

    fps::ui::LoadoutMenuState BuildLoadoutMenuState() const {
        fps::ui::LoadoutMenuState st{};
        if (m_level.weapons.empty()) return st;
        const int wi = std::clamp(m_loadoutWeaponIdx, 0, static_cast<int>(m_level.weapons.size()) - 1);
        const auto& baseW = m_level.weapons[static_cast<size_t>(wi)];
        std::vector<std::string> eqIds;
        for (const auto& le : m_weaponLoadout.weapons) {
            if (le.weaponId == baseW.id) { eqIds = le.attachmentIds; break; }
        }
        const auto eff = fps::shooting::ApplyAttachmentsToWeapon(baseW, m_attachmentCatalog, eqIds);
        st.weaponName = baseW.name.c_str();
        st.damage = eff.ballistics.damage;
        st.magSize = eff.ammo.magSize;
        st.recoilPitch = eff.recoil.pitchKick;
        st.adsFov = eff.handling.adsFov;

        auto findSlotName = [&](fps::shooting::AttachmentSlot slot) -> const char* {
            for (const auto& id : eqIds) {
                for (const auto& att : m_attachmentCatalog) {
                    if (att.id == id && att.slot == slot) return att.name.c_str();
                }
            }
            return "NONE";
        };
        st.opticName  = findSlotName(fps::shooting::AttachmentSlot::Optic);
        st.muzzleName = findSlotName(fps::shooting::AttachmentSlot::Muzzle);
        st.gripName   = findSlotName(fps::shooting::AttachmentSlot::Grip);
        st.magName    = findSlotName(fps::shooting::AttachmentSlot::Magazine);
        st.weaponLocked = !m_campaignProgress.IsWeaponUnlocked(baseW.id);
        st.requiredStars = m_campaignProgress.GetWeaponUnlockStars(baseW.id);
        st.playerStars = m_campaignProgress.GetTotalStars();
        return st;
    }
    void LoadRuntimeSettings() {
        std::ifstream is("runtime_settings.json");
        if (!is.is_open()) return;
        std::string line;
        auto parseFloatVal = [](const std::string& l, float fallback) -> float {
            const size_t colon = l.find(':');
            if (colon == std::string::npos) return fallback;
            try { return std::stof(l.substr(colon + 1)); } catch (...) { return fallback; }
        };
        while (std::getline(is, line)) {
            if (line.find("realtime_shadows") != std::string::npos) {
                if (line.find("false") != std::string::npos || line.find("0") != std::string::npos) {
                    m_hasUserShadowOverride = true;
                    m_userShadowsEnabled = false;
                } else if (line.find("true") != std::string::npos || line.find("1") != std::string::npos) {
                    m_hasUserShadowOverride = true;
                    m_userShadowsEnabled = true;
                }
            } else if (line.find("render_scale") != std::string::npos) {
                m_renderScale = std::clamp(parseFloatVal(line, m_renderScale), 0.50f, 1.0f);
            } else if (line.find("sensitivity") != std::string::npos) {
                m_lookSensitivity = std::clamp(parseFloatVal(line, m_lookSensitivity), 0.3f, 2.5f);
            } else if (line.find("base_fov") != std::string::npos) {
                m_baseFov = std::clamp(parseFloatVal(line, m_baseFov), 60.0f, 105.0f);
            } else if (line.find("master_volume") != std::string::npos) {
                m_masterVolume = std::clamp(parseFloatVal(line, m_masterVolume), 0.0f, 1.0f);
            } else if (line.find("aim_assist") != std::string::npos) {
                m_aimAssistEnabled = !(line.find("false") != std::string::npos || line.find("0") != std::string::npos);
            } else if (line.find("difficulty") != std::string::npos) {
                const int dIdx = std::clamp(static_cast<int>(parseFloatVal(line, 1.0f) + 0.5f), 0, 2);
                m_difficulty = static_cast<fps::scene::DifficultyPreset>(dIdx);
            }
        }
    }

    void SaveRuntimeSettings() const {
        std::ofstream os("runtime_settings.json", std::ios::trunc);
        if (!os.is_open()) return;
        os << "{\n"
           << "  \"realtime_shadows\": " << (m_userShadowsEnabled ? "true" : "false") << ",\n"
           << "  \"render_scale\": " << m_renderScale << ",\n"
           << "  \"sensitivity\": " << m_lookSensitivity << ",\n"
           << "  \"base_fov\": " << m_baseFov << ",\n"
           << "  \"master_volume\": " << m_masterVolume << ",\n"
           << "  \"aim_assist\": " << (m_aimAssistEnabled ? "true" : "false") << ",\n"
           << "  \"difficulty\": " << static_cast<int>(m_difficulty) << "\n"
           << "}\n";
    }

    bool m_hasUserShadowOverride = false;
    bool m_userShadowsEnabled = true;
    float m_lookSensitivity = 1.0f;
    float m_baseFov = 75.0f;
    float m_masterVolume = 1.0f;
    bool m_aimAssistEnabled = true;
    fps::scene::DifficultyPreset m_difficulty = fps::scene::DifficultyPreset::Regular;
#if defined(__ANDROID__)
    float m_renderScale = 1.0f;
#else
    float m_renderScale = 1.0f;
#endif
    int m_lastHudSyncW = 0;
    int m_lastHudSyncH = 0;
    int m_killCount = 0;
    int m_killTarget = 6;
    fps::gameplay::CampaignDataManager m_campaignData;
    fps::gameplay::LevelMissionRestoreState m_missionRestoreState;
    std::string m_loadedSceneName;
    int m_activeMissionIndex = -1;
    fps::gameplay::CampaignProgress m_campaignProgress;
    fps::gameplay::MissionCompletionResult m_lastMissionResult{};

    // Multiplayer session, remote player hitboxes & rendering
    fps::net::NetSession m_netSession;
    std::string m_mpDirectIp = "127.0.0.1:27015";
    bool m_mpEditingAddress = false;
    int m_mpSceneIdx = 0;
    bool m_mpWaitingRespawn = false;
    float m_mpRespawnCountdown = 0.0f;

    static void ParseHostPort(const std::string& addr, std::string& outHost, uint16_t& outPort) {
        outHost = addr;
        outPort = fps::net::kDefaultServerPort;
        const size_t colon = addr.rfind(':');
        if (colon != std::string::npos && colon + 1 < addr.size()) {
            outHost = addr.substr(0, colon);
            try {
                const int p = std::stoi(addr.substr(colon + 1));
                if (p > 0 && p <= 65535) outPort = static_cast<uint16_t>(p);
            } catch (...) {}
        }
        if (outHost.empty()) outHost = "127.0.0.1";
    }

    void LoadLastServerAddress() {
        std::ifstream is("last_server.txt");
        if (!is.is_open()) return;
        std::string line;
        if (std::getline(is, line) && !line.empty()) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
                line.pop_back();
            }
            if (!line.empty()) m_mpDirectIp = line;
        }
    }

    void SaveLastServerAddress() const {
        std::ofstream os("last_server.txt", std::ios::trunc);
        if (os.is_open()) os << m_mpDirectIp << "\n";
    }
    fps::renderer::Mesh m_remoteBodyMesh;
    fps::renderer::Mesh m_remoteHeadMesh;
    fps::renderer::Texture m_remoteTex;
    struct RemotePlayerHitboxes {
        uint8_t playerId = 0;
        uint32_t torsoBodyId = 0;
        uint32_t headBodyId = 0;
    };
    std::vector<RemotePlayerHitboxes> m_remoteHitboxes;

    void ClearRemotePlayerHitboxes() {
        for (const auto& rh : m_remoteHitboxes) {
            if (rh.torsoBodyId != 0) m_physics.SetBodyEnabled(rh.torsoBodyId, false);
            if (rh.headBodyId != 0) m_physics.SetBodyEnabled(rh.headBodyId, false);
        }
        m_remoteHitboxes.clear();
    }

    void SyncRemotePlayerHitboxes() {
        const auto& players = m_netSession.GetPlayers();
        // Disable stale hitboxes for players who left
        for (auto it = m_remoteHitboxes.begin(); it != m_remoteHitboxes.end(); ) {
            const auto* p = m_netSession.FindPlayer(it->playerId);
            if (!p || p->playerId == m_netSession.GetLocalPlayerId()) {
                if (it->torsoBodyId != 0) m_physics.SetBodyEnabled(it->torsoBodyId, false);
                if (it->headBodyId != 0) m_physics.SetBodyEnabled(it->headBodyId, false);
                it = m_remoteHitboxes.erase(it);
            } else {
                ++it;
            }
        }
        // Create/update hitboxes for active remote players
        for (const auto& p : players) {
            if (p.playerId == m_netSession.GetLocalPlayerId()) continue;
            RemotePlayerHitboxes* entry = nullptr;
            for (auto& rh : m_remoteHitboxes) {
                if (rh.playerId == p.playerId) { entry = &rh; break; }
            }
            const glm::vec3 pos = m_netSession.GetInterpolatedPlayerPos(p);
            const bool crouched = (p.flags & fps::net::NetFlag_Crouching) != 0;
            const glm::vec3 torsoPos = pos + glm::vec3{0.0f, crouched ? 0.55f : 0.90f, 0.0f};
            const glm::vec3 headPos  = pos + glm::vec3{0.0f, crouched ? 1.10f : 1.62f, 0.0f};
            if (!entry) {
                RemotePlayerHitboxes nh{};
                nh.playerId = p.playerId;
                const uint32_t entId = 950000u + static_cast<uint32_t>(p.playerId);
                nh.torsoBodyId = m_physics.CreateHitboxBox(torsoPos, {0.52f, 1.05f, 0.36f}, entId, fps::physics::HitboxZone::Torso);
                nh.headBodyId  = m_physics.CreateHitboxBox(headPos,  {0.32f, 0.32f, 0.32f}, entId, fps::physics::HitboxZone::Head);
                m_remoteHitboxes.push_back(nh);
            } else {
                if (entry->torsoBodyId != 0) {
                    m_physics.SetBodyEnabled(entry->torsoBodyId, p.alive);
                    if (p.alive) m_physics.MoveBodyPosition(entry->torsoBodyId, torsoPos);
                }
                if (entry->headBodyId != 0) {
                    m_physics.SetBodyEnabled(entry->headBodyId, p.alive);
                    if (p.alive) m_physics.MoveBodyPosition(entry->headBodyId, headPos);
                }
            }
        }
    }

    void SubmitRemotePlayerDraws() {
        for (const auto& p : m_netSession.GetPlayers()) {
            if (p.playerId == m_netSession.GetLocalPlayerId() || !p.alive) continue;
            const glm::vec3 pos = m_netSession.GetInterpolatedPlayerPos(p);
            const bool crouched = (p.flags & fps::net::NetFlag_Crouching) != 0;
            const glm::vec4 teamCol = (p.team == fps::net::NetTeam::Red)
                ? glm::vec4{0.92f, 0.26f, 0.24f, 1.0f}
                : ((p.team == fps::net::NetTeam::Blue)
                    ? glm::vec4{0.24f, 0.64f, 0.98f, 1.0f}
                    : glm::vec4{0.94f, 0.72f, 0.22f, 1.0f});

            glm::mat4 bodyM = glm::translate(glm::mat4(1.0f), pos + glm::vec3{0.0f, crouched ? 0.52f : 0.85f, 0.0f});
            bodyM = glm::rotate(bodyM, -p.yaw, glm::vec3{0.0f, 1.0f, 0.0f});
            if (crouched) bodyM = glm::scale(bodyM, {1.0f, 0.70f, 1.0f});
            m_renderer.Submit({.mesh = &m_remoteBodyMesh, .texture = &m_remoteTex, .model = bodyM, .tint = teamCol});

            glm::mat4 headM = glm::translate(glm::mat4(1.0f), pos + glm::vec3{0.0f, crouched ? 1.08f : 1.60f, 0.0f});
            headM = glm::rotate(headM, -p.yaw, glm::vec3{0.0f, 1.0f, 0.0f});
            m_renderer.Submit({.mesh = &m_remoteHeadMesh, .texture = &m_remoteTex, .model = headM, .tint = {0.92f, 0.84f, 0.76f, 1.0f}});
        }
    }
};

#if defined(_WIN32)
namespace {

std::string g_runtimeCrashLogPath = "runtime_crash.log";

LONG WINAPI RuntimeCrashFilter(EXCEPTION_POINTERS* ep) {
    std::ostringstream oss;
    if (ep && ep->ExceptionRecord) {
        const DWORD code = ep->ExceptionRecord->ExceptionCode;
        oss << "Exception: 0x" << std::hex << code << std::dec << "\n";
        oss << "Fault Address: 0x" << std::hex << reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress) << std::dec << "\n";
        if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
            const char* op = (ep->ExceptionRecord->ExceptionInformation[0] == 0) ? "reading" : "writing";
            oss << "Access Violation " << op << " address: 0x"
                << std::hex << ep->ExceptionRecord->ExceptionInformation[1] << std::dec << "\n";
        }
    }
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(proc, nullptr, TRUE);
    void* frames[48] = {};
    const USHORT captured = CaptureStackBackTrace(2, 48, frames, nullptr);
    char symBuf[sizeof(SYMBOL_INFO) + 256] = {};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
    oss << "\nStack Trace (" << captured << " frames):\n";
    for (USHORT i = 0; i < captured; ++i) {
        const DWORD64 addr = reinterpret_cast<DWORD64>(frames[i]);
        DWORD64 disp64 = 0;
        DWORD disp32 = 0;
        oss << "  [" << i << "] ";
        if (SymFromAddr(proc, addr, &disp64, sym)) {
            oss << sym->Name;
            if (SymGetLineFromAddr64(proc, addr, &disp32, &line)) {
                oss << " (" << line.FileName << ":" << line.LineNumber << ")";
            }
        } else {
            oss << "0x" << std::hex << addr << std::dec;
        }
        oss << "\n";
    }
    SymCleanup(proc);

    const std::string details = oss.str();
    fps::core::LogRaw("=== GAMERUNTIME CRASH ===");
    fps::core::LogRaw(details);
    fps::core::FlushLogFile();
    std::ofstream ofs(g_runtimeCrashLogPath, std::ios::out | std::ios::trunc);
    if (ofs.is_open()) {
        ofs << "GameRuntime Crashed\n\n" << details << "\nFull session log: " << fps::core::GetLogFilePath() << "\n";
        ofs.flush();
    }
    MessageBoxA(nullptr, (details + "\nSaved to: " + g_runtimeCrashLogPath).c_str(), "GameRuntime Crashed", MB_OK | MB_ICONERROR | MB_TOPMOST);
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace
#endif

int main(int argc, char* argv[]) {
    namespace fs = std::filesystem;
    std::string logDir = ".";
    if (const char* base = SDL_GetBasePath()) {
        logDir = base;
    }
    const std::string logPath = (fs::path(logDir) / "runtime.log").generic_string();
    fps::core::InitLogFile(logPath);
#if defined(_WIN32)
    g_runtimeCrashLogPath = (fs::path(logDir) / "runtime_crash.log").generic_string();
    SetUnhandledExceptionFilter(RuntimeCrashFilter);
#endif

    std::string archivePath;
    if (argc > 1 && argv[1] != nullptr) {
        archivePath = argv[1];
    }
    GameRuntimeApp app(std::move(archivePath));
    const int rc = app.Run();
    fps::core::ShutdownLogFile();
    return rc;
}
