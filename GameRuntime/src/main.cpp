#include "Audio/AudioSystem.h"
#include "Core/Application.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Core/Log.h"
#include "Core/ScreenEffects.h"
#include "Navigation/NavMesh.h"
#include "Physics/CharacterController.h"
#include "Physics/PhysicsWorld.h"
#include "Platform/AimAssist.h"
#include "Renderer/Camera.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/MaterialManager.h"
#include "Renderer/VfxSystem.h"
#include "Renderer/Viewmodel.h"
#include "Scene/CombatSystem.h"
#include "Scene/GameplaySystem.h"
#include "Scene/LevelData.h"
#include "Scene/LevelScene.h"
#include "Scene/ModelManager.h"
#include "Scene/ProjectData.h"
#include "Shooting/GrenadeSystem.h"
#include "Shooting/WeaponConfig.h"
#include "Shooting/WeaponStateMachine.h"
#include "UI/UILayout.h"
#include "UI/UIRenderer.h"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_main.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

namespace {

enum class MatchState {
    MainMenu,
    Playing,
    Paused,
    Victory
};

std::string ResolveAssetPath(const std::string& relativePath) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(relativePath, ec)) {
        return relativePath;
    }
    if (const char* basePath = SDL_GetBasePath()) {
        const fs::path exeRel = fs::path(basePath) / relativePath;
        if (fs::exists(exeRel, ec)) {
            return exeRel.string();
        }
        const fs::path repoRel = fs::path(basePath) / ".." / ".." / ".." / relativePath;
        if (fs::exists(repoRel, ec)) {
            return repoRel.string();
        }
    }
    const fs::path up1 = fs::path("..") / relativePath;
    if (fs::exists(up1, ec)) {
        return up1.string();
    }
    const fs::path up3 = fs::path("..") / ".." / ".." / relativePath;
    if (fs::exists(up3, ec)) {
        return up3.string();
    }
    return relativePath;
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
              .fixedHz = 120.0,
              .vsync = true
          })
        , m_binaryArchiveArg(std::move(binaryArchiveArg)) {}

protected:
    bool OnInit() override {
        if (!m_renderer.Initialize() || !m_uiRenderer.Initialize()) {
            FPS_LOG_ERROR("Renderer / UIRenderer initialization failed");
            return false;
        }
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

        m_audio.Initialize();
        m_audio.BindEvents(m_eventBus);
        m_vfx.BindEvents(m_eventBus);
        m_eventBus.Subscribe<fps::core::EntityKilledEvent>([this](const fps::core::EntityKilledEvent& e) {
            if (!e.isPlayer) {
                ++m_killCount;
                if (m_killCount >= m_killTarget && m_matchState == MatchState::Playing) {
                    m_matchState = MatchState::Victory;
                    GetWindow().SetRelativeMouseMode(false);
                    FPS_LOG_INFO("[MATCH] Victory! Reached %d kills.", m_killCount);
                }
            }
        });

        m_eventBus.Subscribe<fps::core::EntityDamagedEvent>([this](const fps::core::EntityDamagedEvent& e) {
            if (e.isPlayer) m_screenEffects.AddShake(0.32f, 0.03f);
        });

        // Load project manifest if present to enable ordered multi-scene switching
        const std::string projPath = ResolveAssetPath("project.fpsproj.json");
        if (fps::scene::LoadProjectJson(projPath, m_project) && !m_project.scenes.empty()) {
            m_hasProject = true;
            m_activeSceneIndex = m_project.startSceneIndex;
            m_models.SetAssetsRoot(m_project.assetsDir);
            m_materials.SetAssetsRoot(m_project.assetsDir);
            m_uiRenderer.SetAssetsRoot(m_project.assetsDir);
        } else {
            const std::string assetsDir = ResolveAssetPath("Assets");
            m_models.SetAssetsRoot(assetsDir);
            m_materials.SetAssetsRoot(assetsDir);
            m_uiRenderer.SetAssetsRoot(assetsDir);
        }

        LoadSceneAtIndex(m_activeSceneIndex, false);
        m_matchState = MatchState::MainMenu;
        m_screenEffects.StartFadeIn(0.55f);
        GetWindow().SetRelativeMouseMode(false);

        int w = 0;
        int h = 0;
        GetWindow().GetDrawableSize(w, h);
        OnResize(w, h);

        FPS_LOG_INFO("Controls: Enter=Deploy/Restart, WASD=Move, Ctrl/C=Crouch/Slide, Space=Jump/Mantle, G=Grenade, V=Melee, R=Reload, 1/2/3=Weapons, F1=TouchHUD, F2=AutoFire, F3=Profiler.");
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
            const std::string weaponsDir = ResolveAssetPath("Assets/Weapons");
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
                const char* defaults[] = {"Assets/Weapons/pistol_m9.json", "Assets/Weapons/rifle_m4.json", "Assets/Weapons/sniper_m24.json"};
                for (const char* relPath : defaults) files.push_back(ResolveAssetPath(relPath));
            }
            for (const auto& f : files) {
                fps::shooting::WeaponConfig cfg;
                if (fps::shooting::LoadWeaponConfigFromFile(f, cfg)) m_level.weapons.push_back(std::move(cfg));
            }
        };

        if (fps::scene::LoadBinaryArchive(archivePath, m_level)) {
            m_scene.ApplyPackedTextures(m_level);
            for (const auto& [matPath, matAsset] : m_level.materials) {
                m_materials.RegisterFromAsset(matPath, matAsset);
            }
            FPS_LOG_INFO("Loaded packed binary level '%s' (%zu entities)", m_level.name.c_str(), m_level.entities.size());
        } else if (!jsonPath.empty() && fps::scene::LoadLevelJson(jsonPath, m_level)) {
            loadWeaponsFromDir();
            FPS_LOG_INFO("Loaded scene JSON '%s' (%zu entities)", m_level.name.c_str(), m_level.entities.size());
        } else {
            m_level = fps::scene::CreateDefaultGrayboxLevel();
            loadWeaponsFromDir();
        }

        if (m_level.hasPackedHudLayout) {
            m_hudLayout = m_level.hudLayout;
        } else if (!fps::ui::LoadUILayoutJson(ResolveAssetPath("Assets/UI/hud.ui.json"), m_hudLayout)) {
            m_hudLayout = fps::ui::CreateDefaultHudLayout();
        }

        m_physics.Shutdown();
        m_physics.Initialize();
        m_scene.BuildPhysicsFromLevel(m_physics, m_level, false, &m_models);
        if (!m_level.packedNavMesh.empty()) {
            m_navMesh.LoadFromBinary(m_level.packedNavMesh);
        } else {
            m_navMesh.BuildFromLevel(m_level);
        }

        RestartMatch(enterPlaying);
        if (enterPlaying) {
            m_screenEffects.StartFadeIn(0.45f);
        }
    }

    void SwitchSceneWithFade(int targetIndex) {
        if (m_screenEffects.IsFading()) return;
        m_screenEffects.StartFadeOut(0.40f, {0.0f, 0.0f, 0.0f}, [this, targetIndex]() {
            LoadSceneAtIndex(targetIndex, true);
        });
    }

    void RestartMatch(bool enterPlaying) {
        m_killCount = 0;
        m_hitmarkerTimer = 0.0f;
        m_vfx.Reset();
        m_grenades.Reset();
        m_gameplay.BuildFromLevel(m_level);
        m_combat.SpawnFromLevel(m_physics, m_level);
        m_player.Initialize(m_physics, m_scene.FindPlayerSpawn(m_level));

        m_weapons.ClearWeapons();
        for (const auto& w : m_level.weapons) {
            m_weapons.AddWeapon(w);
        }
        if (!m_weapons.EquipSlot(1, true)) {
            m_weapons.EquipSlot(0, true);
        }

        m_camera.SetYawPitch(0.0f, 0.0f);
        m_camera.SetPosition(m_player.GetInterpolatedEyePosition(1.0f));
        if (enterPlaying) {
            m_matchState = MatchState::Playing;
            m_screenEffects.StartFadeIn(0.40f);
            GetWindow().SetRelativeMouseMode(true);
        }
    }

    void OnFixedUpdate(float fixedDt) override {
        fps::platform::InputState input = GetInput().GetState();
        m_screenEffects.FixedUpdate(fixedDt);

        // Match menu state transitions
        if (m_matchState == MatchState::MainMenu) {
            if (input.menuConfirmPressed) {
                RestartMatch(true);
            }
            m_models.UpdateAnimations(fixedDt, m_level);
            return;
        }
        if (m_matchState == MatchState::Victory) {
            if (input.menuConfirmPressed) {
                RestartMatch(true);
            }
            return;
        }
        if (m_matchState == MatchState::Paused) {
            if (GetWindow().IsRelativeMouseMode() || input.menuConfirmPressed) {
                m_matchState = MatchState::Playing;
                GetWindow().SetRelativeMouseMode(true);
            }
            return;
        }

        // Entering pause if user pressed Esc and freed cursor
        if (!GetWindow().IsRelativeMouseMode() && !GetInput().GetTouchHud().visible) {
            m_matchState = MatchState::Paused;
            return;
        }

        const float adsSensScale = 1.0f - m_weapons.GetAdsAlpha() * 0.45f;
        const glm::vec2 rawLook = input.lookDelta * adsSensScale;

        const auto assist = m_aimAssist.Evaluate(
            m_physics,
            m_camera.GetPosition(),
            m_camera.GetForward(),
            m_camera.GetRight(),
            m_camera.GetUp(),
            rawLook,
            input.autoFireEnabled,
            fixedDt);
        m_aimAssistLocked = assist.onTarget;

        if (assist.autoFireTriggered) {
            input.fireHeld = true;
            input.firePressed = true;
        }

        m_camera.AddLookDelta(assist.adjustedLookDelta.x, assist.adjustedLookDelta.y);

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

        if (m_player.ConsumeFootstep()) {
            m_audio.Play2D(fps::audio::SoundId::Footstep, m_player.IsCrouching() ? 0.20f : 0.40f, 0.12f);
        }

        m_physics.Step(fixedDt);

        m_camera.SetPosition(m_player.GetInterpolatedEyePosition(1.0f));
        m_camera.SetRecoilOffset(m_weapons.GetRecoilRadians());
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
                m_combat.ApplyEnemyHit(m_physics, m_eventBus, meleeHit.entityId, meleeHit.zone, 65.0f, meleeHit.point, meleeHit.normal);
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
            m_vfx.SpawnMuzzleFlash(exp.position + glm::vec3{0.0f, 0.2f, 0.0f}, false);
            m_vfx.SpawnImpactDecal(exp.position, {0.0f, 1.0f, 0.0f}, false, false);
            const int enemiesHit = m_combat.ApplyRadialExplosion(m_physics, m_eventBus, exp.position, exp.radius, exp.maxDamage);
            if (enemiesHit > 0) {
                m_hitmarkerTimer = 0.25f;
                m_hitmarkerHeadshot = true;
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
            if (stepOut.hitCount > 0 && stepOut.hits[0].valid) {
                fe.hasHitPoint = true;
                fe.hitPoint = stepOut.hits[0].point;
            }
            m_eventBus.Publish(fe);
        }

        if ((stepOut.startedReload || stepOut.finishedReload) && m_weapons.HasActiveWeapon()) {
            const auto& active = m_weapons.GetActiveWeapon();
            m_eventBus.Publish(fps::core::WeaponReloadedEvent{
                .ammoInMag = active.ammoInMag,
                .magSize = active.config.ammo.magSize,
                .started = stepOut.startedReload
            });
        }

        for (int i = 0; i < stepOut.hitCount; ++i) {
            const auto& hit = stepOut.hits[i];
            if (!hit.valid) continue;

            if (hit.hitTarget) {
                m_combat.ApplyEnemyHit(m_physics, m_eventBus, hit.entityId, hit.zone, hit.finalDamage, hit.point, hit.normal);
                m_hitmarkerTimer = 0.18f;
                m_hitmarkerHeadshot = (hit.zone == fps::physics::HitboxZone::Head);
            } else {
                m_eventBus.Publish(fps::core::HitConfirmedEvent{
                    .entityId = 0,
                    .zone = fps::physics::HitboxZone::None,
                    .damage = 0.0f,
                    .hitPoint = hit.point,
                    .hitNormal = hit.normal,
                    .isHitbox = false,
                    .isHeadshot = false,
                    .isKill = false
                });
            }
        }

        // Interactive Pickups & Trigger Volumes (including scene-switch triggers!)
        const auto gpEv = m_gameplay.FixedUpdate(fixedDt, m_player.GetInterpolatedPosition(1.0f));
        if (gpEv.pickedUpSupply) {
            m_weapons.RefillAllAmmo();
            m_grenades.AddGrenades(1);
            m_combat.HealPlayer(35.0f);
            m_audio.Play2D(fps::audio::SoundId::Pickup, 0.75f, 0.04f);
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

        m_combat.FixedUpdate(m_physics, m_eventBus, fixedDt, m_camera.GetPosition(), &m_navMesh);
        if (m_combat.ConsumePlayerRespawnRequest()) {
            m_player.Initialize(m_physics, m_scene.FindPlayerSpawn(m_level));
            m_screenEffects.StartFadeIn(0.35f, {0.4f, 0.02f, 0.02f});
        }

        m_vfx.FixedUpdate(fixedDt);
        m_models.UpdateAnimations(fixedDt, m_level);
        m_viewmodel.Update(fixedDt, m_weapons, m_models);
        m_hitmarkerTimer = std::max(0.0f, m_hitmarkerTimer - fixedDt);
        m_scene.FixedUpdate(fixedDt);
    }

    void OnRender(float alpha) override {
        const glm::vec2 recoil = m_weapons.GetRecoilRadians() + m_screenEffects.GetShakeYawPitchRad();

        m_camera.SetPosition(m_player.GetInterpolatedEyePosition(alpha));
        m_camera.SetRecoilOffset(recoil);
        m_camera.SetFov(m_weapons.GetCurrentFov(75.0f));

        m_renderer.BeginFrame();
        m_scene.SubmitDraws(m_renderer, m_level, &m_weapons.GetBallistics(), false, 0, &m_materials);
        m_models.SubmitDraws(m_renderer, m_level, false, 0, -1, &m_materials, m_camera.GetPosition(), true, false);
        m_gameplay.SubmitDraws(m_renderer);
        m_grenades.SubmitDraws(m_renderer);
        m_combat.SubmitDraws(m_renderer);
        m_vfx.SubmitDraws(m_renderer);
        if (m_matchState == MatchState::Playing || m_matchState == MatchState::Paused) {
            m_viewmodel.SubmitDraws(m_renderer, m_weapons, &m_models, &m_materials);
        }
        m_renderer.Flush(m_camera, 60.0f);

        int dw = 1280, dh = 720;
        GetWindow().GetDrawableSize(dw, dh);

        if (m_matchState == MatchState::Playing) {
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
            uiCtx.kills = m_killCount;
            uiCtx.killTarget = m_killTarget;
            uiCtx.grenades = m_grenades.GetGrenadeCount();
            uiCtx.showMobileWidgets = GetInput().GetTouchHud().visible;
            uiCtx.touchHud = &GetInput().GetTouchHud();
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
        } else if (m_matchState == MatchState::MainMenu) {
            m_uiRenderer.RenderOverlayScreen(dw, dh, "FPS ENGINE", "SKIRMISH - ELIMINATE 6 TARGETS", "PRESS ENTER TO DEPLOY");
        } else if (m_matchState == MatchState::Paused) {
            m_uiRenderer.RenderOverlayScreen(dw, dh, "PAUSED", "G:GRENADE  V:MELEE  CTRL:SLIDE", "PRESS ESC OR ENTER TO RESUME");
        } else if (m_matchState == MatchState::Victory) {
            m_uiRenderer.RenderOverlayScreen(dw, dh, "MISSION COMPLETE", "ALL TARGETS ELIMINATED", "PRESS ENTER TO PLAY AGAIN");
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
        m_camera.SetPerspective(m_weapons.GetCurrentFov(75.0f),
                                static_cast<float>(width) / static_cast<float>(height),
                                0.08f,
                                250.0f);
    }

    void OnShutdown() override {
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
    bool m_hasProject = false;
    int m_activeSceneIndex = 0;
    fps::renderer::ForwardRenderer m_renderer;
    fps::ui::UIRenderer m_uiRenderer;
    fps::ui::UILayout m_hudLayout;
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
    int m_killCount = 0;
    int m_killTarget = 6;
};

int main(int argc, char* argv[]) {
    std::string archivePath;
    if (argc > 1 && argv[1] != nullptr) {
        archivePath = argv[1];
    }
    GameRuntimeApp app(std::move(archivePath));
    return app.Run();
}
