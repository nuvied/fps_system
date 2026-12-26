#pragma once

#include "Assets/AnimationRetargeter.h"
#include "Audio/AudioSystem.h"
#include "Core/EventBus.h"
#include "Core/FixedTimestep.h"
#include "Core/ScreenEffects.h"
#include "Navigation/NavMesh.h"
#include "Physics/CharacterController.h"
#include "Physics/PhysicsWorld.h"
#include "Platform/InputSystem.h"
#include "Platform/Window.h"
#include "Renderer/Camera.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/Framebuffer.h"
#include "Renderer/LightmapBaker.h"
#include "Renderer/MaterialManager.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"
#include "Renderer/VfxSystem.h"
#include "Renderer/Viewmodel.h"
#include "Scene/BlenderSceneImporter.h"
#include "Scene/CombatSystem.h"
#include "Scene/GameplaySystem.h"
#include "Scene/LevelData.h"
#include "Scene/LevelScene.h"
#include "Gameplay/CampaignDataManager.h"
#include "Scene/ModelManager.h"
#include "Scene/ProjectData.h"
#include "Shooting/GrenadeSystem.h"
#include "Shooting/WeaponStateMachine.h"
#include "UI/SpriteAtlas.h"
#include "UI/UILayout.h"
#include "UI/UIRenderer.h"

#include <imgui.h>
#include <ImGuizmo.h>
#include <string>
#include <vector>

namespace fps::editor {

class EditorApp {
public:
    int Run();

private:
    bool Init();
    void Shutdown();
    void PresentLoadingScreen(const char* statusText, float progress, const char* assetName = nullptr);

    // Project & Scene management
    bool OpenProject(const std::string& projectFilePath);
    void CloseProject();
    void SaveCurrentProject();
    void OpenSceneByIndex(int index);
    void SaveActiveScene();
    void LoadEditorState();
    void SaveEditorState() const;
    void RefreshAssetDiscovery();

    void LoadWeaponsFromDisk();
    void EnterPie();
    void EnterPieForMission(int missionIndex);
    void ExitPie();
    void UpdateEditorCamera(float dt);
    void UpdatePieFixed(float fixedDt);
    void RenderViewport(float alpha);
    void RenderMaterialPreview();
    void RenderWeaponPreview(float dt);

    void DrawMainMenuBar();
    void DrawProjectHub();
    void DrawProjectScenesPanel();
    void DrawViewportPanel();
    void DrawHierarchyPanel();
    void DrawEntityContextMenu(bool allowEntityActions);
    void DrawInspectorPanel();
    void DrawWeaponTunerPanel();
    void DrawWeaponVisualEditorPanel();
    void DrawEnemyEditorPanel();
    void ReloadEnemyEditorAssets(bool reloadFromJson);
    void RenderEnemyEditorPreview(float dt);
    void DrawAnimRetargetPanel();
    void DrawMaterialEditorPanel();
    void DrawUILayoutEditorPanel();
    void DrawNavigationPanel();
    void DrawEnvironmentPanel();
    void DrawActionListsPanel();
    void DrawCutscenesPanel();
    void DrawCampaignDataPanel();
    void DrawAssetBrowserPanel();
    void DrawPackerPanel();
    void ApplyLevelEnvironment();

    fps::scene::LevelEntity* FindSelectedEntity();
    bool IsEntitySelected(uint32_t entityId) const;
    void SelectEntity(uint32_t entityId, bool scrollHierarchy);
    void AddToSelection(uint32_t entityId, bool scrollHierarchy);
    void ToggleSelection(uint32_t entityId, bool scrollHierarchy);
    uint32_t DuplicateEntityRecursive(uint32_t entityId, const glm::vec3& rootOffset);
    void RenderSelectionMeshOutline();
    void DrawViewportColliderWireframes(const ImVec2& imgPos, const ImVec2& imgSize);
    void DrawViewportSelectionOutline(const ImVec2& imgPos, const ImVec2& imgSize);
    void PickEntityInViewport(const ImVec2& imgPos, const ImVec2& imgSize);
    void FocusSelectedEntity();
    bool RaycastSceneSurface(const glm::vec3& rayOrigin, const glm::vec3& rayDir, float maxDist,
                             uint32_t ignoreEntityId, glm::vec3& outHitPos) const;
    [[nodiscard]] glm::vec3 ComputeSpawnPositionOnSurface(fps::scene::EntityType type,
                                                          const glm::vec3& scale,
                                                          float fallbackDist = 4.5f) const;
    bool SnapEntityToGround(fps::scene::LevelEntity& ent);
    void SnapSelectedEntitiesToGround();
    void DeleteEntityRecursive(uint32_t entityId);
    void MergeDuplicateMaterials();
    void SetStatus(const std::string& msg);
    void RenderNavMeshOverlay();
    void RenderTriggerVolumesOverlay();

    // Undo / Redo system
    enum class UndoKind : uint8_t {
        EntityList = 0,
        SingleEntity = 1,
        Environment = 2,
        NavSettings = 3
    };
    struct UndoSnapshot {
        UndoKind kind = UndoKind::EntityList;
        std::string label;
        std::vector<fps::scene::LevelEntity> entities;
        fps::scene::LevelEntity singleEntity{};
        fps::scene::EnvironmentSettings environment{};
        fps::nav::NavBakeSettings navSettings{};
        uint32_t selectedEntityId = 0;
        int selectedModelNodeIndex = -1;
    };
    UndoSnapshot CaptureEntityListUndo(const char* label) const;
    UndoSnapshot CaptureSingleEntityUndo(const fps::scene::LevelEntity& ent, const char* label) const;
    UndoSnapshot CaptureEnvironmentUndo(const char* label) const;
    UndoSnapshot CaptureNavSettingsUndo(const char* label) const;
    void PushUndoEntry(UndoSnapshot snap);
    void ClearUndoHistory();
    void ApplyUndoEntry(const UndoSnapshot& snap, bool isUndo);
    void Undo();
    void Redo();
    void BeginSingleEntityUndo(const fps::scene::LevelEntity& ent, const char* label);
    void BeginEnvUndo(const char* label);
    void BeginNavUndo(const char* label);
    void CommitPendingUndo();
    void CancelPendingUndo();

    fps::platform::Window m_window;
    fps::platform::InputSystem m_input;
    fps::core::FixedTimestep m_timestep{120.0};
    fps::core::EventBus m_eventBus;
    fps::core::ScreenEffects m_screenEffects;
    fps::audio::AudioSystem m_audio;

    fps::renderer::ForwardRenderer m_renderer;
    fps::ui::UIRenderer m_uiRenderer;
    fps::renderer::Framebuffer m_viewportFbo;
    fps::renderer::Viewmodel m_viewmodel;
    fps::renderer::VfxSystem m_vfx;
    fps::renderer::Camera m_editorCamera;
    fps::renderer::Camera m_pieCamera;

    // Material Editor dedicated 3D preview framebuffer & orbit/pan/zoom camera
    fps::renderer::Framebuffer m_matPreviewFbo;
    fps::renderer::Camera m_matPreviewCamera;
    fps::renderer::Mesh m_matPreviewSphere;
    fps::renderer::Mesh m_matPreviewCube;
    fps::renderer::Mesh m_outlineBoxMesh;
    fps::renderer::Shader m_outlineShader;
    int32_t m_uOutViewProj = -1;
    int32_t m_uOutModel = -1;
    int32_t m_uOutColor = -1;
    int32_t m_uOutOffset = -1;
    int32_t m_uOutUseBones = -1;
    int32_t m_uOutBones = -1;
    fps::renderer::Texture m_matPreviewWhiteTex;
    int m_matPreviewShape = 0; // 0 = Sphere, 1 = Cube
    float m_matPreviewYaw = 0.55f;
    float m_matPreviewPitch = 0.30f;
    float m_matPreviewDist = 2.8f;
    glm::vec2 m_matPreviewPan{0.0f, 0.0f};

    // Weapon Visual Editor dedicated 3D preview framebuffer, camera, gizmo & test-fire VFX
    fps::renderer::Framebuffer m_weaponPreviewFbo;
    fps::renderer::Camera m_weaponPreviewCamera;
    int m_weaponPreviewWidth = 560;
    int m_weaponPreviewHeight = 360;
    float m_weaponPreviewYaw = 0.65f;
    float m_weaponPreviewPitch = 0.22f;
    float m_weaponPreviewDist = 1.05f;
    glm::vec3 m_weaponPreviewTarget{0.0f, 0.0f, -0.12f};
    int m_weaponPreviewCamMode = 0; // 0 = Orbit 3D, 1 = FPS Hip, 2 = FPS ADS
    int m_weaponEditSelection = 2;  // 0=Weapon, 1=Hands, 2=BulletSpawn, 3=ShellEject, 4=AdsSight, 5+i=ChildSocket i
    ImGuizmo::OPERATION m_weaponGizmoOp = ImGuizmo::TRANSLATE;
    bool m_weaponShowMarkers = true;
    bool m_weaponShowHandsInPreview = true;
    float m_weaponPreviewFlashTimer = 0.0f;
    float m_weaponPreviewShellTimer = 0.0f;
    glm::vec3 m_weaponPreviewShellPos{0.0f};
    glm::vec3 m_weaponPreviewShellVel{0.0f};
    char m_newSocketName[64] = "Suppressor";
    fps::assets::Animator m_weaponPreviewAnimator;
    std::string m_weaponPreviewBoundKey;
    fps::assets::Animator m_weaponPreviewHandsAnimator;
    std::string m_weaponPreviewHandsBoundKey;
    bool m_weaponAnimPlaying = true;
    bool m_weaponAnimLoop = true;
    int m_weaponAnimClipIndex = 0;
    int m_weaponAnimHandsClipIndex = 0;
    float m_weaponAnimPreviewSpeed = 1.0f;

    // Project & Scenes state
    bool m_projectOpen = false;
    fps::scene::ProjectData m_project;
    int m_activeSceneIndex = 0;
    char m_openProjectPath[256] = "project.fpsproj.json";
    char m_newProjectDir[256] = "Projects/MyFPSGame";
    char m_newProjectName[128] = "My FPS Game";
    char m_newSceneName[128] = "Arena_02";

    fps::scene::LevelData m_level;
    fps::scene::LevelScene m_scene;
    fps::renderer::MaterialManager m_materials;
    fps::scene::ModelManager m_models;
    fps::nav::NavMesh m_navMesh;
    fps::nav::NavBakeSettings m_navSettings;
    bool m_showNavOverlay = true;
    bool m_navOverlayXRay = false;
    bool m_enableLodPreview = true;
    bool m_showColliders = true;
    fps::scene::BlenderImportOptions m_blenderImportOpts{};
    int m_blenderImportModelIndex = 0;
    fps::scene::CombatSystem m_pieCombat;
    fps::scene::GameplaySystem m_pieGameplay;
    fps::shooting::GrenadeSystem m_pieGrenades;
    std::vector<fps::ui::KillFeedEntry> m_pieKillFeed;
    float m_pieHudPulse = 0.0f;
    bool m_showCoverDebug = false;

    // Window visibility toggles (Window menu + close 'X' on each panel)
    bool m_showViewport = true;
    bool m_showProjectScenes = true;
    bool m_showHierarchy = true;
    bool m_showInspector = true;
    bool m_showWeaponTuner = false;
    bool m_showWeaponVisualEditor = false;
    bool m_showEnemyEditor = false;
    bool m_showAnimRetarget = false;
    bool m_showMaterialEditor = false;
    bool m_showUILayoutEditor = false;
    bool m_showNavigation = false;
    bool m_showEnvironment = false;
    bool m_showActionLists = false;
    int m_selectedActionListIndex = -1;
    bool m_showCutscenes = false;
    int m_selectedCutsceneIndex = -1;
    bool m_cutscenePreviewPlaying = false;
    float m_cutscenePreviewTime = 0.0f;
    bool m_showCampaignData = false;
    int m_selectedCampaignMissionIdx = -1;
    fps::gameplay::CampaignDataManager m_campaignData;
    fps::gameplay::LevelMissionRestoreState m_missionPreviewRestore{};
    bool m_missionPreviewActive = false;
    fps::gameplay::LevelMissionRestoreState m_pieMissionRestore{};
    std::string m_activePieMissionName;
    bool m_showAssetBrowser = true;
    bool m_showPacker = false;

    // PIE-only simulation state
    bool m_inPie = false;
    fps::physics::PhysicsWorld m_piePhysics;
    fps::physics::CharacterController m_piePlayer;
    fps::shooting::WeaponStateMachine m_pieWeapons;
    float m_hitmarkerTimer = 0.0f;
    bool m_hitmarkerHeadshot = false;
    int m_pieKills = 0;
    int m_weaponPreviewViewMode = 0; // 0 = Auto (PIE Input), 1 = Force Hip, 2 = Force ADS / Zoom

    // Editor state
    uint32_t m_selectedEntityId = 0;
    std::vector<uint32_t> m_selectedEntityIds;
    bool m_scrollHierarchyToSelected = false;
    int m_selectedModelNodeIndex = -1;
    char m_modelNodeFilter[64] = "";
    int m_selectedWeaponIndex = 0;
    char m_newWeaponId[64] = "ak47";
    char m_newWeaponName[64] = "AK-47";
    ImGuizmo::OPERATION m_gizmoOp = ImGuizmo::TRANSLATE;
    bool m_useSnap = true;
    float m_translateSnap = 0.5f;
    float m_rotateSnap = 15.0f;
    float m_scaleSnap = 0.25f;

    bool m_viewportHovered = false;
    bool m_flyCamActive = false;
    enum class ViewportNavMode : uint8_t {
        None = 0,
        Fly = 1,
        Orbit = 2,
        Pan = 3,
        Dolly = 4
    };
    ViewportNavMode m_viewportNavMode = ViewportNavMode::None;
    glm::vec3 m_orbitPivot{0.0f, 0.0f, 0.0f};
    float m_orbitDistance = 12.0f;
    bool m_gizmoWasUsing = false;
    UndoSnapshot m_gizmoStartSnap{};
    bool m_hasGizmoStartSnap = false;
    std::vector<UndoSnapshot> m_undoStack;
    std::vector<UndoSnapshot> m_redoStack;
    UndoSnapshot m_pendingUndo{};
    bool m_hasPendingUndo = false;
    static constexpr size_t kMaxUndoSteps = 32;
    int m_viewportWidth = 960;
    int m_viewportHeight = 540;

    std::string m_assetsRoot = "Assets";
    char m_levelJsonPath[256] = "Assets/Levels/custom_level.json";
    char m_packedArchivePath[256] = "Assets/Packed/level.fpsbin";
    int m_packProfileIndex = 0;
    bool m_packIncludeLightmap = true;

    // Animation Blending & Retargeting panel state
    float m_crossFadeSec = 0.25f;
    int m_upperMaskBoneIndex = -1;
    char m_retargetSrcPath[256] = "Assets/Models/animated_drone.gltf";
    char m_rigMapPath[256] = "Assets/Models/target.rigmap.json";
    char m_newMaterialPath[256] = "Assets/Materials/custom_pbr.mat.json";
    std::string m_activeMaterialPath;
    char m_materialFilter[64] = "";
    int m_retargetSrcClipIndex = 0;
    fps::assets::HumanoidRigMap m_srcRigMap;
    fps::assets::HumanoidRigMap m_dstRigMap;
    std::string m_mappedDstModelPath;

    // UI Layout Editor state (with 2D Zoom & Pan + Sprite Atlas Picker)
    fps::ui::UILayout m_mainMenuLayout;
    int m_uiEditTarget = 0; // 0 = In-Game HUD (hud.ui.json), 1 = Main Menu (main_menu.ui.json)
    uint32_t m_selectedUiId = 0;
    int m_uiPreviewPreset = 0;
    bool m_uiPreviewMobile = true;
    bool m_uiDraggingMove = false;
    bool m_uiDraggingResize = false;
    float m_uiCanvasZoom = 1.0f;
    glm::vec2 m_uiCanvasPan{0.0f, 0.0f};
    char m_uiJsonPath[256] = "Assets/UI/hud.ui.json";
    char m_mainMenuJsonPath[256] = "Assets/UI/main_menu.ui.json";
    char m_spriteFilter[64] = "";

    // Discovered asset lists for pickers & Asset Browser
    struct AssetBrowserEntry {
        std::string name;
        std::string relPath;
        std::string fullPath;
        std::string category; // Models, Textures, Materials, Weapons, UI, Levels, Packed
        uintmax_t sizeBytes = 0;
    };
    std::vector<AssetBrowserEntry> m_browserAssets;
    int m_assetCategoryFilter = 0; // 0=All, 1=Models, 2=Textures, 3=Materials, 4=Weapons, 5=UI, 6=Levels, 7=Packed
    int m_selectedBrowserIndex = -1;
    char m_assetFilter[64] = "";

    // Lighting, Shadows & Lightmap Baker state (bake settings live per-scene on m_level)
    bool m_shadowsEnabled = true;
    glm::vec3 m_sunDirection = glm::normalize(glm::vec3{-0.45f, -0.85f, -0.35f});
    glm::vec3 m_sunColor{1.0f, 0.97f, 0.92f};
    float m_lastLightmapBakeMs = 0.0f;
    float m_lastProbeBakeMs = 0.0f;
    bool m_showLightProbes = false;
    int m_extLightmapPageIndex = 0;
    std::string m_extLightmapSelectedPath;

    std::vector<std::string> m_discoveredAtlasJsons;
    std::vector<std::string> m_discoveredTextures;
    std::vector<std::string> m_discoveredTextureDirs;
    std::vector<std::string> m_discoveredModels;
    int m_selectedAtlasIndex = -1;
    fps::ui::SpriteAtlas m_activeSpriteAtlas;

    std::string m_statusMessage = "Ready.";
    float m_statusTimer = 0.0f;

    // Enemy Character Editor state (3D preview, live retargeted animations, ImGuizmo weapon socket, AI/Health/Shooting)
    char m_enemyConfigPath[256] = "Assets/Characters/enemy_soldier.json";
    fps::scene::EnemyCharacterConfig m_enemyEditCfg{};
    bool m_enemyEditorLoaded = false;
    fps::renderer::Framebuffer m_enemyPreviewFbo;
    fps::renderer::Camera m_enemyPreviewCam;
    float m_enemyPrevYaw = 0.35f;
    float m_enemyPrevPitch = 0.16f;
    float m_enemyPrevDist = 3.2f;
    glm::vec2 m_enemyPrevPan{0.0f, 0.95f};
    fps::renderer::Model m_enemyPrevCharModel;
    fps::renderer::GpuMaterial m_enemyPrevCharMat;
    bool m_enemyPrevHasCharMat = false;
    fps::renderer::Model m_enemyPrevSrcModel;
    bool m_enemyPrevHasSrcModel = false;
    std::array<glm::mat4, fps::assets::kMaxBones> m_enemyPrevSrcSkinMats{};
    std::array<glm::mat4, fps::assets::kMaxBones> m_enemyPrevSrcGlobalMats{};
    glm::mat4 m_enemyPrevSrcWorld{1.0f};
    glm::mat4 m_enemyPrevCharWorld{1.0f};
    fps::assets::HumanoidRigMap m_enemyEffSrcMap{};
    fps::assets::HumanoidRigMap m_enemyEffDstMap{};
    bool m_enemyCompareBindPoses = false;
    bool m_enemyCompareOverlay = true;
    bool m_enemyShowSkeletonOverlay = true;
    fps::renderer::Model m_enemyPrevWepModel;
    fps::renderer::GpuMaterial m_enemyPrevWepMat;
    bool m_enemyPrevHasWepModel = false;
    bool m_enemyPrevHasWepMat = false;
    std::vector<std::string> m_enemyDiscoveredClips;
    std::vector<std::string> m_enemySrcBoneNames;
    fps::assets::HumanoidRigMap m_enemyAutoSrcMap{};
    fps::assets::HumanoidRigMap m_enemyAutoDstMap{};
    int m_enemyPrevStateIdx = 1; // 0=BindPose, 1=Idle, 2=Walk, 3=Run, 4=Fire, 5=Reload, 6=Death
    bool m_enemyPrevPlaying = true;
    float m_enemyPrevAnimTime = 0.0f;
    float m_enemyPrevAnimSpeed = 1.0f;
    bool m_enemyPrevUseStateMachine = true;
    fps::assets::AnimStateMachine m_enemyPrevSm{};
    fps::assets::AnimParams m_enemyPrevSmParams{};
    std::string m_enemyPrevLastEvent;
    bool m_enemyPrevShowHitboxes = true;
    bool m_enemyPrevShowGround = true;
    int m_enemyGizmoTarget = 1; // 0=None, 1=Weapon Socket, 2=Muzzle Point
    ImGuizmo::OPERATION m_enemyGizmoOp = ImGuizmo::TRANSLATE;
    fps::assets::SkeletonPose m_enemyPrevPose{};
    std::array<glm::mat4, fps::assets::kMaxBones> m_enemyPrevSkinMats{};
    std::array<glm::mat4, fps::assets::kMaxBones> m_enemyPrevGlobalMats{};
    glm::mat4 m_enemyPrevHandSocketWorld{1.0f};
    glm::mat4 m_enemyPrevWeaponWorld{1.0f};
    int m_enemyPrevWidth = 540;
    int m_enemyPrevHeight = 520;
    int m_enemyPrevAttachBoneIdx = -1;
};

} // namespace fps::editor
