#pragma once

#include "Platform/InputState.h"
#include "Renderer/Shader.h"
#include "Renderer/Texture.h"
#include "UI/UILayout.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace fps::ui {

struct UIContext {
    float playerHealth = 100.0f;
    float playerMaxHealth = 100.0f;
    float playerArmor = 50.0f;
    float playerMaxArmor = 100.0f;
    int ammoInMag = 30;
    int magSize = 30;
    int reserveAmmo = 120;
    int grenades = 3;
    bool reloading = false;
    float reloadProgress = 0.0f;
    const char* weaponName = "M4 CARBINE";
    int kills = 0;
    int killTarget = 6;

    bool showCombatHud = true;
    bool showMobileWidgets = false;
    bool realtimeShadowsEnabled = true;
    float renderScale = 1.0f;
    const platform::TouchHudState* touchHud = nullptr;
};

struct KillFeedEntry {
    std::string text;
    bool isHeadshot = false;
    float timeRemaining = 4.0f;
};

struct CombatHudFeedback {
    float damageAlpha = 0.0f;            // [0..1]
    float damageAngleRad = 0.0f;         // 0 = ahead, +pi/2 = right, -pi/2 = left, pi = behind
    float lowHealthAlpha = 0.0f;         // [0..1] pulsing crimson edge vignette when HP < 35%
    float lowHealthPulsePhase = 0.0f;
    bool incomingGrenade = false;
    float incomingGrenadeAngleRad = 0.0f;
    float grenadePulsePhase = 0.0f;
    const KillFeedEntry* killFeed = nullptr;
    int killFeedCount = 0;
};

struct SettingsMenuState {
    float sensitivity = 1.0f;    // [0.3 .. 2.5]
    float baseFov = 75.0f;       // [60 .. 105]
    float masterVolume = 1.0f;   // [0.0 .. 1.0]
    bool shadowsEnabled = true;
    float renderScale = 1.0f;    // 1.0 / 0.8 / 0.65
    bool aimAssistEnabled = true;
    uint8_t difficultyIndex = 1; // 0 = RECRUIT, 1 = REGULAR, 2 = VETERAN
};

enum class SettingsMenuAction : uint8_t {
    None = 0,
    SensDec,
    SensInc,
    FovDec,
    FovInc,
    VolDec,
    VolInc,
    ToggleShadows,
    CycleRenderScale,
    ToggleAimAssist,
    CycleDifficulty,
    Resume,
    OpenLoadout,
    Restart,
    QuitToMenu
};

struct ObjectiveHudEntry {
    const char* label = "A";
    uint8_t owner = 0;       // 0 = Neutral, 1 = Blue, 2 = Red
    float progress = 0.0f;   // [-1..+1]
    bool contested = false;
    bool playerInside = false;
};

struct LoadoutMenuState {
    const char* weaponName = "AK-47";
    const char* opticName = "NONE";
    const char* muzzleName = "NONE";
    const char* gripName = "NONE";
    const char* magName = "NONE";
    float damage = 28.0f;
    int magSize = 30;
    float recoilPitch = 1.0f;
    float adsFov = 55.0f;
    bool weaponLocked = false;
    int requiredStars = 0;
    int playerStars = 0;
};

enum class LoadoutMenuAction : uint8_t {
    None = 0,
    PrevWeapon,
    NextWeapon,
    CycleOptic,
    CycleMuzzle,
    CycleGrip,
    CycleMagazine,
    Back,
    Deploy
};

struct LevelSelectEntry {
    const char* name = "Level";
    bool cleared = false;
    int bestStars = 0;
    float bestTimeSec = 0.0f;
};

struct LevelSelectHitResult {
    int selectedIndex = -1;
    bool backPressed = false;
};

struct MultiplayerLanEntry {
    const char* hostName = "Host";
    const char* ip = "127.0.0.1";
    const char* sceneName = "CityBlocks";
    const char* modeName = "PVP: TDM";
    int playerCount = 1;
    int maxPlayers = 8;
};

struct MultiplayerRosterEntry {
    const char* name = "Player";
    const char* teamLabel = "BLUE";
    bool ready = false;
    bool isHost = false;
    int pingMs = 0;
};

struct MultiplayerMenuState {
    bool inSession = false;
    bool isHost = false;
    bool editingDirectAddress = false;
    const char* statusText = "OFFLINE";
    const char* modeName = "PVP: TEAM DEATHMATCH";
    const char* sceneName = "CityBlocks";
    const char* directIp = "127.0.0.1:27015";
    const MultiplayerLanEntry* lanServers = nullptr;
    int lanServerCount = 0;
    const MultiplayerRosterEntry* roster = nullptr;
    int rosterCount = 0;
};

enum class MultiplayerMenuAction : uint8_t {
    None = 0,
    Back,
    HostLan,
    EditDirectAddress,
    JoinDirect,
    CycleMode,
    CycleScene,
    ToggleReady,
    SwitchTeam,
    StartMatch,
    Disconnect,
    JoinLan0,
    JoinLan1,
    JoinLan2,
    JoinLan3
};

struct EndScreenState {
    bool isVictory = true;
    bool hasCheckpoint = false;
    const char* levelName = "Mission";
    int kills = 0;
    int headshots = 0;
    float elapsedSec = 0.0f;
    bool hasNextLevel = false;
    int earnedStars = 0;
    bool starSpeed = false;
    bool starMarksman = false;
    const char* unlockBanner = nullptr;
};

struct WaypointMarker {
    glm::vec3 worldPos{0.0f};
    const char* label = "OBJ";
    uint8_t kind = 0; // 0 = Extraction (Green), 1 = Objective (Amber/Cyan), 2 = Target (Red)
    bool pulse = false;
};

struct MissionTrackerState {
    const char* objectiveTitle = "ELIMINATE HOSTILES";
    const char* objectiveDetail = "";
    bool isExtractionReady = false;
};

struct RadarBlip {
    float worldX = 0.0f;
    float worldZ = 0.0f;
    uint8_t kind = 0; // 0 = Hostile (Red), 1 = Friendly (Blue), 2 = Extraction (Green), 3 = Objective (Cyan)
    bool pulsing = false;
};

enum class EndScreenAction : uint8_t {
    None = 0,
    Primary,     // Next Level (Clear) or Retry (Death)
    Secondary,   // Replay (Clear) or Loadout (Death)
    LevelSelect,
    MainMenu
};

struct ProfilerOverlayStats {
    float fps = 0.0f;
    float frameMs = 0.0f;
    uint32_t submittedWorld = 0;
    uint32_t culledWorld = 0;
    uint32_t shadowDrawCalls = 0;
    uint32_t worldDrawCalls = 0;
    uint32_t viewmodelDrawCalls = 0;
    size_t vfxActive = 0;
    size_t vfxCapacity = 0;
    size_t projActive = 0;
    size_t projCapacity = 0;
    size_t grenadesActive = 0;
    size_t grenadesCapacity = 0;
    size_t audioVoicesActive = 0;
    size_t audioVoicesMax = 24;
    bool shadowsEnabled = true;
    float renderScale = 1.0f;
    const char* sceneName = nullptr;
};

class UIRenderer {
public:
    bool Initialize();
    void Shutdown();

    void Render(const UILayout& layout, int viewportW, int viewportH, const UIContext& ctx) const;
    void SetActiveHudLayout(const UILayout* layout) const { m_activeHudLayout = layout; }
    void RenderOverlayScreen(int viewportW, int viewportH, const char* title, const char* subtitle, const char* prompt) const;
    void RenderLoadingScreen(int viewportW, int viewportH, const char* title, const char* statusText, float progress, const char* assetName = nullptr) const;
    void RenderProfilerOverlay(int viewportW, int viewportH, const ProfilerOverlayStats& stats) const;
    void RenderCombatFeedback(int viewportW, int viewportH, const CombatHudFeedback& fb) const;
    void RenderGameModeBanner(int viewportW, int viewportH, const char* bannerText, const char* subBannerText = nullptr) const;
    void RenderAlertBanner(int viewportW, int viewportH, const char* text, float alpha = 1.0f, bool isCompletion = false) const;
    void RenderRadioComms(int viewportW, int viewportH, const char* speaker, const char* message, float alpha = 1.0f) const;
    void RenderCheckpointToast(int viewportW, int viewportH, const char* label, float alpha = 1.0f) const;
    void RenderCutsceneOverlay(int viewportW, int viewportH, bool letterbox, const char* speaker,
                               const char* subtitle, bool skippable, float progressFrac) const;
    void RenderInteractionPrompt(int viewportW, int viewportH, const char* keyLabel, const char* promptText, bool isMobile = false) const;
    void RenderObjectiveHud(int viewportW, int viewportH, const ObjectiveHudEntry* entries, int count) const;
    void RenderWaypoints(int viewportW, int viewportH, const glm::mat4& viewProj, const glm::vec3& cameraPos,
                         const WaypointMarker* markers, int count, float animTimeSec = 0.0f) const;
    void RenderMissionTracker(int viewportW, int viewportH, const MissionTrackerState& state) const;
    void RenderRadar(int viewportW, int viewportH, float playerX, float playerZ, float playerYawRad,
                     const RadarBlip* blips, int count, float rangeMeters = 45.0f, float animTimeSec = 0.0f) const;
    void RenderCompassBar(int viewportW, int viewportH, float playerX, float playerZ, float playerYawRad,
                          const RadarBlip* blips, int count) const;
    void RenderScopeOverlay(int viewportW, int viewportH, float adsAlpha) const;
    void RenderSettingsMenu(int viewportW, int viewportH, const SettingsMenuState& state) const;
    static SettingsMenuAction HitTestSettingsMenu(int viewportW, int viewportH, float clickX, float clickY);
    void RenderLoadoutMenu(int viewportW, int viewportH, const LoadoutMenuState& state) const;
    static LoadoutMenuAction HitTestLoadoutMenu(int viewportW, int viewportH, float clickX, float clickY);
    void RenderLevelSelectMenu(int viewportW, int viewportH, const LevelSelectEntry* levels, int count, int selectedIdx) const;
    static LevelSelectHitResult HitTestLevelSelectMenu(int viewportW, int viewportH, int count, float clickX, float clickY);
    void RenderMultiplayerMenu(int viewportW, int viewportH, const MultiplayerMenuState& state) const;
    static MultiplayerMenuAction HitTestMultiplayerMenu(int viewportW, int viewportH, bool inSession, bool isHost, int lanCount, float clickX, float clickY);
    void RenderEndScreen(int viewportW, int viewportH, const EndScreenState& state) const;
    static EndScreenAction HitTestEndScreen(int viewportW, int viewportH, float clickX, float clickY);
    void RenderScreenFade(int viewportW, int viewportH, const glm::vec4& fadeColor) const;

    void SetAssetsRoot(const std::string& assetsRoot);
    const renderer::Texture* GetOrLoadTexture(const std::string& path) const;

private:
    void BuildBitmapFontAtlas();
    void DrawPixelRect(float x, float y, float w, float h, float screenW, float screenH, const glm::vec4& color) const;
    void DrawTexturedRect(float x, float y, float w, float h, float screenW, float screenH,
                          const renderer::Texture& tex, const glm::vec2& uvMin, const glm::vec2& uvMax,
                          const glm::vec4& tint) const;
    void DrawElementSprite(const UIElement& elem, const UIRect& r, float uiScale, float screenW, float screenH,
                           const renderer::Texture& tex, const glm::vec4& tint,
                           UIFillMode activeFillMode, float fillFrac) const;
    void DrawBitmapText(const char* text, float x, float y, float scalePx, float screenW, float screenH, const glm::vec4& color) const;
    void DrawTacticalFrame(float x, float y, float w, float h, float sc, float sw, float sh,
                           const glm::vec4& bgCol, const glm::vec4& borderCol,
                           const glm::vec4& cornerCol, float cornerLen = 10.0f) const;
    void DrawTacticalButton(float x, float y, float w, float h, float sc, float sw, float sh,
                            const char* label, bool highlighted, bool isGoldCta = false) const;
    void DrawSegmentedBar(float x, float y, float w, float h, float sc, float sw, float sh,
                          float frac, int segments, const glm::vec4& fillCol, const glm::vec4& emptyCol) const;
    void DrawHeaderBar(float sw, float sh, float sc,
                       const char* leftTitle, const char* leftSub,
                       const char* rightTitle, const char* rightSub) const;

    renderer::Shader m_shader;
    int32_t m_uRect = -1;
    int32_t m_uUvRect = -1;
    int32_t m_uColor = -1;
    int32_t m_uUseTex = -1;
    int32_t m_uTex = -1;

    uint32_t m_vao = 0;
    uint32_t m_vbo = 0;
    renderer::Texture m_fontAtlas;
    std::string m_assetsRoot;
    mutable const UILayout* m_activeHudLayout = nullptr;
    mutable std::unordered_map<std::string, std::unique_ptr<renderer::Texture>> m_uiTextureCache;
};

} // namespace fps::ui
