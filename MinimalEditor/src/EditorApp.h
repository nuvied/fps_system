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
#include "Scene/LevelData.h"
#include "Scene/LevelScene.h"
#include "Scene/ModelManager.h"
#include "Scene/ProjectData.h"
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

    // Project & Scene management
    bool OpenProject(const std::string& projectFilePath);
    void CloseProject();
    void SaveCurrentProject();
    void OpenSceneByIndex(int index);
    void SaveActiveScene();
    void RefreshAssetDiscovery();

    void LoadWeaponsFromDisk();
    void EnterPie();
    void ExitPie();
    void UpdateEditorCamera(float dt);
    void UpdatePieFixed(float fixedDt);
    void RenderViewport(float alpha);
    void RenderMaterialPreview();

    void DrawMainMenuBar();
    void DrawProjectHub();
    void DrawProjectScenesPanel();
    void DrawViewportPanel();
    void DrawHierarchyPanel();
    void DrawInspectorPanel();
    void DrawWeaponTunerPanel();
    void DrawAnimRetargetPanel();
    void DrawMaterialEditorPanel();
    void DrawUILayoutEditorPanel();
    void DrawNavigationPanel();
    void DrawAssetBrowserPanel();
    void DrawPackerPanel();

    fps::scene::LevelEntity* FindSelectedEntity();
    void SelectEntity(uint32_t entityId, bool scrollHierarchy);
    void DrawViewportSelectionOutline(const ImVec2& imgPos, const ImVec2& imgSize);
    void PickEntityInViewport(const ImVec2& imgPos, const ImVec2& imgSize);
    void FocusSelectedEntity();
    void DeleteEntityRecursive(uint32_t entityId);
    void MergeDuplicateMaterials();
    void SetStatus(const std::string& msg);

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
    fps::renderer::Texture m_matPreviewWhiteTex;
    int m_matPreviewShape = 0; // 0 = Sphere, 1 = Cube
    float m_matPreviewYaw = 0.55f;
    float m_matPreviewPitch = 0.30f;
    float m_matPreviewDist = 2.8f;
    glm::vec2 m_matPreviewPan{0.0f, 0.0f};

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
    bool m_enableLodPreview = true;
    bool m_showColliders = true;
    fps::scene::BlenderImportOptions m_blenderImportOpts{};
    int m_blenderImportModelIndex = 0;
    fps::scene::CombatSystem m_pieCombat;

    // Window visibility toggles (Window menu + close 'X' on each panel)
    bool m_showViewport = true;
    bool m_showProjectScenes = true;
    bool m_showHierarchy = true;
    bool m_showInspector = true;
    bool m_showWeaponTuner = false;
    bool m_showAnimRetarget = false;
    bool m_showMaterialEditor = false;
    bool m_showUILayoutEditor = false;
    bool m_showNavigation = false;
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

    // Editor state
    uint32_t m_selectedEntityId = 0;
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
    uint32_t m_selectedUiId = 0;
    int m_uiPreviewPreset = 0;
    bool m_uiPreviewMobile = true;
    bool m_uiDraggingMove = false;
    bool m_uiDraggingResize = false;
    float m_uiCanvasZoom = 1.0f;
    glm::vec2 m_uiCanvasPan{0.0f, 0.0f};
    char m_uiJsonPath[256] = "Assets/UI/hud.ui.json";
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

    // Lighting, Shadows & CPU Lightmap Baker state
    bool m_shadowsEnabled = true;
    glm::vec3 m_sunDirection = glm::normalize(glm::vec3{-0.45f, -0.85f, -0.35f});
    glm::vec3 m_sunColor{1.0f, 0.97f, 0.92f};
    fps::renderer::LightmapBakeSettings m_lightmapSettings{};
    float m_lastLightmapBakeMs = 0.0f;

    std::vector<std::string> m_discoveredAtlasJsons;
    std::vector<std::string> m_discoveredTextures;
    std::vector<std::string> m_discoveredTextureDirs;
    std::vector<std::string> m_discoveredModels;
    int m_selectedAtlasIndex = -1;
    fps::ui::SpriteAtlas m_activeSpriteAtlas;

    std::string m_statusMessage = "Ready.";
    float m_statusTimer = 0.0f;
};

} // namespace fps::editor
