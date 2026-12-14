#include "EditorApp.h"
#include "Core/Events.h"
#include "Core/Log.h"
#include "Renderer/GLApi.h"
#include "Shooting/WeaponConfig.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_opengl3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fps::editor {

namespace {

std::string FindAssetsRoot() {
    namespace fs = std::filesystem;
    if (fs::exists("../../../Assets/Weapons")) return fs::weakly_canonical("../../../Assets").generic_string();
    if (fs::exists("Assets/Weapons")) return fs::weakly_canonical("Assets").generic_string();
    if (fs::exists("../Assets/Weapons")) return fs::weakly_canonical("../Assets").generic_string();
    return "Assets";
}

std::string ToLowerStr(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

void SyncPackedToRuntimeIfPresent(const std::string& packedFile) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path src(packedFile);
    if (!fs::exists(src, ec)) return;

    const fs::path filename = src.filename();
    const char* candidateDirs[] = {
        "build/GameRuntime/Release/Assets/Packed",
        "build/GameRuntime/Debug/Assets/Packed",
        "../../GameRuntime/Release/Assets/Packed",
        "../../GameRuntime/Debug/Assets/Packed"
    };
    for (const char* dir : candidateDirs) {
        const fs::path targetDir(dir);
        if (fs::exists(targetDir.parent_path(), ec)) {
            fs::create_directories(targetDir, ec);
            fs::copy_file(src, targetDir / filename, fs::copy_options::overwrite_existing, ec);
        }
    }
}

} // namespace

int EditorApp::Run() {
    if (!Init()) {
        Shutdown();
        return 1;
    }

    bool running = true;
    uint64_t prevTicks = SDL_GetPerformanceCounter();
    const double perfFreq = static_cast<double>(SDL_GetPerformanceFrequency());

    while (running) {
        const uint64_t nowTicks = SDL_GetPerformanceCounter();
        const double frameDt = static_cast<double>(nowTicks - prevTicks) / perfFreq;
        prevTicks = nowTicks;

        if (m_statusTimer > 0.0f) {
            m_statusTimer = std::max(0.0f, m_statusTimer - static_cast<float>(frameDt));
        }

        m_input.BeginFrame();

        SDL_Event evt;
        while (SDL_PollEvent(&evt)) {
            if (!m_inPie || !m_window.IsRelativeMouseMode()) {
                ImGui_ImplSDL3_ProcessEvent(&evt);
            }

            if (evt.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (m_inPie) {
                if (evt.type == SDL_EVENT_KEY_DOWN && !evt.key.repeat && evt.key.scancode == SDL_SCANCODE_ESCAPE) {
                    m_window.SetRelativeMouseMode(!m_window.IsRelativeMouseMode());
                } else {
                    m_input.ProcessEvent(evt, m_window);
                }
            } else if (m_projectOpen) {
                if (evt.type == SDL_EVENT_MOUSE_BUTTON_DOWN && evt.button.button == SDL_BUTTON_RIGHT && m_viewportHovered) {
                    m_flyCamActive = true;
                    m_window.SetRelativeMouseMode(true);
                } else if (evt.type == SDL_EVENT_MOUSE_BUTTON_UP && evt.button.button == SDL_BUTTON_RIGHT && m_flyCamActive) {
                    m_flyCamActive = false;
                    m_window.SetRelativeMouseMode(false);
                } else if (evt.type == SDL_EVENT_MOUSE_MOTION && m_flyCamActive) {
                    m_editorCamera.AddLookDelta(evt.motion.xrel * 0.0025f, evt.motion.yrel * 0.0025f);
                } else if (evt.type == SDL_EVENT_KEY_DOWN && !evt.key.repeat && !ImGui::GetIO().WantTextInput && !m_flyCamActive) {
                    if (evt.key.scancode == SDL_SCANCODE_W) m_gizmoOp = ImGuizmo::TRANSLATE;
                    else if (evt.key.scancode == SDL_SCANCODE_E) m_gizmoOp = ImGuizmo::ROTATE;
                    else if (evt.key.scancode == SDL_SCANCODE_R) m_gizmoOp = ImGuizmo::SCALE;
                    else if (evt.key.scancode == SDL_SCANCODE_F) FocusSelectedEntity();
                    else if (evt.key.scancode == SDL_SCANCODE_DELETE && m_selectedEntityId != 0) DeleteEntityRecursive(m_selectedEntityId);
                }
            }
        }

        m_input.EndFramePoll();

        if (m_projectOpen) {
            if (m_inPie) {
                m_timestep.AddFrameTime(frameDt);
                const float fixedDt = m_timestep.GetFixedDt();
                while (m_timestep.ShouldStep()) {
                    UpdatePieFixed(fixedDt);
                    m_input.ConsumeFixedStepActions();
                }
            } else {
                const float dt = static_cast<float>(std::clamp(frameDt, 0.0, 0.05));
                UpdateEditorCamera(dt);
                m_models.UpdateAnimations(dt, m_level);
            }

            if (m_showViewport) {
                RenderViewport(m_inPie ? m_timestep.GetAlpha() : 1.0f);
            }
            if (m_showMaterialEditor) {
                RenderMaterialPreview();
            }
        }

        // Render Dear ImGui docked UI to main swapchain
        int winW = 0, winH = 0;
        m_window.GetDrawableSize(winW, winH);
        fps::renderer::Framebuffer::Unbind();
        glViewport(0, 0, winW, winH);
        glClearColor(0.08f, 0.09f, 0.11f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();

        ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());

        DrawMainMenuBar();

        if (!m_projectOpen) {
            DrawProjectHub();
        } else {
            if (m_showViewport)       DrawViewportPanel();
            if (m_showProjectScenes)  DrawProjectScenesPanel();
            if (m_showHierarchy)      DrawHierarchyPanel();
            if (m_showInspector)      DrawInspectorPanel();
            if (m_showWeaponTuner)    DrawWeaponTunerPanel();
            if (m_showAnimRetarget)   DrawAnimRetargetPanel();
            if (m_showMaterialEditor) DrawMaterialEditorPanel();
            if (m_showUILayoutEditor) DrawUILayoutEditorPanel();
            if (m_showNavigation)     DrawNavigationPanel();
            if (m_showAssetBrowser)   DrawAssetBrowserPanel();
            if (m_showPacker)         DrawPackerPanel();
        }

        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        m_window.SwapBuffers();
    }

    Shutdown();
    return 0;
}

bool EditorApp::Init() {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS)) {
        FPS_LOG_ERROR("SDL_Init failed: %s", SDL_GetError());
        return false;
    }

    if (!m_window.Create("FPS Engine - Minimal Editor", 1600, 920, true)) {
        return false;
    }

    if (!fps::renderer::LoadGLFunctions()) {
        return false;
    }

    if (!m_renderer.Initialize() || !m_uiRenderer.Initialize() || !m_viewmodel.Initialize() || !m_vfx.Initialize() ||
        !m_scene.InitializeResources() || !m_pieCombat.InitializeResources()) {
        return false;
    }

    m_audio.Initialize();
    m_audio.BindEvents(m_eventBus);
    m_vfx.BindEvents(m_eventBus);
    m_eventBus.Subscribe<fps::core::EntityKilledEvent>([this](const fps::core::EntityKilledEvent& e) {
        if (!e.isPlayer) ++m_pieKills;
    });
    m_eventBus.Subscribe<fps::core::EntityDamagedEvent>([this](const fps::core::EntityDamagedEvent& e) {
        if (e.isPlayer) m_screenEffects.AddShake(0.35f, 0.03f);
    });

    m_viewportFbo.Resize(m_viewportWidth, m_viewportHeight);
    m_matPreviewFbo.Resize(340, 240);
    m_matPreviewSphere = fps::renderer::Mesh::CreateSphere(0.85f, 32, 20);
    m_matPreviewCube = fps::renderer::Mesh::CreateBox({1.3f, 1.3f, 1.3f}, 1.0f);
    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_matPreviewWhiteTex.CreateRGBA8(1, 1, whitePx, false);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    ImGui::StyleColorsDark();

    ImGui_ImplSDL3_InitForOpenGL(m_window.GetHandle(), m_window.GetGLContext());
    ImGui_ImplOpenGL3_Init("#version 330 core");

    m_assetsRoot = FindAssetsRoot();
    m_uiRenderer.SetAssetsRoot(m_assetsRoot);
    m_models.SetAssetsRoot(m_assetsRoot);
    m_materials.SetAssetsRoot(m_assetsRoot);
    const std::filesystem::path defaultProjPath = std::filesystem::path(m_assetsRoot).parent_path() / "project.fpsproj.json";
    std::snprintf(m_openProjectPath, sizeof(m_openProjectPath), "%s", defaultProjPath.generic_string().c_str());

    if (!OpenProject(m_openProjectPath)) {
        // Bootstrap default project in workspace root
        m_project = fps::scene::CreateDefaultProject(std::filesystem::path(m_assetsRoot).parent_path().generic_string(), "FPS Engine Project");
        m_project.assetsDir = m_assetsRoot;
        m_project.hudUiPath = m_assetsRoot + "/UI/hud.ui.json";
        m_project.scenes.clear();
        m_project.scenes.push_back({"FiringRange", m_assetsRoot + "/Levels/firing_range.json", m_assetsRoot + "/Packed/level.fpsbin"});
        fps::scene::SaveProjectJson(m_project.projectFilePath, m_project);
        OpenProject(m_project.projectFilePath);
    }

    m_editorCamera.SetPosition({0.0f, 5.0f, 12.0f});
    m_editorCamera.SetYawPitch(0.0f, -0.35f);
    return true;
}

void EditorApp::Shutdown() {
    if (m_inPie) {
        ExitPie();
    }

    m_activeSpriteAtlas.Destroy();
    m_matPreviewSphere.Destroy();
    m_matPreviewCube.Destroy();
    m_matPreviewWhiteTex.Destroy();
    m_matPreviewFbo.Destroy();

    if (ImGui::GetCurrentContext()) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }

    m_audio.Shutdown();
    m_eventBus.Clear();
    m_viewportFbo.Destroy();
    m_pieCombat.DestroyResources();
    m_navMesh.Destroy();
    m_models.Clear();
    m_materials.Clear();
    m_vfx.Destroy();
    m_scene.DestroyResources();
    m_viewmodel.Destroy();
    m_uiRenderer.Shutdown();
    m_renderer.Shutdown();
    m_window.Destroy();
    SDL_Quit();
}

bool EditorApp::OpenProject(const std::string& projectFilePath) {
    fps::scene::ProjectData loaded;
    if (!fps::scene::LoadProjectJson(projectFilePath, loaded)) {
        return false;
    }

    if (m_inPie) ExitPie();
    m_project = std::move(loaded);
    m_projectOpen = true;
    m_assetsRoot = m_project.assetsDir;
    m_uiRenderer.SetAssetsRoot(m_assetsRoot);
    m_models.SetAssetsRoot(m_assetsRoot);
    m_materials.SetAssetsRoot(m_assetsRoot);
    std::snprintf(m_openProjectPath, sizeof(m_openProjectPath), "%s", projectFilePath.c_str());
    std::snprintf(m_uiJsonPath, sizeof(m_uiJsonPath), "%s", m_project.hudUiPath.c_str());

    m_models.Clear();
    m_materials.Clear();
    m_navMesh.Destroy();
    RefreshAssetDiscovery();

    if (m_project.scenes.empty()) {
        m_project.scenes.push_back({"FiringRange", m_assetsRoot + "/Levels/firing_range.json", m_assetsRoot + "/Packed/level.fpsbin"});
    }

    OpenSceneByIndex(m_project.startSceneIndex);
    SetStatus("Opened project: " + m_project.name);
    return true;
}

void EditorApp::CloseProject() {
    if (m_inPie) ExitPie();
    m_projectOpen = false;
    m_models.Clear();
    m_materials.Clear();
    m_navMesh.Destroy();
    m_activeSpriteAtlas.Destroy();
    m_selectedEntityId = 0;
    SetStatus("Project closed.");
}

void EditorApp::SaveCurrentProject() {
    if (!m_projectOpen) return;
    SaveActiveScene();
    fps::ui::SaveUILayoutJson(m_uiJsonPath, m_level.hudLayout);
    fps::scene::SaveProjectJson(m_project.projectFilePath, m_project);
    SetStatus("Saved project & active scene.");
}

void EditorApp::OpenSceneByIndex(int index) {
    if (m_project.scenes.empty()) return;
    if (m_inPie) ExitPie();

    m_activeSceneIndex = std::clamp(index, 0, static_cast<int>(m_project.scenes.size()) - 1);
    const auto& entry = m_project.scenes[m_activeSceneIndex];
    std::snprintf(m_levelJsonPath, sizeof(m_levelJsonPath), "%s", entry.jsonPath.c_str());
    std::snprintf(m_packedArchivePath, sizeof(m_packedArchivePath), "%s", entry.packedPath.c_str());

    if (!fps::scene::LoadLevelJson(entry.jsonPath, m_level)) {
        m_level = (m_activeSceneIndex == 0) ? fps::scene::CreateDefaultGrayboxLevel() : fps::scene::CreateMinimalNewLevel();
        m_level.name = entry.name;
    }

    if (!fps::ui::LoadUILayoutJson(m_uiJsonPath, m_level.hudLayout)) {
        m_level.hudLayout = fps::ui::CreateDefaultHudLayout();
    }
    if (!m_level.hudLayout.elements.empty()) {
        m_selectedUiId = m_level.hudLayout.elements[0].id;
    }

    LoadWeaponsFromDisk();
    m_navMesh.Destroy();
    m_selectedEntityId = m_level.entities.empty() ? 0 : m_level.entities[0].id;
    SetStatus("Active scene: " + entry.name);
}

void EditorApp::SaveActiveScene() {
    if (!m_projectOpen || m_project.scenes.empty()) return;
    const auto& entry = m_project.scenes[m_activeSceneIndex];
    fps::scene::SaveLevelJson(entry.jsonPath, m_level);
    SetStatus("Saved scene: " + entry.name);
}

void EditorApp::RefreshAssetDiscovery() {
    namespace fs = std::filesystem;
    m_browserAssets.clear();
    m_selectedBrowserIndex = -1;
    m_discoveredAtlasJsons.clear();
    m_discoveredTextures.clear();
    m_discoveredTextureDirs.clear();
    m_discoveredModels.clear();

    std::error_code ec;
    const fs::path root(m_assetsRoot);
    if (!fs::exists(root, ec)) return;

    const fs::path projectParent = root.parent_path();

    for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
        if (entry.is_directory()) {
            std::string relDir = fs::relative(entry.path(), projectParent, ec).generic_string();
            if (!ec && !relDir.empty()) {
                m_discoveredTextureDirs.push_back(relDir);
            }
            continue;
        }
        if (!entry.is_regular_file()) continue;
        const std::string ext = ToLowerStr(entry.path().extension().string());
        std::string rel = fs::relative(entry.path(), projectParent, ec).generic_string();
        if (ec || rel.empty()) rel = entry.path().generic_string();
        const std::string relLower = ToLowerStr(rel);
        const std::string fileName = entry.path().filename().string();

        // Classify for Asset Browser
        AssetBrowserEntry item;
        item.name = fileName;
        item.relPath = rel;
        item.fullPath = entry.path().generic_string();
        item.sizeBytes = entry.file_size(ec);

        if (ext == ".gltf" || ext == ".glb" || ext == ".fbx") {
            item.category = "Models";
            m_discoveredModels.push_back(rel);
            m_browserAssets.push_back(std::move(item));
        } else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg") {
            item.category = "Textures";
            m_discoveredTextures.push_back(rel);
            m_browserAssets.push_back(std::move(item));
        } else if (relLower.find(".mat.json") != std::string::npos) {
            item.category = "Materials";
            m_browserAssets.push_back(std::move(item));
        } else if (relLower.find(".ui.json") != std::string::npos) {
            item.category = "UI";
            m_browserAssets.push_back(std::move(item));
        } else if (ext == ".fpsbin") {
            item.category = "Packed";
            m_browserAssets.push_back(std::move(item));
        } else if (ext == ".json") {
            const std::string parentName = ToLowerStr(entry.path().parent_path().filename().string());
            if (parentName == "weapons") {
                item.category = "Weapons";
                m_browserAssets.push_back(std::move(item));
            } else if (parentName == "levels") {
                item.category = "Levels";
                m_browserAssets.push_back(std::move(item));
            } else if (parentName == "textures" || parentName == "ui") {
                m_discoveredAtlasJsons.push_back(rel);
                item.category = "UI";
                m_browserAssets.push_back(std::move(item));
            }
        }
    }

    std::sort(m_browserAssets.begin(), m_browserAssets.end(), [](const AssetBrowserEntry& a, const AssetBrowserEntry& b) {
        if (a.category != b.category) return a.category < b.category;
        return a.relPath < b.relPath;
    });

    std::sort(m_discoveredAtlasJsons.begin(), m_discoveredAtlasJsons.end());
    std::sort(m_discoveredTextures.begin(), m_discoveredTextures.end());
    std::sort(m_discoveredTextureDirs.begin(), m_discoveredTextureDirs.end());
    std::sort(m_discoveredModels.begin(), m_discoveredModels.end());

    if (!m_discoveredAtlasJsons.empty() && m_selectedAtlasIndex < 0) {
        m_selectedAtlasIndex = 0;
        const std::string full = (projectParent / m_discoveredAtlasJsons[0]).generic_string();
        fps::ui::LoadSpriteAtlas(fs::exists(full, ec) ? full : m_discoveredAtlasJsons[0], m_activeSpriteAtlas, true);
    }
}

void EditorApp::LoadWeaponsFromDisk() {
    namespace fs = std::filesystem;
    m_level.weapons.clear();

    const fs::path weaponsDir = fs::path(m_assetsRoot) / "Weapons";
    std::vector<std::string> files;
    std::error_code ec;
    if (fs::exists(weaponsDir, ec) && fs::is_directory(weaponsDir, ec)) {
        for (const auto& entry : fs::directory_iterator(weaponsDir, ec)) {
            if (entry.is_regular_file(ec) && ToLowerStr(entry.path().extension().string()) == ".json") {
                files.push_back(entry.path().generic_string());
            }
        }
    }
    std::sort(files.begin(), files.end());

    // Ensure default 3 weapons appear first in consistent slot order if present
    auto prioritize = [&](const std::string& filename) {
        auto it = std::find_if(files.begin(), files.end(), [&](const std::string& p) {
            return fs::path(p).filename().string() == filename;
        });
        if (it != files.end()) {
            std::string val = std::move(*it);
            files.erase(it);
            files.insert(files.begin(), std::move(val));
        }
    };
    prioritize("sniper_m24.json");
    prioritize("rifle_m4.json");
    prioritize("pistol_m9.json");

    for (const auto& fullPath : files) {
        fps::shooting::WeaponConfig cfg;
        if (fps::shooting::LoadWeaponConfigFromFile(fullPath, cfg)) {
            m_level.weapons.push_back(std::move(cfg));
        }
    }
    if (m_selectedWeaponIndex >= static_cast<int>(m_level.weapons.size())) {
        m_selectedWeaponIndex = 0;
    }
}

void EditorApp::EnterPie() {
    if (m_inPie || !m_projectOpen) return;

    m_flyCamActive = false;
    m_vfx.Reset();
    m_piePhysics.Initialize();
    m_scene.BuildPhysicsFromLevel(m_piePhysics, m_level, false, &m_models);
    m_pieCombat.SpawnFromLevel(m_piePhysics, m_level);
    m_piePlayer.Initialize(m_piePhysics, m_scene.FindPlayerSpawn(m_level));

    m_pieWeapons.ClearWeapons();
    for (const auto& w : m_level.weapons) {
        m_pieWeapons.AddWeapon(w);
    }
    if (!m_pieWeapons.EquipSlot(m_selectedWeaponIndex, true)) {
        m_pieWeapons.EquipSlot(0, true);
    }

    m_pieCamera.SetYawPitch(0.0f, 0.0f);
    m_hitmarkerTimer = 0.0f;
    m_pieKills = 0;
    m_inPie = true;
    m_showViewport = true;
    m_screenEffects.StartFadeIn(0.40f);
    m_window.SetRelativeMouseMode(true);
    SetStatus("PIE started. Press ESC to toggle cursor and tune live.");
}

void EditorApp::ExitPie() {
    if (!m_inPie) return;

    m_inPie = false;
    m_window.SetRelativeMouseMode(false);
    m_pieWeapons.ClearWeapons();
    m_pieCombat.Reset();
    m_vfx.Reset();
    m_piePlayer.Shutdown();
    m_piePhysics.Shutdown();
    SetStatus("Exited PIE.");
}

void EditorApp::UpdateEditorCamera(float dt) {
    if (!m_flyCamActive) return;
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const float speed = keys[SDL_SCANCODE_LSHIFT] ? 18.0f : 8.5f;
    glm::vec3 pos = m_editorCamera.GetPosition();
    if (keys[SDL_SCANCODE_W]) pos += m_editorCamera.GetForward() * speed * dt;
    if (keys[SDL_SCANCODE_S]) pos -= m_editorCamera.GetForward() * speed * dt;
    if (keys[SDL_SCANCODE_D]) pos += m_editorCamera.GetRight() * speed * dt;
    if (keys[SDL_SCANCODE_A]) pos -= m_editorCamera.GetRight() * speed * dt;
    if (keys[SDL_SCANCODE_E] || keys[SDL_SCANCODE_SPACE]) pos.y += speed * dt;
    if (keys[SDL_SCANCODE_Q]) pos.y -= speed * dt;
    m_editorCamera.SetPosition(pos);
}

void EditorApp::UpdatePieFixed(float fixedDt) {
    const auto& input = m_input.GetState();
    m_screenEffects.FixedUpdate(fixedDt);

    const int count = std::min(static_cast<int>(m_level.weapons.size()), m_pieWeapons.GetWeaponCount());
    for (int i = 0; i < count; ++i) {
        if (auto* liveCfg = m_pieWeapons.GetMutableWeaponConfig(i)) {
            *liveCfg = m_level.weapons[i];
        }
    }

    if (m_window.IsRelativeMouseMode()) {
        const float adsSensScale = 1.0f - m_pieWeapons.GetAdsAlpha() * 0.45f;
        m_pieCamera.AddLookDelta(input.lookDelta.x * adsSensScale, input.lookDelta.y * adsSensScale);
    }

    m_piePlayer.FixedUpdate(
        m_piePhysics,
        fixedDt,
        m_window.IsRelativeMouseMode() ? input.moveVec2 : glm::vec2{0.0f},
        m_pieCamera.GetForwardFlat(),
        m_pieCamera.GetRight(),
        m_window.IsRelativeMouseMode() && input.jumpPressed,
        m_window.IsRelativeMouseMode() && input.sprintHeld,
        m_pieWeapons.GetMoveSpeedMultiplier(),
        m_window.IsRelativeMouseMode() && input.crouchHeld);

    m_piePhysics.Step(fixedDt);

    m_pieCamera.SetPosition(m_piePlayer.GetInterpolatedEyePosition(1.0f));
    m_pieCamera.SetRecoilOffset(m_pieWeapons.GetRecoilRadians() + m_screenEffects.GetShakeYawPitchRad());
    m_audio.SetListener(m_pieCamera.GetPosition(), m_pieCamera.GetRight());

    fps::platform::InputState effectiveInput = input;
    if (!m_window.IsRelativeMouseMode()) {
        effectiveInput.fireHeld = false;
        effectiveInput.firePressed = false;
        effectiveInput.adsHeld = false;
    }

    const auto stepOut = m_pieWeapons.FixedUpdate(
        fixedDt,
        effectiveInput,
        m_piePhysics,
        m_pieCamera.GetPosition(),
        m_pieCamera.GetForward(),
        m_pieCamera.GetRight(),
        m_pieCamera.GetUp(),
        m_piePlayer.GetHorizontalSpeed(),
        m_piePlayer.IsGrounded());

    if (stepOut.switchedWeapon) {
        m_selectedWeaponIndex = m_pieWeapons.GetActiveSlot();
    }

    if (stepOut.firedShot && m_pieWeapons.HasActiveWeapon()) {
        const auto& active = m_pieWeapons.GetActiveWeapon();
        fps::core::WeaponSoundKind kind = fps::core::WeaponSoundKind::Rifle;
        if (active.config.id == "pistol_m9") kind = fps::core::WeaponSoundKind::Pistol;
        else if (active.config.id == "sniper_m24") kind = fps::core::WeaponSoundKind::Sniper;

        fps::core::WeaponFiredEvent fe{};
        fe.soundKind = kind;
        fe.origin = m_pieCamera.GetPosition();
        fe.direction = m_pieCamera.GetForward();
        fe.isPlayer = true;
        if (stepOut.hitCount > 0 && stepOut.hits[0].valid) {
            fe.hasHitPoint = true;
            fe.hitPoint = stepOut.hits[0].point;
        }
        m_eventBus.Publish(fe);
    }

    if ((stepOut.startedReload || stepOut.finishedReload) && m_pieWeapons.HasActiveWeapon()) {
        const auto& active = m_pieWeapons.GetActiveWeapon();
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
            m_pieCombat.ApplyEnemyHit(m_piePhysics, m_eventBus, hit.entityId, hit.zone, hit.finalDamage, hit.point, hit.normal);
            m_hitmarkerTimer = 0.18f;
            m_hitmarkerHeadshot = (hit.zone == fps::physics::HitboxZone::Head);
        } else {
            m_eventBus.Publish(fps::core::HitConfirmedEvent{
                .entityId = 0, .zone = fps::physics::HitboxZone::None, .damage = 0.0f,
                .hitPoint = hit.point, .hitNormal = hit.normal, .isHitbox = false, .isHeadshot = false, .isKill = false
            });
        }
    }

    m_pieCombat.FixedUpdate(m_piePhysics, m_eventBus, fixedDt, m_pieCamera.GetPosition(), &m_navMesh);
    if (m_pieCombat.ConsumePlayerRespawnRequest()) {
        m_piePlayer.Initialize(m_piePhysics, m_scene.FindPlayerSpawn(m_level));
    }

    m_vfx.FixedUpdate(fixedDt);
    m_models.UpdateAnimations(fixedDt, m_level);
    m_viewmodel.Update(fixedDt, m_pieWeapons, m_models);
    m_hitmarkerTimer = std::max(0.0f, m_hitmarkerTimer - fixedDt);
    m_scene.FixedUpdate(fixedDt);
}

void EditorApp::RenderViewport(float alpha) {
    if (!m_viewportFbo.Resize(m_viewportWidth, m_viewportHeight)) {
        return;
    }

    m_viewportFbo.Bind();
    m_renderer.SetViewport(m_viewportWidth, m_viewportHeight);

    const float aspect = static_cast<float>(m_viewportWidth) / static_cast<float>(std::max(m_viewportHeight, 1));
    m_renderer.BeginFrame();

    if (m_inPie) {
        m_pieCamera.SetPosition(m_piePlayer.GetInterpolatedEyePosition(alpha));
        m_pieCamera.SetRecoilOffset(m_pieWeapons.GetRecoilRadians() + m_screenEffects.GetShakeYawPitchRad());
        m_pieCamera.SetPerspective(m_pieWeapons.GetCurrentFov(75.0f), aspect, 0.08f, 250.0f);

        m_scene.SubmitDraws(m_renderer, m_level, &m_pieWeapons.GetBallistics(), false, 0, &m_materials);
        m_models.SubmitDraws(m_renderer, m_level, false, 0, -1, &m_materials, m_pieCamera.GetPosition(), true, false);
        m_pieCombat.SubmitDraws(m_renderer);
        m_vfx.SubmitDraws(m_renderer);
        m_viewmodel.SubmitDraws(m_renderer, m_pieWeapons, &m_models, &m_materials);
        m_renderer.Flush(m_pieCamera, 60.0f);

        fps::renderer::HudParams hud{};
        hud.spreadDegrees = m_pieWeapons.GetCurrentSpreadDegrees();
        hud.adsAlpha = m_pieWeapons.GetAdsAlpha();
        hud.hitmarkerAlpha = std::clamp(m_hitmarkerTimer / 0.18f, 0.0f, 1.0f);
        hud.hitmarkerHeadshot = m_hitmarkerHeadshot;
        hud.playerHealthFrac = m_pieCombat.GetPlayerHealth().GetFraction();
        hud.damageFlashAlpha = m_pieCombat.GetPlayerDamageFlash();
        if (m_pieWeapons.HasActiveWeapon()) {
            const auto& active = m_pieWeapons.GetActiveWeapon();
            hud.isSniperScope = (active.config.id == "sniper_m24");
            hud.ammoInMag = active.ammoInMag;
            hud.magSize = active.config.ammo.magSize;
            hud.reloading = (m_pieWeapons.GetState() == fps::shooting::WeaponState::Reloading);
            hud.reloadProgress = m_pieWeapons.GetStateProgress();
        }
        m_renderer.RenderHud(hud);

        fps::ui::UIContext uiCtx{};
        uiCtx.playerHealth = m_pieCombat.GetPlayerHealth().health;
        uiCtx.playerMaxHealth = m_pieCombat.GetPlayerHealth().maxHealth;
        uiCtx.kills = m_pieKills;
        uiCtx.showMobileWidgets = m_input.GetTouchHud().visible;
        uiCtx.touchHud = &m_input.GetTouchHud();
        if (m_pieWeapons.HasActiveWeapon()) {
            const auto& active = m_pieWeapons.GetActiveWeapon();
            uiCtx.ammoInMag = active.ammoInMag;
            uiCtx.magSize = active.config.ammo.magSize;
            uiCtx.reserveAmmo = active.reserveAmmo;
            uiCtx.weaponName = active.config.name.c_str();
            uiCtx.reloading = (m_pieWeapons.GetState() == fps::shooting::WeaponState::Reloading);
            uiCtx.reloadProgress = m_pieWeapons.GetStateProgress();
        }
        m_uiRenderer.Render(m_level.hudLayout, m_viewportWidth, m_viewportHeight, uiCtx);
        if (m_input.IsProfilerVisible()) {
            const auto& rs = m_renderer.GetLastFrameStats();
            const float fps = ImGui::GetIO().Framerate;
            fps::ui::ProfilerOverlayStats ps{};
            ps.fps = fps;
            ps.frameMs = (fps > 0.1f) ? (1000.0f / fps) : 0.0f;
            ps.submittedWorld = rs.submittedWorld;
            ps.culledWorld = rs.culledWorld;
            ps.shadowDrawCalls = rs.shadowDrawCalls;
            ps.worldDrawCalls = rs.worldDrawCalls;
            ps.viewmodelDrawCalls = rs.viewmodelDrawCalls;
            ps.vfxActive = m_vfx.GetTotalActiveCount();
            ps.vfxCapacity = m_vfx.GetTotalCapacity();
            ps.projActive = m_pieWeapons.GetBallistics().GetProjectiles().GetActiveCount();
            ps.projCapacity = m_pieWeapons.GetBallistics().GetProjectiles().GetCapacity();
            ps.audioVoicesActive = m_audio.GetActiveVoiceCount();
            ps.audioVoicesMax = fps::audio::AudioSystem::GetMaxVoices();
            ps.shadowsEnabled = m_renderer.IsShadowsEnabled();
            m_uiRenderer.RenderProfilerOverlay(m_viewportWidth, m_viewportHeight, ps);
        }
        m_uiRenderer.RenderScreenFade(m_viewportWidth, m_viewportHeight, m_screenEffects.GetFadeOverlayColor());
    } else {
        m_editorCamera.SetPerspective(70.0f, aspect, 0.1f, 300.0f);
        m_scene.SubmitDraws(m_renderer, m_level, nullptr, true, m_selectedEntityId, &m_materials);
        m_models.SubmitDraws(m_renderer, m_level, true, m_selectedEntityId, m_selectedModelNodeIndex, &m_materials, m_editorCamera.GetPosition(), m_enableLodPreview, m_showColliders);
        if (m_showNavOverlay && m_navMesh.IsBuilt()) {
            m_navMesh.SubmitDebugOverlay(m_renderer);
        }
        m_renderer.Flush(m_editorCamera, 60.0f);
    }

    fps::renderer::Framebuffer::Unbind();
}

void EditorApp::RenderMaterialPreview() {
    if (!m_matPreviewFbo.Resize(340, 240)) return;

    const fps::renderer::GpuMaterial* previewMat = nullptr;
    if (!m_activeMaterialPath.empty()) {
        previewMat = m_materials.GetOrLoad(m_activeMaterialPath);
    } else if (auto* e = FindSelectedEntity()) {
        if (!e->materialPath.empty()) {
            previewMat = m_materials.GetOrLoad(e->materialPath);
        }
    }

    m_matPreviewFbo.Bind();
    m_renderer.SetViewport(340, 240);
    m_renderer.BeginFrame();

    const float cp = std::cos(m_matPreviewPitch);
    const glm::vec3 camPos{
        std::sin(m_matPreviewYaw) * cp * m_matPreviewDist + m_matPreviewPan.x,
        std::sin(m_matPreviewPitch) * m_matPreviewDist + m_matPreviewPan.y,
        std::cos(m_matPreviewYaw) * cp * m_matPreviewDist
    };

    m_matPreviewCamera.SetPosition(camPos);
    // Aim toward pan target
    const glm::vec3 toTarget = glm::normalize(glm::vec3{m_matPreviewPan.x, m_matPreviewPan.y, 0.0f} - camPos);
    const float yaw = std::atan2(toTarget.x, -toTarget.z);
    const float pitch = std::asin(std::clamp(toTarget.y, -0.99f, 0.99f));
    m_matPreviewCamera.SetYawPitch(yaw, pitch);
    m_matPreviewCamera.SetPerspective(45.0f, 340.0f / 240.0f, 0.05f, 50.0f);

    const bool prevShadows = m_renderer.IsShadowsEnabled();
    m_renderer.SetShadowsEnabled(false);
    m_renderer.Submit({
        .mesh = (m_matPreviewShape == 0) ? &m_matPreviewSphere : &m_matPreviewCube,
        .texture = &m_matPreviewWhiteTex,
        .model = glm::mat4(1.0f),
        .tint = {1.0f, 1.0f, 1.0f, 1.0f},
        .material = previewMat,
        .boundingRadius = 5.0f
    });
    m_renderer.Flush(m_matPreviewCamera, 60.0f);
    m_renderer.SetShadowsEnabled(prevShadows);

    fps::renderer::Framebuffer::Unbind();
}

void EditorApp::DrawMainMenuBar() {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("Project")) {
            if (ImGui::MenuItem("Save Project & Active Scene", "Ctrl+S", false, m_projectOpen)) {
                SaveCurrentProject();
            }
            if (ImGui::MenuItem("Refresh Assets", nullptr, false, m_projectOpen)) {
                RefreshAssetDiscovery();
                SetStatus("Refreshed discovered textures, atlases, and 3D models.");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Close Project", nullptr, false, m_projectOpen)) {
                CloseProject();
            }
            ImGui::EndMenu();
        }

        if (m_projectOpen && ImGui::BeginMenu("Scene")) {
            if (ImGui::MenuItem("Reset to Empty Scene")) {
                if (m_inPie) ExitPie();
                m_level.entities.clear();
                m_navMesh.Destroy();
                m_selectedEntityId = 0;
                m_selectedModelNodeIndex = -1;
                SetStatus("Reset scene to Empty.");
            }
            if (ImGui::MenuItem("Reset to Minimal Arena")) {
                if (m_inPie) ExitPie();
                auto weapons = std::move(m_level.weapons);
                auto hud = std::move(m_level.hudLayout);
                m_level = fps::scene::CreateMinimalNewLevel();
                m_level.weapons = std::move(weapons);
                m_level.hudLayout = std::move(hud);
                m_navMesh.Destroy();
                m_selectedEntityId = m_level.entities.empty() ? 0 : m_level.entities[0].id;
                m_selectedModelNodeIndex = -1;
                SetStatus("Reset scene to Minimal Arena.");
            }
            if (ImGui::MenuItem("Reset to Default Firing Range")) {
                if (m_inPie) ExitPie();
                auto weapons = std::move(m_level.weapons);
                auto hud = std::move(m_level.hudLayout);
                m_level = fps::scene::CreateDefaultGrayboxLevel();
                m_level.weapons = std::move(weapons);
                m_level.hudLayout = std::move(hud);
                m_navMesh.Destroy();
                m_selectedEntityId = m_level.entities.empty() ? 0 : m_level.entities[0].id;
                m_selectedModelNodeIndex = -1;
                SetStatus("Reset scene to Default Firing Range.");
            }
            if (ImGui::MenuItem("Reload Scene from Disk")) {
                OpenSceneByIndex(m_activeSceneIndex);
                SetStatus("Reloaded scene from disk.");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Save Active Scene JSON")) SaveActiveScene();
            ImGui::EndMenu();
        }

        // Window management menu: open/close any editor window cleanly!
        if (m_projectOpen && ImGui::BeginMenu("Window")) {
            ImGui::MenuItem("3D Viewport",               nullptr, &m_showViewport);
            ImGui::MenuItem("Project & Scenes",          nullptr, &m_showProjectScenes);
            ImGui::MenuItem("Scene Hierarchy",           nullptr, &m_showHierarchy);
            ImGui::MenuItem("Entity Inspector",          nullptr, &m_showInspector);
            ImGui::Separator();
            ImGui::MenuItem("Material & Texture Editor", nullptr, &m_showMaterialEditor);
            ImGui::MenuItem("UI Layout Editor",          nullptr, &m_showUILayoutEditor);
            ImGui::MenuItem("Animation & Retargeting",   nullptr, &m_showAnimRetarget);
            ImGui::MenuItem("Live Weapon Tuner",         nullptr, &m_showWeaponTuner);
            ImGui::MenuItem("Navigation (NavMesh)",      nullptr, &m_showNavigation);
            ImGui::MenuItem("Asset Browser",             nullptr, &m_showAssetBrowser);
            ImGui::MenuItem("Asset & Level Packer",      nullptr, &m_showPacker);
            ImGui::Separator();
            if (ImGui::MenuItem("Core Workspace Layout")) {
                m_showViewport = m_showProjectScenes = m_showHierarchy = m_showInspector = m_showAssetBrowser = true;
                m_showWeaponTuner = m_showAnimRetarget = m_showMaterialEditor = m_showUILayoutEditor = m_showNavigation = m_showPacker = false;
            }
            if (ImGui::MenuItem("Show All Windows")) {
                m_showViewport = m_showProjectScenes = m_showHierarchy = m_showInspector = m_showAssetBrowser = true;
                m_showWeaponTuner = m_showAnimRetarget = m_showMaterialEditor = m_showUILayoutEditor = m_showNavigation = m_showPacker = true;
            }
            ImGui::EndMenu();
        }

        if (m_projectOpen) {
            ImGui::Separator();
            if (!m_inPie) {
                if (ImGui::Button("  Play (PIE)  ")) EnterPie();
            } else {
                if (ImGui::Button("  Stop PIE  ")) ExitPie();
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.3f, 0.95f, 0.5f, 1.0f),
                                   m_window.IsRelativeMouseMode() ? "[PIE ACTIVE - ESC for cursor]" : "[PIE PAUSED CURSOR]");
            }

            ImGui::Separator();
            if (ImGui::Button("Pack Binary")) {
                m_level.materials = m_materials.CollectLoadedAssets();
                m_level.packedNavMesh = m_navMesh.GetSerializedData();
                const auto profile = static_cast<fps::scene::PackTextureProfile>(m_packProfileIndex);
                if (fps::scene::PackBinaryArchive(m_packedArchivePath, m_level, profile, m_packIncludeLightmap)) {
                    SyncPackedToRuntimeIfPresent(m_packedArchivePath);
                    SetStatus(std::string("Packed binary archive v7: ") + m_packedArchivePath);
                }
            }
        }

        if (!m_statusMessage.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("%s", m_statusMessage.c_str());
        }

        ImGui::EndMainMenuBar();
    }
}

void EditorApp::DrawProjectHub() {
    ImGui::SetNextWindowSize(ImVec2(540, 320), ImGuiCond_FirstUseEver);
    ImGui::Begin("Project Hub");

    ImGui::Text("Open Existing Project");
    ImGui::InputText("Project JSON", m_openProjectPath, sizeof(m_openProjectPath));
    if (ImGui::Button("Open Project", ImVec2(160, 30))) {
        if (!OpenProject(m_openProjectPath)) {
            SetStatus("Failed to open project: " + std::string(m_openProjectPath));
        }
    }

    ImGui::Separator();
    ImGui::Text("Create New Project");
    ImGui::InputText("Project Name", m_newProjectName, sizeof(m_newProjectName));
    ImGui::InputText("Project Folder", m_newProjectDir, sizeof(m_newProjectDir));
    if (ImGui::Button("Create & Open Project", ImVec2(200, 30))) {
        auto proj = fps::scene::CreateDefaultProject(m_newProjectDir, m_newProjectName);
        if (fps::scene::SaveProjectJson(proj.projectFilePath, proj)) {
            OpenProject(proj.projectFilePath);
        }
    }

    ImGui::End();
}

void EditorApp::DrawProjectScenesPanel() {
    if (!ImGui::Begin("Project & Scenes", &m_showProjectScenes)) {
        ImGui::End();
        return;
    }

    ImGui::Text("Project: %s", m_project.name.c_str());
    if (ImGui::Button("Save Project")) SaveCurrentProject();
    ImGui::SameLine();
    if (ImGui::Button("Close Project")) {
        CloseProject();
        ImGui::End();
        return;
    }

    ImGui::Separator();
    ImGui::Text("Scenes Order (Build & Runtime Progression):");

    for (int i = 0; i < static_cast<int>(m_project.scenes.size()); ++i) {
        auto& s = m_project.scenes[i];
        ImGui::PushID(i);

        const bool isActive = (i == m_activeSceneIndex);
        const bool isStart = (i == m_project.startSceneIndex);
        char label[160];
        std::snprintf(label, sizeof(label), "%d. %s%s", i + 1, s.name.c_str(), isStart ? " [START]" : "");

        if (ImGui::Selectable(label, isActive, 0, ImVec2(170, 0))) {
            SaveActiveScene();
            OpenSceneByIndex(i);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Up") && i > 0) {
            std::swap(m_project.scenes[i], m_project.scenes[i - 1]);
            if (m_activeSceneIndex == i) m_activeSceneIndex = i - 1;
            else if (m_activeSceneIndex == i - 1) m_activeSceneIndex = i;
            if (m_project.startSceneIndex == i) m_project.startSceneIndex = i - 1;
            else if (m_project.startSceneIndex == i - 1) m_project.startSceneIndex = i;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Dn") && i + 1 < static_cast<int>(m_project.scenes.size())) {
            std::swap(m_project.scenes[i], m_project.scenes[i + 1]);
            if (m_activeSceneIndex == i) m_activeSceneIndex = i + 1;
            else if (m_activeSceneIndex == i + 1) m_activeSceneIndex = i;
            if (m_project.startSceneIndex == i) m_project.startSceneIndex = i + 1;
            else if (m_project.startSceneIndex == i + 1) m_project.startSceneIndex = i;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Start")) {
            m_project.startSceneIndex = i;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("X") && m_project.scenes.size() > 1) {
            m_project.scenes.erase(m_project.scenes.begin() + i);
            OpenSceneByIndex(std::min(m_activeSceneIndex, static_cast<int>(m_project.scenes.size()) - 1));
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }

    ImGui::Separator();
    ImGui::InputText("New Scene", m_newSceneName, sizeof(m_newSceneName));
    if (ImGui::Button("+ Add Scene")) {
        std::string sname = m_newSceneName[0] ? m_newSceneName : "NewScene";
        std::string safe = ToLowerStr(sname);
        std::replace(safe.begin(), safe.end(), ' ', '_');
        fps::scene::SceneEntry entry{
            sname,
            m_assetsRoot + "/Levels/" + safe + ".json",
            m_assetsRoot + "/Packed/" + safe + ".fpsbin"
        };
        m_project.scenes.push_back(entry);
        SaveActiveScene();
        OpenSceneByIndex(static_cast<int>(m_project.scenes.size()) - 1);
        SaveActiveScene();
        fps::scene::SaveProjectJson(m_project.projectFilePath, m_project);
    }

    ImGui::End();
}

void EditorApp::DrawViewportPanel() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (!ImGui::Begin("3D Viewport", &m_showViewport)) {
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    if (!m_inPie) {
        ImGui::SetCursorPos(ImVec2(8, 28));
        if (ImGui::RadioButton("Move (W)", m_gizmoOp == ImGuizmo::TRANSLATE)) m_gizmoOp = ImGuizmo::TRANSLATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Rot (E)", m_gizmoOp == ImGuizmo::ROTATE)) m_gizmoOp = ImGuizmo::ROTATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Scale (R)", m_gizmoOp == ImGuizmo::SCALE)) m_gizmoOp = ImGuizmo::SCALE;
        ImGui::SameLine();
        ImGui::Checkbox("Snap", &m_useSnap);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(60.0f);
        ImGui::DragFloat("##snap", &m_translateSnap, 0.05f, 0.05f, 5.0f, "%.2f");
        ImGui::SameLine();
        ImGui::Checkbox("LODs", &m_enableLodPreview);
        ImGui::SameLine();
        ImGui::Checkbox("Colliders", &m_showColliders);
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x > 16.0f && avail.y > 16.0f) {
        m_viewportWidth = static_cast<int>(avail.x);
        m_viewportHeight = static_cast<int>(avail.y);
    }

    const ImVec2 imgPos = ImGui::GetCursorScreenPos();
    const ImVec2 imgSize = ImVec2(static_cast<float>(m_viewportWidth), static_cast<float>(m_viewportHeight));

    ImGui::Image(
        static_cast<ImTextureID>(static_cast<uintptr_t>(m_viewportFbo.GetColorTextureId())),
        imgSize,
        ImVec2(0, 1),
        ImVec2(1, 0));

    m_viewportHovered = ImGui::IsItemHovered();

    if (m_inPie && m_viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !m_window.IsRelativeMouseMode()) {
        m_window.SetRelativeMouseMode(true);
    }

    if (!m_inPie) {
        if (auto* entity = FindSelectedEntity()) {
            DrawViewportSelectionOutline(imgPos, imgSize);

            ImGuizmo::SetOrthographic(false);
            ImGuizmo::SetDrawlist();
            ImGuizmo::SetRect(imgPos.x, imgPos.y, imgSize.x, imgSize.y);

            glm::mat4 view = m_editorCamera.GetViewMatrix();
            glm::mat4 proj = m_editorCamera.GetProjectionMatrix();
            glm::mat4 model = m_level.ComputeEntityWorldMatrix(*entity);

            float snapValues[3] = {m_translateSnap, m_translateSnap, m_translateSnap};
            if (m_gizmoOp == ImGuizmo::ROTATE) snapValues[0] = snapValues[1] = snapValues[2] = m_rotateSnap;
            else if (m_gizmoOp == ImGuizmo::SCALE) snapValues[0] = snapValues[1] = snapValues[2] = m_scaleSnap;

            if (ImGuizmo::Manipulate(
                    glm::value_ptr(view), glm::value_ptr(proj), m_gizmoOp, ImGuizmo::WORLD,
                    glm::value_ptr(model), nullptr, m_useSnap ? snapValues : nullptr)) {
                glm::mat4 localMat = model;
                if (entity->parentId != 0) {
                    if (const auto* parentEnt = m_level.FindEntityById(entity->parentId)) {
                        localMat = glm::inverse(m_level.ComputeEntityWorldMatrix(*parentEnt)) * model;
                    }
                }
                glm::vec3 tr, rt, sc;
                fps::scene::LevelEntity::DecomposeMatrixYXZ(localMat, tr, rt, sc);
                entity->position = tr;
                entity->rotationDeg = rt;
                entity->scale = sc;
            }
        }

        // Direct 3D Viewport Left-Click Selection (when not interacting with ImGuizmo or fly-cam)
        if (m_viewportHovered && !m_flyCamActive &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            !ImGuizmo::IsOver() && !ImGuizmo::IsUsing()) {
            PickEntityInViewport(imgPos, imgSize);
        }
    }

    ImGui::End();
    ImGui::PopStyleVar();
}

void EditorApp::DrawHierarchyPanel() {
    if (!ImGui::Begin("Scene Hierarchy", &m_showHierarchy)) {
        ImGui::End();
        return;
    }

    char levelNameBuf[128] = {};
    std::strncpy(levelNameBuf, m_level.name.c_str(), sizeof(levelNameBuf) - 1);
    if (ImGui::InputText("Scene Name", levelNameBuf, sizeof(levelNameBuf))) {
        m_level.name = levelNameBuf;
    }

    auto spawnEntity = [&](fps::scene::EntityType type, const char* baseName, glm::vec3 scale, glm::vec4 tint) {
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = std::string(baseName) + "_" + std::to_string(e.id);
        e.type = type;
        e.position = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * 4.5f;
        e.position.y = std::max(0.5f, e.position.y);
        e.scale = scale;
        e.tint = tint;
        e.textureIndex = (type == fps::scene::EntityType::StaticMesh) ? 2 : 0;
        m_selectedEntityId = e.id;
        m_level.entities.push_back(std::move(e));
    };

    if (ImGui::Button("+ Empty"))   spawnEntity(fps::scene::EntityType::Empty, "Empty", {1.0f, 1.0f, 1.0f}, {1, 1, 1, 1});
    ImGui::SameLine();
    if (ImGui::Button("+ Box"))     spawnEntity(fps::scene::EntityType::StaticMesh, "Block", {2.0f, 1.5f, 2.0f}, {1, 1, 1, 1});
    ImGui::SameLine();
    if (ImGui::Button("+ Enemy"))   spawnEntity(fps::scene::EntityType::EnemySpawn, "EnemySpawn", {0.8f, 1.8f, 0.8f}, {0.9f, 0.25f, 0.25f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ Cover"))   spawnEntity(fps::scene::EntityType::CoverNode, "CoverNode", {0.6f, 1.0f, 0.6f}, {0.2f, 0.7f, 0.95f, 1.0f});

    if (ImGui::Button("+ Player"))  spawnEntity(fps::scene::EntityType::PlayerSpawn, "PlayerSpawn", {0.8f, 1.8f, 0.8f}, {0.2f, 0.9f, 0.4f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ Ammo"))    spawnEntity(fps::scene::EntityType::AmmoPickup, "AmmoPickup", {0.7f, 0.5f, 0.7f}, {0.95f, 0.85f, 0.2f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ Trigger")) spawnEntity(fps::scene::EntityType::TriggerVolume, "Trigger", {3.0f, 2.5f, 3.0f}, {0.75f, 0.35f, 0.95f, 0.5f});

    if (!m_discoveredModels.empty() && ImGui::CollapsingHeader("Blender Scene Import / Re-Import")) {
        m_blenderImportModelIndex = std::clamp(m_blenderImportModelIndex, 0, static_cast<int>(m_discoveredModels.size()) - 1);
        if (ImGui::BeginCombo("Blender File", m_discoveredModels[m_blenderImportModelIndex].c_str())) {
            for (int mi = 0; mi < static_cast<int>(m_discoveredModels.size()); ++mi) {
                if (ImGui::Selectable(m_discoveredModels[mi].c_str(), mi == m_blenderImportModelIndex)) {
                    m_blenderImportModelIndex = mi;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::Checkbox("Extract Materials", &m_blenderImportOpts.extractMaterials);
        ImGui::SameLine();
        ImGui::Checkbox("Auto-Collide Visuals", &m_blenderImportOpts.autoCollideVisuals);
        ImGui::DragFloat("LOD0 -> LOD1 (m)", &m_blenderImportOpts.lod0MaxDist, 1.0f, 5.0f, 200.0f);
        ImGui::DragFloat("LOD1 -> LOD2 (m)", &m_blenderImportOpts.lod1MaxDist, 1.0f, 10.0f, 400.0f);
        if (ImGui::Button("Import / Re-Import from Blender", ImVec2(-1.0f, 28.0f))) {
            const std::string& mp = m_discoveredModels[m_blenderImportModelIndex];
            const auto rep = fps::scene::ImportBlenderScene(m_level, m_models, mp, "", m_assetsRoot, m_blenderImportOpts);
            if (rep.success) {
                m_selectedEntityId = rep.rootEntityId;
                RefreshAssetDiscovery();
                SetStatus("Imported Blender scene: " + std::to_string(rep.visualMeshes) + " meshes (" +
                          std::to_string(rep.lodMeshes) + " LODs), " + std::to_string(rep.colliders) +
                          " colliders, " + std::to_string(rep.triggers) + " triggers, " +
                          std::to_string(rep.spawns) + " spawns.");
            } else {
                SetStatus("Failed to import Blender scene: " + mp);
            }
        }
        ImGui::TextDisabled("Naming: COL_/UCX_ (Mesh Col), UBX_ (Box Col), TRG_<Scene>, SPAWN_PLAYER/ENEMY, COVER_, PICKUP_AMMO, _LOD0/1/2");
    }

    ImGui::Separator();

    // Hierarchical scene tree with inline enable/disable checkboxes + auto-expand/scroll to viewport selection
    std::vector<uint32_t> selectedAncestors;
    if (m_scrollHierarchyToSelected && m_selectedEntityId != 0) {
        uint32_t cur = m_selectedEntityId;
        for (int guard = 0; cur != 0 && guard < 32; ++guard) {
            const auto* ent = m_level.FindEntityById(cur);
            if (!ent || ent->parentId == 0) break;
            selectedAncestors.push_back(ent->parentId);
            cur = ent->parentId;
        }
    }

    auto hasChildren = [&](uint32_t id) -> bool {
        for (const auto& candidate : m_level.entities) {
            if (candidate.parentId == id) return true;
        }
        return false;
    };

    auto drawEntityTree = [&](auto&& self, uint32_t parentFilter, int depth) -> void {
        if (depth > 16) return;
        for (size_t i = 0; i < m_level.entities.size(); ++i) {
            auto& e = m_level.entities[i];
            if (parentFilter == 0) {
                if (e.parentId != 0 && m_level.FindEntityById(e.parentId) != nullptr) continue;
            } else {
                if (e.parentId != parentFilter) continue;
            }

            ImGui::PushID(static_cast<int>(e.id));
            ImGui::Checkbox("##en", &e.enabled);
            ImGui::SameLine();

            const bool selected = (e.id == m_selectedEntityId);
            const bool anyChild = hasChildren(e.id);

            if (anyChild && m_scrollHierarchyToSelected &&
                std::find(selectedAncestors.begin(), selectedAncestors.end(), e.id) != selectedAncestors.end()) {
                ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            }

            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (!anyChild) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            if (selected) flags |= ImGuiTreeNodeFlags_Selected;

            char label[192];
            if (e.modelSubMeshIndex >= 0) {
                std::snprintf(label, sizeof(label), "%s [Mesh #%d]", e.name.c_str(), e.modelSubMeshIndex);
            } else {
                std::snprintf(label, sizeof(label), "%s [%s]", e.name.c_str(), fps::scene::GetEntityTypeName(e.type));
            }

            if (!e.enabled) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.58f, 0.65f, 0.70f));
            const bool opened = ImGui::TreeNodeEx("##ent", flags, "%s", label);
            if (!e.enabled) ImGui::PopStyleColor();

            if (selected && m_scrollHierarchyToSelected) {
                ImGui::SetScrollHereY(0.5f);
                m_scrollHierarchyToSelected = false;
            }

            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
                if (m_selectedEntityId != e.id) {
                    SelectEntity(e.id, false);
                }
            }

            if (anyChild && opened) {
                self(self, e.id, depth + 1);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    };

    drawEntityTree(drawEntityTree, 0, 0);
    m_scrollHierarchyToSelected = false;

    ImGui::End();
}

void EditorApp::DrawInspectorPanel() {
    if (!ImGui::Begin("Entity Inspector", &m_showInspector)) {
        ImGui::End();
        return;
    }

    auto* e = FindSelectedEntity();
    if (!e) {
        ImGui::TextDisabled("Select an entity in Scene Hierarchy.");
        ImGui::End();
        return;
    }

    ImGui::Checkbox("Enabled", &e->enabled);
    ImGui::SameLine();
    char nameBuf[128] = {};
    std::strncpy(nameBuf, e->name.c_str(), sizeof(nameBuf) - 1);
    if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf))) e->name = nameBuf;

    const char* types[] = {"StaticMesh", "PlayerSpawn", "EnemySpawn", "CoverNode", "AmmoPickup", "TriggerVolume", "Empty"};
    int typeIdx = static_cast<int>(e->type);
    if (ImGui::Combo("Type", &typeIdx, types, 7)) e->type = static_cast<fps::scene::EntityType>(typeIdx);

    // Parent Entity selector (for hierarchical Empty / unpacked child meshes)
    const char* parentLabel = "<Root (None)>";
    if (e->parentId != 0) {
        if (const auto* pEnt = m_level.FindEntityById(e->parentId)) {
            parentLabel = pEnt->name.c_str();
        }
    }
    if (ImGui::BeginCombo("Parent", parentLabel)) {
        if (ImGui::Selectable("<Root (None)>", e->parentId == 0)) {
            e->parentId = 0;
        }
        for (const auto& cand : m_level.entities) {
            if (cand.id == e->id) continue;
            // Prevent cycles: skip if cand is a descendant of e
            bool isDescendant = false;
            uint32_t cur = cand.parentId;
            for (int guard = 0; cur != 0 && guard < 32; ++guard) {
                if (cur == e->id) { isDescendant = true; break; }
                const auto* p = m_level.FindEntityById(cur);
                cur = p ? p->parentId : 0;
            }
            if (isDescendant) continue;
            char pBuf[160];
            std::snprintf(pBuf, sizeof(pBuf), "%s##p%u", cand.name.c_str(), cand.id);
            if (ImGui::Selectable(pBuf, e->parentId == cand.id)) {
                e->parentId = cand.id;
            }
        }
        ImGui::EndCombo();
    }

    ImGui::DragFloat3("Position", glm::value_ptr(e->position), 0.1f);
    ImGui::DragFloat3("Rotation", glm::value_ptr(e->rotationDeg), 1.0f);
    ImGui::DragFloat3("Scale", glm::value_ptr(e->scale), 0.1f, 0.01f, 100.0f);

    if (e->type == fps::scene::EntityType::StaticMesh && e->modelPath.empty()) {
        const char* texNames[] = {"Floor Grid", "Wall Grid", "Accent Orange"};
        ImGui::Combo("Texture", &e->textureIndex, texNames, 3);
    } else if (e->type == fps::scene::EntityType::TriggerVolume) {
        char targetBuf[128] = {};
        std::strncpy(targetBuf, e->targetSceneName.c_str(), sizeof(targetBuf) - 1);
        if (ImGui::InputText("Target Scene (or 'next')", targetBuf, sizeof(targetBuf))) {
            e->targetSceneName = targetBuf;
        }
    }

    ImGui::ColorEdit4("Tint", glm::value_ptr(e->tint));

    // Physics Collider & Distance LOD Settings
    if (e->type == fps::scene::EntityType::StaticMesh) {
        ImGui::Separator();
        ImGui::Text("Physics Collider & LOD");
        const char* colModes[] = {"Auto", "None (Visual Only)", "Box Collider", "Mesh Triangles (Exact)"};
        int cmIdx = static_cast<int>(e->colliderMode);
        if (ImGui::Combo("Collider Mode", &cmIdx, colModes, 4)) {
            e->colliderMode = static_cast<fps::scene::ColliderMode>(cmIdx);
        }
        ImGui::Checkbox("Collider Only (Invisible in Game)", &e->colliderOnly);
        ImGui::DragInt("LOD Tier (-1 = Always)", &e->lodLevel, 0.1f, -1, 3);
        if (e->lodLevel >= 0) {
            ImGui::DragFloat("LOD Min Dist (m)", &e->lodMinDist, 0.5f, 0.0f, 500.0f);
            ImGui::DragFloat("LOD Max Dist (m)", &e->lodMaxDist, 0.5f, 0.0f, 1000.0f);
        }
    }

    // Individual Material Override (.mat.json) — works on Boxes, Full Models, and Unpacked Child Meshes!
    if (e->type == fps::scene::EntityType::StaticMesh || !e->modelPath.empty()) {
        ImGui::Separator();
        ImGui::Text("Material Assignment (.mat.json)");
        char matBuf[256] = {};
        std::strncpy(matBuf, e->materialPath.c_str(), sizeof(matBuf) - 1);
        if (ImGui::InputText("Material Path", matBuf, sizeof(matBuf))) {
            e->materialPath = matBuf;
        }
        const char* matPreview = e->materialPath.empty() ? "<Default / Mesh Material>" : e->materialPath.c_str();
        if (ImGui::BeginCombo("Pick Material", matPreview)) {
            if (ImGui::Selectable("<Default / Mesh Material>", e->materialPath.empty())) {
                e->materialPath.clear();
            }
            for (const auto& item : m_browserAssets) {
                if (item.category != "Materials") continue;
                if (ImGui::Selectable(item.relPath.c_str(), item.relPath == e->materialPath)) {
                    e->materialPath = item.relPath;
                    m_materials.GetOrLoad(e->materialPath);
                    SetStatus("Assigned material: " + item.relPath);
                }
            }
            ImGui::EndCombo();
        }
        if (!e->materialPath.empty()) {
            if (ImGui::SmallButton("Open in Material Editor")) {
                m_activeMaterialPath = e->materialPath;
                m_showMaterialEditor = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear Material")) {
                e->materialPath.clear();
            }
        }
    }

    ImGui::Separator();
    ImGui::Text("Custom 3D Model (.fbx / .gltf / .glb)");
    char modelBuf[256] = {};
    std::strncpy(modelBuf, e->modelPath.c_str(), sizeof(modelBuf) - 1);
    if (ImGui::InputText("Model Path", modelBuf, sizeof(modelBuf))) e->modelPath = modelBuf;

    if (!m_discoveredModels.empty()) {
        if (ImGui::BeginCombo("Pick Project Model", e->modelPath.empty() ? "<None>" : e->modelPath.c_str())) {
            if (ImGui::Selectable("<None>", e->modelPath.empty())) {
                e->modelPath.clear();
                e->nodeOverrides.clear();
                m_selectedModelNodeIndex = -1;
            }
            for (const auto& mp : m_discoveredModels) {
                if (ImGui::Selectable(mp.c_str(), mp == e->modelPath)) {
                    e->modelPath = mp;
                    e->scale = {1.0f, 1.0f, 1.0f};
                    e->nodeOverrides.clear();
                    m_selectedModelNodeIndex = -1;
                    m_models.GetOrLoad(e->modelPath, e->modelTexturePath);
                }
            }
            ImGui::EndCombo();
        }
    }

    if (!e->modelPath.empty()) {
        // Model Textures Path Override (Folder OR Direct Texture File for glTF/FBX)
        char texDirBuf[256] = {};
        std::strncpy(texDirBuf, e->modelTexturePath.c_str(), sizeof(texDirBuf) - 1);
        if (ImGui::InputText("Textures Path", texDirBuf, sizeof(texDirBuf))) {
            e->modelTexturePath = texDirBuf;
        }
        if (!m_discoveredTextureDirs.empty()) {
            const char* curDirLabel = e->modelTexturePath.empty() ? "<Auto (glTF relative / Assets/Textures)>" : e->modelTexturePath.c_str();
            if (ImGui::BeginCombo("Pick Textures Folder", curDirLabel)) {
                if (ImGui::Selectable("<Auto (glTF relative / Assets/Textures)>", e->modelTexturePath.empty())) {
                    e->modelTexturePath.clear();
                    m_models.Invalidate(e->modelPath, e->modelTexturePath);
                }
                for (const auto& td : m_discoveredTextureDirs) {
                    if (ImGui::Selectable(td.c_str(), td == e->modelTexturePath)) {
                        e->modelTexturePath = td;
                        m_models.Invalidate(e->modelPath, e->modelTexturePath);
                        m_models.GetOrLoad(e->modelPath, e->modelTexturePath);
                        SetStatus("Set model textures folder: " + td);
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (!m_discoveredTextures.empty()) {
            if (ImGui::BeginCombo("Or Pick Single Texture", e->modelTexturePath.empty() ? "<None>" : e->modelTexturePath.c_str())) {
                for (const auto& tp : m_discoveredTextures) {
                    if (ImGui::Selectable(tp.c_str(), tp == e->modelTexturePath)) {
                        e->modelTexturePath = tp;
                        m_models.Invalidate(e->modelPath, e->modelTexturePath);
                        m_models.GetOrLoad(e->modelPath, e->modelTexturePath);
                        SetStatus("Assigned direct texture: " + tp);
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (ImGui::SmallButton("Reload Model Textures")) {
            m_models.Invalidate(e->modelPath, e->modelTexturePath);
            m_models.GetOrLoad(e->modelPath, e->modelTexturePath);
            SetStatus("Reloaded textures for " + e->modelPath);
        }

        if (const auto* mdl = m_models.GetOrLoad(e->modelPath, e->modelTexturePath)) {
            const auto& nodes = mdl->GetNodes();
            const auto& subs = mdl->GetSubMeshes();
            int texturedCount = 0;
            for (const auto& s : subs) {
                if (s.hasTexture) ++texturedCount;
            }
            ImGui::TextDisabled("Nodes: %zu | Meshes: %zu | Bones: %zu | Clips: %zu",
                                nodes.size(), subs.size(), mdl->GetSkeleton().bones.size(), mdl->GetSkeleton().clips.size());
            const ImVec4 texStatusCol = (texturedCount > 0)
                ? ImVec4(0.35f, 0.92f, 0.55f, 1.0f)
                : ImVec4(1.0f, 0.78f, 0.30f, 1.0f);
            ImGui::TextColored(texStatusCol, "Textured Submeshes: %d / %zu", texturedCount, subs.size());

            if (e->modelSubMeshIndex >= 0 && e->modelSubMeshIndex < static_cast<int>(subs.size())) {
                ImGui::TextColored(ImVec4(0.35f, 0.85f, 1.0f, 1.0f),
                                   "SubMesh #%d: %s (Mat: %s)",
                                   e->modelSubMeshIndex,
                                   subs[e->modelSubMeshIndex].name.c_str(),
                                   subs[e->modelSubMeshIndex].materialName.c_str());
                if (ImGui::SmallButton("Restore Full Model")) {
                    e->modelSubMeshIndex = -1;
                }
            }

            // 1. Materials Used in Mesh Data + One-Click Extract All Materials
            const auto& meshMats = mdl->GetMaterials();
            if (!meshMats.empty()) {
                char matHdr[96];
                std::snprintf(matHdr, sizeof(matHdr), "Materials Used in Mesh (%zu)###mesh_mats", meshMats.size());
                if (ImGui::CollapsingHeader(matHdr, ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (ImGui::Button("Extract All Materials (.mat.json)", ImVec2(-1.0f, 26.0f))) {
                        const std::string modelStem = std::filesystem::path(e->modelPath).stem().string();
                        const std::string outDir = m_assetsRoot + "/Materials/" + modelStem;
                        const std::string projRoot = std::filesystem::path(m_assetsRoot).parent_path().generic_string();
                        std::vector<std::string> extractedPaths;
                        if (mdl->ExtractAllMaterials(outDir, projRoot, extractedPaths)) {
                            RefreshAssetDiscovery();
                            SetStatus("Extracted " + std::to_string(extractedPaths.size()) + " materials to " + outDir);
                        } else {
                            SetStatus("Failed to extract materials from mesh.");
                        }
                    }

                    ImGui::BeginChild("##mesh_mat_list", ImVec2(0, std::min(180.0f, 36.0f * static_cast<float>(meshMats.size()) + 12.0f)), true);
                    for (size_t mi = 0; mi < meshMats.size(); ++mi) {
                        const auto& slot = meshMats[mi];
                        ImGui::PushID(static_cast<int>(mi));
                        if (const auto* tex = mdl->GetTextureByIndex(slot.albedoTextureIndex); tex && tex->GetId() != 0) {
                            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->GetId())), ImVec2(24, 24));
                        } else {
                            ImGui::ColorButton("##col", ImVec4(slot.baseColor.r, slot.baseColor.g, slot.baseColor.b, 1.0f), 0, ImVec2(24, 24));
                        }
                        ImGui::SameLine();
                        const bool hasTex = (slot.albedoTextureIndex >= 0);
                        ImGui::Text("%s (%zu meshes)", slot.name.c_str(), slot.subMeshIndices.size());
                        ImGui::SameLine();
                        if (hasTex) {
                            ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.55f, 1.0f), "[TEX OK]");
                        } else {
                            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.30f, 1.0f), "[NO TEX]");
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Material: %s\nSource URI: %s\nResolved Albedo: %s\nMetallic: %.2f | Roughness: %.2f",
                                              slot.name.c_str(),
                                              slot.sourceTextureUri.empty() ? "<none>" : slot.sourceTextureUri.c_str(),
                                              slot.resolvedAlbedoPath.empty() ? "<unresolved>" : slot.resolvedAlbedoPath.c_str(),
                                              slot.metallic, slot.roughness);
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndChild();
                }
            }

            // 2. Unpack All Child Meshes into Editable Scene Entities
            if (e->modelSubMeshIndex < 0 && !subs.empty()) {
                if (ImGui::Button("Create Child Meshes in Scene (Unpack)", ImVec2(-1.0f, 28.0f))) {
                    // Extract materials first so every child mesh automatically gets its own editable .mat.json!
                    const std::string modelStem = std::filesystem::path(e->modelPath).stem().string();
                    const std::string outDir = m_assetsRoot + "/Materials/" + modelStem;
                    const std::string projRoot = std::filesystem::path(m_assetsRoot).parent_path().generic_string();
                    std::vector<std::string> extractedMatPaths;
                    mdl->ExtractAllMaterials(outDir, projRoot, extractedMatPaths);
                    RefreshAssetDiscovery();

                    // Copy parent info before mutating m_level.entities (which can reallocate!)
                    const uint32_t parentId = e->id;
                    const std::string origModelPath = e->modelPath;
                    const std::string origTexPath = e->modelTexturePath;
                    const int origClipIdx = e->animationClipIndex;
                    const glm::vec4 origTint = e->tint;

                    // Convert this entity into a clean Empty parent container
                    e->type = fps::scene::EntityType::Empty;
                    e->modelPath.clear();
                    e->modelSubMeshIndex = -1;
                    e->nodeOverrides.clear();

                    std::vector<fps::scene::LevelEntity> spawnedChildren;
                    uint32_t nextId = m_level.AllocateEntityId();

                    if (!nodes.empty()) {
                        // Compute each node's model-local transform relative to the root entity
                        std::vector<glm::mat4> nodeLocalWorld(nodes.size(), glm::mat4(1.0f));
                        for (size_t ni = 0; ni < nodes.size(); ++ni) {
                            const auto& nd = nodes[ni];
                            const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                                ? nodeLocalWorld[nd.parentIndex] : glm::mat4(1.0f);
                            nodeLocalWorld[ni] = pMat * nd.localMatrix;

                            for (int subIdx : nd.subMeshIndices) {
                                if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
                                const auto& sub = subs[subIdx];
                                fps::scene::LevelEntity child;
                                child.id = nextId++;
                                child.parentId = parentId;
                                child.enabled = true;
                                child.type = fps::scene::EntityType::StaticMesh;
                                child.name = (nd.subMeshIndices.size() > 1) ? (nd.name + "_" + sub.materialName) : nd.name;
                                child.modelPath = origModelPath;
                                child.modelTexturePath = origTexPath;
                                child.modelSubMeshIndex = subIdx;
                                child.animationClipIndex = origClipIdx;
                                child.tint = origTint;

                                if (sub.materialSlotIndex >= 0 &&
                                    sub.materialSlotIndex < static_cast<int>(extractedMatPaths.size()) &&
                                    !extractedMatPaths[sub.materialSlotIndex].empty()) {
                                    child.materialPath = extractedMatPaths[sub.materialSlotIndex];
                                }

                                if (!sub.isSkinned) {
                                    fps::scene::LevelEntity::DecomposeMatrixYXZ(
                                        nodeLocalWorld[ni], child.position, child.rotationDeg, child.scale);
                                }
                                spawnedChildren.push_back(std::move(child));
                            }
                        }
                    } else {
                        for (size_t si = 0; si < subs.size(); ++si) {
                            const auto& sub = subs[si];
                            fps::scene::LevelEntity child;
                            child.id = nextId++;
                            child.parentId = parentId;
                            child.enabled = true;
                            child.type = fps::scene::EntityType::StaticMesh;
                            child.name = !sub.name.empty() ? sub.name : ("SubMesh_" + std::to_string(si));
                            child.modelPath = origModelPath;
                            child.modelTexturePath = origTexPath;
                            child.modelSubMeshIndex = static_cast<int>(si);
                            child.animationClipIndex = origClipIdx;
                            child.tint = origTint;
                            if (sub.materialSlotIndex >= 0 &&
                                sub.materialSlotIndex < static_cast<int>(extractedMatPaths.size()) &&
                                !extractedMatPaths[sub.materialSlotIndex].empty()) {
                                child.materialPath = extractedMatPaths[sub.materialSlotIndex];
                            }
                            spawnedChildren.push_back(std::move(child));
                        }
                    }

                    const size_t createdCount = spawnedChildren.size();
                    for (auto& ch : spawnedChildren) {
                        m_level.entities.push_back(std::move(ch));
                    }
                    m_selectedModelNodeIndex = -1;
                    SetStatus("Created " + std::to_string(createdCount) + " editable child meshes in scene!");
                    ImGui::End();
                    return;
                }
            }

            if (!nodes.empty()) {
                char hdrLabel[96];
                std::snprintf(hdrLabel, sizeof(hdrLabel), "Model Child Hierarchy (%zu objects)###model_hier", nodes.size());
                if (ImGui::CollapsingHeader(hdrLabel, ImGuiTreeNodeFlags_DefaultOpen)) {
                    if (ImGui::SmallButton("Show All")) {
                        for (auto& ov : e->nodeOverrides) ov.visible = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Hide All")) {
                        for (int ni = 0; ni < static_cast<int>(nodes.size()); ++ni) {
                            if (nodes[ni].parentIndex < 0) {
                                e->GetOrCreateNodeOverride(ni).visible = false;
                            }
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Reset All")) {
                        e->nodeOverrides.clear();
                        m_selectedModelNodeIndex = -1;
                    }

                    ImGui::InputText("Filter Objects", m_modelNodeFilter, sizeof(m_modelNodeFilter));
                    const std::string filterLow = ToLowerStr(m_modelNodeFilter);

                    // Precompute filter match (true if node or any descendant matches)
                    std::vector<uint8_t> matches(nodes.size(), 1);
                    if (!filterLow.empty()) {
                        std::fill(matches.begin(), matches.end(), 0);
                        for (int ni = static_cast<int>(nodes.size()) - 1; ni >= 0; --ni) {
                            if (ToLowerStr(nodes[ni].name).find(filterLow) != std::string::npos) {
                                matches[ni] = 1;
                            }
                            if (matches[ni] && nodes[ni].parentIndex >= 0) {
                                matches[nodes[ni].parentIndex] = 1;
                            }
                        }
                    }

                    ImGui::BeginChild("##model_node_tree", ImVec2(0, 220), true);
                    auto drawNodeTree = [&](auto&& self, int nodeIdx) -> void {
                        if (nodeIdx < 0 || nodeIdx >= static_cast<int>(nodes.size())) return;
                        if (!matches[nodeIdx]) return;

                        const auto& node = nodes[nodeIdx];
                        const auto* ov = e->FindNodeOverride(nodeIdx);
                        bool vis = ov ? ov->visible : true;

                        ImGui::PushID(nodeIdx);
                        if (ImGui::Checkbox("##vis", &vis)) {
                            e->GetOrCreateNodeOverride(nodeIdx).visible = vis;
                        }
                        ImGui::SameLine();

                        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
                        if (node.children.empty()) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
                        if (m_selectedModelNodeIndex == nodeIdx) flags |= ImGuiTreeNodeFlags_Selected;
                        if (!filterLow.empty() && !node.children.empty()) flags |= ImGuiTreeNodeFlags_DefaultOpen;

                        char nodeLabel[192];
                        if (!node.subMeshIndices.empty()) {
                            std::snprintf(nodeLabel, sizeof(nodeLabel), "%s [%zu]", node.name.c_str(), node.subMeshIndices.size());
                        } else {
                            std::snprintf(nodeLabel, sizeof(nodeLabel), "%s", node.name.c_str());
                        }

                        if (!vis) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.58f, 0.65f, 0.75f));
                        const bool opened = ImGui::TreeNodeEx("##node", flags, "%s", nodeLabel);
                        if (!vis) ImGui::PopStyleColor();

                        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
                            m_selectedModelNodeIndex = (m_selectedModelNodeIndex == nodeIdx) ? -1 : nodeIdx;
                        }

                        if (!node.children.empty() && opened) {
                            for (int childIdx : node.children) {
                                self(self, childIdx);
                            }
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    };

                    for (int ni = 0; ni < static_cast<int>(nodes.size()); ++ni) {
                        if (nodes[ni].parentIndex < 0) {
                            drawNodeTree(drawNodeTree, ni);
                        }
                    }
                    ImGui::EndChild();

                    // Selected Child Node Editor
                    if (m_selectedModelNodeIndex >= 0 && m_selectedModelNodeIndex < static_cast<int>(nodes.size())) {
                        const auto& selNode = nodes[m_selectedModelNodeIndex];
                        ImGui::Separator();
                        ImGui::Text("Child: %s", selNode.name.c_str());
                        if (selNode.parentIndex >= 0 && selNode.parentIndex < static_cast<int>(nodes.size())) {
                            ImGui::TextDisabled("Parent: %s | Meshes: %zu",
                                                nodes[selNode.parentIndex].name.c_str(), selNode.subMeshIndices.size());
                        } else {
                            ImGui::TextDisabled("Root Node | Meshes: %zu", selNode.subMeshIndices.size());
                        }
                        if (!selNode.subMeshIndices.empty()) {
                            const int firstSub = selNode.subMeshIndices[0];
                            if (firstSub >= 0 && firstSub < static_cast<int>(subs.size()) && !subs[firstSub].sourceTextureUri.empty()) {
                                ImGui::TextDisabled("Tex URI: %s [%s]",
                                                    subs[firstSub].sourceTextureUri.c_str(),
                                                    subs[firstSub].hasTexture ? "OK" : "MISSING");
                            }
                        }

                        const auto* curOv = e->FindNodeOverride(m_selectedModelNodeIndex);
                        bool childVis = curOv ? curOv->visible : true;
                        glm::vec3 posOff = curOv ? curOv->positionOffset : glm::vec3{0.0f};
                        glm::vec3 rotOff = curOv ? curOv->rotationOffsetDeg : glm::vec3{0.0f};
                        glm::vec3 sclMul = curOv ? curOv->scaleMultiplier : glm::vec3{1.0f};

                        bool changed = false;
                        if (ImGui::Checkbox("Child Visible", &childVis)) changed = true;
                        if (ImGui::DragFloat3("Local Pos Offset", glm::value_ptr(posOff), 0.05f)) changed = true;
                        if (ImGui::DragFloat3("Local Rot Offset", glm::value_ptr(rotOff), 1.0f)) changed = true;
                        if (ImGui::DragFloat3("Local Scale Mult", glm::value_ptr(sclMul), 0.05f, 0.01f, 50.0f)) changed = true;

                        if (changed) {
                            auto& ov = e->GetOrCreateNodeOverride(m_selectedModelNodeIndex);
                            ov.visible = childVis;
                            ov.positionOffset = posOff;
                            ov.rotationOffsetDeg = rotOff;
                            ov.scaleMultiplier = sclMul;
                        }

                        if (ImGui::SmallButton("Reset Child")) {
                            const int targetIdx = m_selectedModelNodeIndex;
                            e->nodeOverrides.erase(
                                std::remove_if(e->nodeOverrides.begin(), e->nodeOverrides.end(),
                                               [targetIdx](const auto& item) { return item.nodeIndex == targetIdx; }),
                                e->nodeOverrides.end());
                        }
                    }
                }
            }
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), "Failed to load model from path.");
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Duplicate")) {
        fps::scene::LevelEntity copy = *e;
        copy.id = m_level.AllocateEntityId();
        copy.name += "_copy";
        copy.position.x += 1.5f;
        m_selectedEntityId = copy.id;
        m_level.entities.push_back(std::move(copy));
    }
    ImGui::SameLine();
    if (ImGui::Button("Focus (F)")) {
        FocusSelectedEntity();
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete (+Children)")) {
        DeleteEntityRecursive(e->id);
    }

    ImGui::End();
}

void EditorApp::DrawWeaponTunerPanel() {
    if (!ImGui::Begin("Live Weapon Tuner", &m_showWeaponTuner)) {
        ImGui::End();
        return;
    }

    // Create New Weapon (e.g. AK-47)
    if (ImGui::CollapsingHeader("Create New Weapon")) {
        ImGui::InputText("New Weapon ID", m_newWeaponId, sizeof(m_newWeaponId));
        ImGui::InputText("New Weapon Name", m_newWeaponName, sizeof(m_newWeaponName));
        if (ImGui::Button("+ Create Weapon JSON", ImVec2(-1.0f, 26.0f))) {
            std::string wid = m_newWeaponId;
            if (!wid.empty()) {
                fps::shooting::WeaponConfig nw{};
                nw.id = wid;
                nw.name = (m_newWeaponName[0] != '\0') ? m_newWeaponName : wid;
                nw.fireMode = fps::shooting::FireMode::Auto;
                nw.ballistics.damage = 34.0f;
                nw.ballistics.rpm = 600.0f;
                nw.ammo.magSize = 30;
                const std::string outPath = m_assetsRoot + "/Weapons/" + wid + ".json";
                if (fps::shooting::SaveWeaponConfigToFile(outPath, nw)) {
                    m_level.weapons.push_back(nw);
                    m_selectedWeaponIndex = static_cast<int>(m_level.weapons.size()) - 1;
                    if (m_inPie) {
                        m_pieWeapons.AddWeapon(nw);
                        m_pieWeapons.EquipSlot(m_selectedWeaponIndex, false);
                    }
                    RefreshAssetDiscovery();
                    SetStatus("Created weapon: " + outPath);
                }
            }
        }
    }

    if (m_level.weapons.empty()) {
        ImGui::TextDisabled("No weapon configs loaded.");
        ImGui::End();
        return;
    }

    m_selectedWeaponIndex = std::clamp(m_selectedWeaponIndex, 0, static_cast<int>(m_level.weapons.size()) - 1);
    if (ImGui::BeginCombo("Weapon", m_level.weapons[m_selectedWeaponIndex].name.c_str())) {
        for (int i = 0; i < static_cast<int>(m_level.weapons.size()); ++i) {
            char slotLbl[128];
            std::snprintf(slotLbl, sizeof(slotLbl), "[%d] %s##w%d", i + 1, m_level.weapons[i].name.c_str(), i);
            if (ImGui::Selectable(slotLbl, i == m_selectedWeaponIndex)) {
                m_selectedWeaponIndex = i;
                if (m_inPie) m_pieWeapons.EquipSlot(i, false);
            }
        }
        ImGui::EndCombo();
    }

    auto& w = m_level.weapons[m_selectedWeaponIndex];
    ImGui::TextDisabled("ID: %s | Slot %d %s", w.id.c_str(), m_selectedWeaponIndex + 1, m_inPie ? "(LIVE IN PIE)" : "");

    // Custom 3D Viewmodel (.fbx / .gltf / .glb) + Animation Clip Mapping
    if (ImGui::CollapsingHeader("Custom 3D Viewmodel (.fbx / .gltf)", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& vm = w.viewmodel;
        char vmPathBuf[256] = {};
        std::strncpy(vmPathBuf, vm.modelPath.c_str(), sizeof(vmPathBuf) - 1);
        if (ImGui::InputText("Model Path##vm", vmPathBuf, sizeof(vmPathBuf))) {
            vm.modelPath = vmPathBuf;
        }
        if (!m_discoveredModels.empty()) {
            const char* preview = vm.modelPath.empty() ? "<Procedural Graybox>" : vm.modelPath.c_str();
            if (ImGui::BeginCombo("Pick Weapon Model", preview)) {
                if (ImGui::Selectable("<Procedural Graybox>", vm.modelPath.empty())) {
                    vm.modelPath.clear();
                }
                for (const auto& mp : m_discoveredModels) {
                    if (ImGui::Selectable(mp.c_str(), mp == vm.modelPath)) {
                        vm.modelPath = mp;
                        m_models.GetOrLoad(vm.modelPath, vm.textureDir);
                        SetStatus("Assigned FPS viewmodel: " + mp);
                    }
                }
                ImGui::EndCombo();
            }
        }

        if (!vm.modelPath.empty()) {
            const char* matPrev = vm.materialPath.empty() ? "<Model Default Material>" : vm.materialPath.c_str();
            if (ImGui::BeginCombo("Material Override##vm", matPrev)) {
                if (ImGui::Selectable("<Model Default Material>", vm.materialPath.empty())) {
                    vm.materialPath.clear();
                }
                for (const auto& item : m_browserAssets) {
                    if (item.category != "Materials") continue;
                    if (ImGui::Selectable(item.relPath.c_str(), item.relPath == vm.materialPath)) {
                        vm.materialPath = item.relPath;
                        m_materials.GetOrLoad(vm.materialPath);
                    }
                }
                ImGui::EndCombo();
            }

            if (!m_discoveredTextureDirs.empty()) {
                const char* tdPrev = vm.textureDir.empty() ? "<Auto>" : vm.textureDir.c_str();
                if (ImGui::BeginCombo("Textures Folder##vm", tdPrev)) {
                    if (ImGui::Selectable("<Auto>", vm.textureDir.empty())) {
                        vm.textureDir.clear();
                        m_models.Invalidate(vm.modelPath, vm.textureDir);
                    }
                    for (const auto& td : m_discoveredTextureDirs) {
                        if (ImGui::Selectable(td.c_str(), td == vm.textureDir)) {
                            vm.textureDir = td;
                            m_models.Invalidate(vm.modelPath, vm.textureDir);
                            m_models.GetOrLoad(vm.modelPath, vm.textureDir);
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            ImGui::DragFloat3("Hip Offset", glm::value_ptr(w.handling.viewmodelOffset), 0.005f, -2.0f, 2.0f);
            ImGui::DragFloat3("ADS Offset", glm::value_ptr(vm.adsOffset), 0.005f, -2.0f, 2.0f);
            ImGui::DragFloat3("Rotation (deg)", glm::value_ptr(vm.rotationDeg), 1.0f, -360.0f, 360.0f);
            ImGui::DragFloat("Scale##vm", &vm.scale, 0.01f, 0.005f, 20.0f);

            if (const auto* mdl = m_models.GetOrLoad(vm.modelPath, vm.textureDir)) {
                const auto& skel = mdl->GetSkeleton();
                ImGui::TextDisabled("Meshes: %zu | Bones: %zu | Clips: %zu",
                                    mdl->GetSubMeshes().size(), skel.bones.size(), skel.clips.size());

                if (!skel.clips.empty()) {
                    auto clipPicker = [&](const char* label, int& clipIdx) {
                        const char* curName = (clipIdx >= 0 && clipIdx < static_cast<int>(skel.clips.size()))
                            ? skel.clips[clipIdx].name.c_str() : "<None / Procedural>";
                        if (ImGui::BeginCombo(label, curName)) {
                            if (ImGui::Selectable("<None / Procedural>", clipIdx < 0)) clipIdx = -1;
                            for (int ci = 0; ci < static_cast<int>(skel.clips.size()); ++ci) {
                                char cBuf[128];
                                std::snprintf(cBuf, sizeof(cBuf), "[%d] %s (%.2fs)", ci, skel.clips[ci].name.c_str(), skel.clips[ci].duration);
                                if (ImGui::Selectable(cBuf, clipIdx == ci)) clipIdx = ci;
                            }
                            ImGui::EndCombo();
                        }
                    };
                    clipPicker("Idle Clip", vm.idleClipIndex);
                    clipPicker("Fire Clip", vm.fireClipIndex);
                    clipPicker("Reload Clip", vm.reloadClipIndex);
                    clipPicker("Equip Clip", vm.equipClipIndex);
                    ImGui::SliderFloat("Anim Speed", &vm.animSpeed, 0.1f, 3.0f);
                }
            }
        }
    }

    if (ImGui::CollapsingHeader("Ballistics")) {
        const char* fireModes[] = {"Semi", "Auto"};
        int fm = static_cast<int>(w.fireMode);
        if (ImGui::Combo("Fire Mode", &fm, fireModes, 2)) w.fireMode = static_cast<fps::shooting::FireMode>(fm);

        const char* ballTypes[] = {"Hitscan", "Projectile"};
        int bt = static_cast<int>(w.ballistics.type);
        if (ImGui::Combo("Ballistics Type", &bt, ballTypes, 2)) w.ballistics.type = static_cast<fps::shooting::BallisticType>(bt);

        ImGui::DragFloat("Damage", &w.ballistics.damage, 0.5f, 1.0f, 300.0f);
        ImGui::DragFloat("Headshot Mult", &w.ballistics.headshotMultiplier, 0.05f, 1.0f, 5.0f);
        ImGui::DragFloat("RPM", &w.ballistics.rpm, 5.0f, 20.0f, 1500.0f);
    }

    if (ImGui::CollapsingHeader("Recoil & Spread")) {
        ImGui::SliderFloat("Pitch Kick (deg)", &w.recoil.pitchKick, 0.0f, 10.0f);
        ImGui::DragFloat2("Yaw Kick Range", glm::value_ptr(w.recoil.yawKickRange), 0.02f, -5.0f, 5.0f);
        ImGui::SliderFloat("Recovery Speed", &w.recoil.recoverySpeed, 1.0f, 30.0f);
        ImGui::SliderFloat("Hip Spread (deg)", &w.recoil.hipSpreadDeg, 0.0f, 10.0f);
        ImGui::SliderFloat("ADS Spread (deg)", &w.recoil.adsSpreadDeg, 0.0f, 5.0f);
        ImGui::SliderFloat("Bloom Per Shot", &w.recoil.bloomPerShot, 0.0f, 3.0f);
    }

    if (ImGui::CollapsingHeader("Ammo & Handling")) {
        ImGui::InputInt("Mag Size", &w.ammo.magSize);
        w.ammo.magSize = std::max(w.ammo.magSize, 1);
        ImGui::DragFloat("ADS Time (s)", &w.handling.adsTimeSec, 0.01f, 0.05f, 1.0f);
        ImGui::SliderFloat("ADS FOV", &w.handling.adsFov, 15.0f, 75.0f);
        ImGui::DragFloat3("Viewmodel Offset", glm::value_ptr(w.handling.viewmodelOffset), 0.005f, -1.0f, 1.0f);
    }

    // Live-sync any Weapon Tuner edits into active PIE weapon immediately!
    if (m_inPie) {
        if (auto* liveCfg = m_pieWeapons.GetMutableWeaponConfig(m_selectedWeaponIndex)) {
            *liveCfg = w;
        }
    }

    ImGui::Separator();
    if (ImGui::Button("Save Weapon JSON to Disk", ImVec2(-1.0f, 28.0f))) {
        const std::string outPath = m_assetsRoot + "/Weapons/" + w.id + ".json";
        if (fps::shooting::SaveWeaponConfigToFile(outPath, w)) {
            SetStatus("Saved weapon config: " + outPath);
        }
    }

    ImGui::End();
}

void EditorApp::DrawAnimRetargetPanel() {
    if (!ImGui::Begin("Animation & Retargeting", &m_showAnimRetarget)) {
        ImGui::End();
        return;
    }

    auto* entity = FindSelectedEntity();
    if (!entity || entity->modelPath.empty()) {
        ImGui::TextDisabled("Select an entity with a loaded .fbx / .gltf / .glb model.");
        ImGui::End();
        return;
    }

    auto* dstModel = m_models.GetOrLoadMutable(entity->modelPath);
    if (!dstModel || !dstModel->HasSkinning()) {
        ImGui::TextDisabled("Selected model has no skeleton/skinning data.");
        ImGui::End();
        return;
    }

    auto& dstSkel = dstModel->GetMutableSkeleton();
    if (m_mappedDstModelPath != entity->modelPath) {
        m_mappedDstModelPath = entity->modelPath;
        m_dstRigMap.AutoMap(dstSkel);
    }

    if (ImGui::CollapsingHeader("Blending & State Machine", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (auto* anim = m_models.GetAnimator(entity->id)) {
            bool useSm = anim->IsUsingStateMachine();
            if (ImGui::Checkbox("Use Animation State Machine", &useSm)) anim->SetUseStateMachine(useSm);

            if (!useSm) {
                ImGui::SliderFloat("Cross-Fade (s)", &m_crossFadeSec, 0.02f, 1.5f);
                for (int ci = 0; ci < static_cast<int>(dstSkel.clips.size()); ++ci) {
                    if (ci > 0) ImGui::SameLine();
                    char btn[96];
                    std::snprintf(btn, sizeof(btn), "Fade -> %s##cf%d", dstSkel.clips[ci].name.c_str(), ci);
                    if (ImGui::Button(btn)) {
                        entity->animationClipIndex = ci;
                        anim->CrossFade(ci, m_crossFadeSec, true);
                    }
                }
            } else {
                auto params = anim->GetAnimParams();
                bool changed = false;
                changed |= ImGui::SliderFloat("Speed", &params.speed, 0.0f, 1.0f);
                changed |= ImGui::Checkbox("Grounded", &params.grounded);
                ImGui::SameLine();
                changed |= ImGui::Checkbox("Firing", &params.firing);
                ImGui::SameLine();
                changed |= ImGui::Checkbox("Reloading", &params.reloading);
                if (changed) anim->SetAnimParams(params);

                const char* maskLabel = (m_upperMaskBoneIndex >= 0 && m_upperMaskBoneIndex < static_cast<int>(dstSkel.bones.size()))
                    ? dstSkel.bones[m_upperMaskBoneIndex].name.c_str() : "<None>";
                if (ImGui::BeginCombo("Upper-Body Mask Bone", maskLabel)) {
                    if (ImGui::Selectable("<None>", m_upperMaskBoneIndex < 0)) {
                        m_upperMaskBoneIndex = -1;
                        anim->GetStateMachine().ClearUpperBodyMask();
                    }
                    for (int bi = 0; bi < static_cast<int>(dstSkel.bones.size()); ++bi) {
                        if (ImGui::Selectable(dstSkel.bones[bi].name.c_str(), bi == m_upperMaskBoneIndex)) {
                            m_upperMaskBoneIndex = bi;
                            anim->GetStateMachine().SetUpperBodyMask(dstSkel, bi);
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::Text("State: %s", fps::assets::GetAnimStateName(anim->GetStateMachine().GetCurrentState()));
            }
        }
    }

    if (ImGui::CollapsingHeader("Animation Retargeting", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::InputText("Source Anim Model", m_retargetSrcPath, sizeof(m_retargetSrcPath));
        const auto* srcModel = m_models.GetOrLoad(m_retargetSrcPath);
        if (ImGui::Button("Auto-Map Source & Target")) {
            if (srcModel && srcModel->HasSkinning()) m_srcRigMap.AutoMap(srcModel->GetSkeleton());
            m_dstRigMap.AutoMap(dstSkel);
        }

        if (srcModel && srcModel->HasSkinning()) {
            const auto& srcSkel = srcModel->GetSkeleton();
            if (m_srcRigMap.CountMapped() == 0) m_srcRigMap.AutoMap(srcSkel);
            if (!srcSkel.clips.empty()) {
                m_retargetSrcClipIndex = std::clamp(m_retargetSrcClipIndex, 0, static_cast<int>(srcSkel.clips.size()) - 1);
                if (ImGui::BeginCombo("Source Clip", srcSkel.clips[m_retargetSrcClipIndex].name.c_str())) {
                    for (int ci = 0; ci < static_cast<int>(srcSkel.clips.size()); ++ci) {
                        if (ImGui::Selectable(srcSkel.clips[ci].name.c_str(), ci == m_retargetSrcClipIndex)) {
                            m_retargetSrcClipIndex = ci;
                        }
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::Button("Retarget Clip -> Target Model", ImVec2(-1.0f, 30.0f))) {
                    fps::assets::AnimationClip retargeted;
                    if (fps::assets::AnimationRetargeter::RetargetClip(
                            srcSkel, m_srcRigMap, dstSkel, m_dstRigMap, m_retargetSrcClipIndex, retargeted)) {
                        const int newClipIdx = static_cast<int>(dstSkel.clips.size());
                        dstSkel.clips.push_back(std::move(retargeted));
                        entity->animationClipIndex = newClipIdx;
                        if (auto* anim = m_models.GetAnimator(entity->id)) anim->CrossFade(newClipIdx, m_crossFadeSec, true);
                        SetStatus("Retargeted clip added and playing!");
                    }
                }
            }
        }
    }

    ImGui::End();
}

void EditorApp::DrawMaterialEditorPanel() {
    ImGui::SetNextWindowSize(ImVec2(860.0f, 600.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Material & Texture Editor", &m_showMaterialEditor)) {
        ImGui::End();
        return;
    }

    auto* entity = FindSelectedEntity();
    if (m_activeMaterialPath.empty() && entity && !entity->materialPath.empty()) {
        m_activeMaterialPath = entity->materialPath;
    }

    int matCount = 0;
    for (const auto& item : m_browserAssets) {
        if (item.category == "Materials") ++matCount;
    }

    // Left Sidebar: All Project Materials List + Create New Material
    const float sidebarW = 260.0f;
    ImGui::BeginChild("##MatEditorSidebar", ImVec2(sidebarW, 0.0f), true);
    ImGui::Text("Project Materials (%d)", matCount);
    ImGui::SameLine();
    if (ImGui::SmallButton("Refresh##mats")) {
        RefreshAssetDiscovery();
    }

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##MatFilter", "Search materials...", m_materialFilter, sizeof(m_materialFilter));
    if (ImGui::Button("Merge Duplicate Materials", ImVec2(-1.0f, 24.0f))) {
        MergeDuplicateMaterials();
    }

    const std::string filterLow = ToLowerStr(m_materialFilter);
    const float createBoxH = 92.0f;
    ImGui::BeginChild("##all_materials_list", ImVec2(0.0f, -createBoxH), true);
    for (const auto& item : m_browserAssets) {
        if (item.category != "Materials") continue;
        if (!filterLow.empty() &&
            ToLowerStr(item.name).find(filterLow) == std::string::npos &&
            ToLowerStr(item.relPath).find(filterLow) == std::string::npos) {
            continue;
        }

        const bool isSelected = (item.relPath == m_activeMaterialPath);
        if (ImGui::Selectable(item.name.c_str(), isSelected)) {
            m_activeMaterialPath = item.relPath;
            m_materials.GetOrLoad(m_activeMaterialPath);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", item.relPath.c_str());
        }
    }
    ImGui::EndChild();

    ImGui::Separator();
    ImGui::TextDisabled("Create New Material");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputText("##NewMatPath", m_newMaterialPath, sizeof(m_newMaterialPath));
    if (ImGui::Button("+ Create Material", ImVec2(-1.0f, 24.0f))) {
        fps::renderer::MaterialAsset fresh{};
        fresh.id = std::filesystem::path(m_newMaterialPath).stem().string();
        fresh.name = fresh.id;
        fresh.albedoPath = "Assets/Textures/metal_albedo.png";
        fresh.normalPath = "Assets/Textures/metal_normal.png";
        fresh.metallic = 0.65f;
        fresh.roughness = 0.35f;
        const std::string fullSavePath = (std::string(m_newMaterialPath).find("Assets/") == 0)
            ? (m_assetsRoot + std::string(m_newMaterialPath).substr(6)) : std::string(m_newMaterialPath);
        if (fps::renderer::SaveMaterialJson(fullSavePath, fresh)) {
            m_activeMaterialPath = m_newMaterialPath;
            if (entity) entity->materialPath = m_newMaterialPath;
            m_materials.RegisterFromAsset(m_newMaterialPath, fresh);
            RefreshAssetDiscovery();
            SetStatus(std::string("Created material: ") + m_newMaterialPath);
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right Main Pane: 3D Material Preview + Entity Assignment + PBR Inspector
    ImGui::BeginChild("##MatEditorMain", ImVec2(0.0f, 0.0f), true);

    ImGui::Text("3D Material Preview (LMB: Orbit | RMB/MMB: Pan | Wheel: Zoom)");
    if (ImGui::RadioButton("Sphere", m_matPreviewShape == 0)) m_matPreviewShape = 0;
    ImGui::SameLine();
    if (ImGui::RadioButton("Cube", m_matPreviewShape == 1)) m_matPreviewShape = 1;
    ImGui::SameLine();
    if (ImGui::SmallButton("Zoom +")) m_matPreviewDist = std::max(1.2f, m_matPreviewDist - 0.35f);
    ImGui::SameLine();
    if (ImGui::SmallButton("Zoom -")) m_matPreviewDist = std::min(7.0f, m_matPreviewDist + 0.35f);
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset View")) {
        m_matPreviewYaw = 0.55f;
        m_matPreviewPitch = 0.30f;
        m_matPreviewDist = 2.8f;
        m_matPreviewPan = {0.0f, 0.0f};
    }

    const ImVec2 previewPos = ImGui::GetCursorScreenPos();
    const ImVec2 previewSize(340.0f, 220.0f);
    ImGui::Image(
        static_cast<ImTextureID>(static_cast<uintptr_t>(m_matPreviewFbo.GetColorTextureId())),
        previewSize,
        ImVec2(0, 1),
        ImVec2(1, 0));

    // Overlay InvisibleButton so LMB orbit / RMB pan are cleanly captured without dragging the window
    ImGui::SetCursorScreenPos(previewPos);
    ImGui::InvisibleButton("##MatPreviewCanvas", previewSize,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    if (ImGui::IsItemHovered()) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (std::abs(wheel) > 0.01f) {
            m_matPreviewDist = std::clamp(m_matPreviewDist - wheel * 0.28f, 1.15f, 8.0f);
        }
    }
    if (ImGui::IsItemActive()) {
        const ImVec2 d = ImGui::GetIO().MouseDelta;
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            m_matPreviewYaw -= d.x * 0.012f;
            m_matPreviewPitch = std::clamp(m_matPreviewPitch + d.y * 0.012f, -1.35f, 1.35f);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            m_matPreviewPan.x -= d.x * 0.005f * m_matPreviewDist;
            m_matPreviewPan.y += d.y * 0.005f * m_matPreviewDist;
        }
    }

    if (entity) {
        ImGui::Separator();
        ImGui::TextDisabled("Selected Entity: %s", entity->name.c_str());
        if (!m_activeMaterialPath.empty() && ImGui::Button("Assign Active Material to Selected Entity")) {
            entity->materialPath = m_activeMaterialPath;
            m_materials.GetOrLoad(entity->materialPath);
            SetStatus("Assigned " + m_activeMaterialPath + " to " + entity->name);
        }
        if (!entity->materialPath.empty()) {
            ImGui::SameLine();
            if (ImGui::Button("Clear Entity Material")) {
                entity->materialPath.clear();
            }
        }
    }

    if (m_activeMaterialPath.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("Select a material from the left sidebar or create a new one.");
        ImGui::EndChild();
        ImGui::End();
        return;
    }

    ImGui::Separator();
    ImGui::Text("Editing: %s", m_activeMaterialPath.c_str());

    auto* gpuMat = m_materials.GetOrLoadMutable(m_activeMaterialPath);
    if (!gpuMat) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), "Could not load material JSON.");
        ImGui::EndChild();
        ImGui::End();
        return;
    }

    auto& ma = gpuMat->asset;
    ImGui::ColorEdit4("Base Color", glm::value_ptr(ma.baseColor));
    ImGui::SliderFloat("Metallic", &ma.metallic, 0.0f, 1.0f);
    ImGui::SliderFloat("Roughness", &ma.roughness, 0.08f, 1.0f);
    ImGui::DragFloat2("UV Tiling", glm::value_ptr(ma.uvTiling), 0.05f, 0.1f, 32.0f);
    ImGui::ColorEdit3("Emissive Color", glm::value_ptr(ma.emissiveColor));

    const char* alphaModes[] = {"Opaque", "Cutout (Alpha Test)", "Blend (Transparent)"};
    int alphaIdx = static_cast<int>(ma.alphaMode);
    if (ImGui::Combo("Alpha Mode", &alphaIdx, alphaModes, 3)) {
        ma.alphaMode = static_cast<fps::renderer::AlphaMode>(alphaIdx);
    }
    if (ma.alphaMode == fps::renderer::AlphaMode::Cutout) {
        ImGui::SliderFloat("Alpha Cutoff", &ma.alphaCutoff, 0.01f, 0.99f, "%.2f");
    }

    auto drawTexSlot = [&](const char* label, std::string& pathStr, const fps::renderer::Texture& tex, bool loaded) {
        ImGui::PushID(label);
        if (ImGui::BeginCombo(label, pathStr.empty() ? "<None>" : pathStr.c_str())) {
            if (ImGui::Selectable("<None>", pathStr.empty())) { pathStr.clear(); gpuMat->ReloadTextures(m_assetsRoot); }
            for (const auto& tp : m_discoveredTextures) {
                if (ImGui::Selectable(tp.c_str(), tp == pathStr)) {
                    pathStr = tp;
                    gpuMat->ReloadTextures(m_assetsRoot);
                }
            }
            ImGui::EndCombo();
        }
        if (loaded && tex.GetId() != 0) {
            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex.GetId())), ImVec2(48, 48));
        }
        ImGui::PopID();
    };

    drawTexSlot("Albedo Map", ma.albedoPath, gpuMat->albedoTex, gpuMat->hasAlbedo);
    drawTexSlot("Normal Map", ma.normalPath, gpuMat->normalTex, gpuMat->hasNormal);
    drawTexSlot("ORM Map",    ma.ormPath,    gpuMat->ormTex,    gpuMat->hasOrm);
    drawTexSlot("Emissive",   ma.emissivePath, gpuMat->emissiveTex, gpuMat->hasEmissive);

    ImGui::Separator();
    if (ImGui::Button("Reload Textures")) gpuMat->ReloadTextures(m_assetsRoot);
    ImGui::SameLine();
    if (ImGui::Button("Save Material JSON")) {
        const std::string savePath = (m_activeMaterialPath.find("Assets/") == 0)
            ? (m_assetsRoot + m_activeMaterialPath.substr(6)) : m_activeMaterialPath;
        if (fps::renderer::SaveMaterialJson(savePath, ma)) SetStatus("Saved material: " + savePath);
    }

    ImGui::EndChild();
    ImGui::End();
}

void EditorApp::DrawUILayoutEditorPanel() {
    if (!ImGui::Begin("UI Layout Editor", &m_showUILayoutEditor)) {
        ImGui::End();
        return;
    }

    auto& layout = m_level.hudLayout;
    const char* presets[] = {"16:9 PC (1920x1080)", "20:9 Mobile + Safe Area (2400x1080)", "4:3 Tablet (1024x768)"};
    ImGui::SetNextItemWidth(230.0f);
    ImGui::Combo("Device", &m_uiPreviewPreset, presets, 3);
    ImGui::SameLine();
    ImGui::Checkbox("Mobile", &m_uiPreviewMobile);
    ImGui::SameLine();
    if (ImGui::SmallButton("Zoom -")) m_uiCanvasZoom = std::max(0.25f, m_uiCanvasZoom - 0.15f);
    ImGui::SameLine();
    if (ImGui::SmallButton("Zoom +")) m_uiCanvasZoom = std::min(4.0f, m_uiCanvasZoom + 0.15f);
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset View")) { m_uiCanvasZoom = 1.0f; m_uiCanvasPan = {0.0f, 0.0f}; }
    ImGui::SameLine();
    ImGui::TextDisabled("%.0f%% (Wheel:Zoom, RMB/MMB:Pan)", m_uiCanvasZoom * 100.0f);

    if (ImGui::Button("Save UI JSON")) {
        if (fps::ui::SaveUILayoutJson(m_uiJsonPath, layout)) SetStatus(std::string("Saved UI Layout: ") + m_uiJsonPath);
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset Default HUD")) {
        layout = fps::ui::CreateDefaultHudLayout();
        m_selectedUiId = layout.elements.empty() ? 0 : layout.elements[0].id;
    }

    float aspect = 16.0f / 9.0f;
    fps::ui::SafeAreaInsets previewSafe = layout.safeArea;
    if (m_uiPreviewPreset == 1) {
        aspect = 2400.0f / 1080.0f;
        previewSafe.left = std::max(previewSafe.left, 0.045f);
        previewSafe.right = std::max(previewSafe.right, 0.045f);
    } else if (m_uiPreviewPreset == 2) {
        aspect = 4.0f / 3.0f;
    }

    // 2D Interactive Canvas Viewport (clipped, supports Zoom In/Out & Pan!)
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float viewW = std::max(240.0f, avail.x - 8.0f);
    const float viewH = std::clamp(avail.y * 0.45f, 200.0f, 360.0f);
    const ImVec2 viewPos = ImGui::GetCursorScreenPos();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(viewPos, ImVec2(viewPos.x + viewW, viewPos.y + viewH), true);
    dl->AddRectFilled(viewPos, ImVec2(viewPos.x + viewW, viewPos.y + viewH), IM_COL32(14, 16, 22, 255));

    const float baseH = (viewH - 20.0f);
    const float baseW = std::min(viewW - 20.0f, baseH * aspect);
    const float canvasW = baseW * m_uiCanvasZoom;
    const float actualH = (baseW / aspect) * m_uiCanvasZoom;
    const ImVec2 canvasPos(
        viewPos.x + (viewW - canvasW) * 0.5f + m_uiCanvasPan.x,
        viewPos.y + (viewH - actualH) * 0.5f + m_uiCanvasPan.y);

    dl->AddRectFilled(canvasPos, ImVec2(canvasPos.x + canvasW, canvasPos.y + actualH), IM_COL32(22, 27, 36, 255));
    dl->AddRect(canvasPos, ImVec2(canvasPos.x + canvasW, canvasPos.y + actualH), IM_COL32(95, 110, 135, 255), 0.0f, 0, 1.5f);

    const ImVec2 safeMin(canvasPos.x + canvasW * previewSafe.left, canvasPos.y + actualH * previewSafe.top);
    const ImVec2 safeMax(canvasPos.x + canvasW * (1.0f - previewSafe.right), canvasPos.y + actualH * (1.0f - previewSafe.bottom));
    dl->AddRect(safeMin, safeMax, IM_COL32(80, 190, 255, 110));

    ImGui::InvisibleButton("##ui_canvas_2d", ImVec2(viewW, viewH));
    const bool canvasHovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float uiScale = (actualH * (1.0f - previewSafe.top - previewSafe.bottom)) / 720.0f;

    // 2D Zoom & Pan controls on the canvas
    if (canvasHovered) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (std::abs(wheel) > 0.01f) {
            m_uiCanvasZoom = std::clamp(m_uiCanvasZoom * (wheel > 0 ? 1.12f : 0.89f), 0.25f, 4.0f);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            const ImVec2 d = ImGui::GetIO().MouseDelta;
            m_uiCanvasPan.x += d.x;
            m_uiCanvasPan.y += d.y;
        }
    }

    auto drawEditorSprite = [&](const fps::ui::UIElement& e, const fps::ui::UIRect& r,
                                const fps::renderer::Texture& tex, const glm::vec4& tint,
                                fps::ui::UIFillMode activeFill, float fillFrac) {
        if (tint.a <= 0.005f || r.w <= 0.5f || r.h <= 0.5f) return;
        const float frac = std::clamp(fillFrac, 0.0f, 1.0f);
        if (activeFill != fps::ui::UIFillMode::None && frac <= 0.001f) return;

        const ImTextureID texId = static_cast<ImTextureID>(static_cast<uintptr_t>(tex.GetId()));
        const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(tint.r, tint.g, tint.b, tint.a));

        glm::vec2 srcPx = e.nativeSize;
        if (srcPx.x <= 0.5f || srcPx.y <= 0.5f) {
            srcPx.x = std::max(1.0f, static_cast<float>(tex.GetWidth()) * std::abs(e.uvMax.x - e.uvMin.x));
            srcPx.y = std::max(1.0f, static_cast<float>(tex.GetHeight()) * std::abs(e.uvMax.y - e.uvMin.y));
        }

        if (e.useNineSlice) {
            fps::ui::UISubQuad quads[9];
            const int count = fps::ui::ComputeNineSliceQuads(r, uiScale, e.uvMin, e.uvMax, srcPx, e.sliceBorders, quads);
            fps::ui::UIRect clipRect = r;
            if (activeFill != fps::ui::UIFillMode::None) {
                const fps::ui::UISubQuad fq = fps::ui::ComputeFilledQuad(r, e.uvMin, e.uvMax, activeFill, frac);
                clipRect = {fq.x, fq.y, fq.w, fq.h};
            }
            for (int qi = 0; qi < count; ++qi) {
                fps::ui::UISubQuad q = quads[qi];
                if (activeFill != fps::ui::UIFillMode::None && !fps::ui::ClipSubQuadToRect(q, clipRect)) {
                    continue;
                }
                dl->AddImage(texId,
                             ImVec2(canvasPos.x + q.x, canvasPos.y + q.y),
                             ImVec2(canvasPos.x + q.x + q.w, canvasPos.y + q.y + q.h),
                             ImVec2(q.uvMin.x, q.uvMin.y),
                             ImVec2(q.uvMax.x, q.uvMax.y),
                             col);
            }
        } else if (activeFill != fps::ui::UIFillMode::None) {
            const fps::ui::UISubQuad fq = fps::ui::ComputeFilledQuad(r, e.uvMin, e.uvMax, activeFill, frac);
            dl->AddImage(texId,
                         ImVec2(canvasPos.x + fq.x, canvasPos.y + fq.y),
                         ImVec2(canvasPos.x + fq.x + fq.w, canvasPos.y + fq.y + fq.h),
                         ImVec2(fq.uvMin.x, fq.uvMin.y),
                         ImVec2(fq.uvMax.x, fq.uvMax.y),
                         col);
        } else {
            dl->AddImage(texId,
                         ImVec2(canvasPos.x + r.x, canvasPos.y + r.y),
                         ImVec2(canvasPos.x + r.x + r.w, canvasPos.y + r.y + r.h),
                         ImVec2(e.uvMin.x, e.uvMin.y),
                         ImVec2(e.uvMax.x, e.uvMax.y),
                         col);
        }
    };

    fps::ui::UIElement* selectedElem = nullptr;
    for (auto& e : layout.elements) {
        if (e.id == m_selectedUiId) selectedElem = &e;
        if (!e.visible || (e.mobileOnly && !m_uiPreviewMobile)) continue;

        const fps::ui::UIRect r = fps::ui::ComputeElementRect(e, canvasW, actualH, previewSafe);
        const ImVec2 p0(canvasPos.x + r.x, canvasPos.y + r.y);
        const ImVec2 p1(p0.x + r.w, p0.y + r.h);

        const auto* imgTex = e.imagePath.empty() ? nullptr : m_uiRenderer.GetOrLoadTexture(e.imagePath);
        if (e.type == fps::ui::UIElementType::ProgressBar) {
            const fps::ui::UIFillMode mode = (e.fillMode != fps::ui::UIFillMode::None)
                ? e.fillMode : fps::ui::UIFillMode::HorizontalLeftToRight;
            const float previewFill = std::clamp(e.fillAmount, 0.0f, 1.0f);
            if (imgTex && imgTex->GetId() != 0) {
                if (e.bgColor.a > 0.01f) {
                    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(ImVec4(e.bgColor.r, e.bgColor.g, e.bgColor.b, e.bgColor.a)));
                }
                drawEditorSprite(e, r, *imgTex, e.fgColor, mode, previewFill);
            } else {
                const ImU32 bgCol = ImGui::ColorConvertFloat4ToU32(ImVec4(e.bgColor.r, e.bgColor.g, e.bgColor.b, std::max(0.28f, e.bgColor.a)));
                dl->AddRectFilled(p0, p1, bgCol);
                const float pad = 2.0f;
                const fps::ui::UIRect inner{r.x + pad, r.y + pad, std::max(0.0f, r.w - pad * 2.0f), std::max(1.0f, r.h - pad * 2.0f)};
                const fps::ui::UISubQuad fq = fps::ui::ComputeFilledQuad(inner, {0, 0}, {1, 1}, mode, previewFill);
                const ImU32 barCol = ImGui::ColorConvertFloat4ToU32(ImVec4(e.fgColor.r, e.fgColor.g, e.fgColor.b, e.fgColor.a));
                dl->AddRectFilled(ImVec2(canvasPos.x + fq.x, canvasPos.y + fq.y),
                                  ImVec2(canvasPos.x + fq.x + fq.w, canvasPos.y + fq.y + fq.h), barCol);
            }
        } else if (imgTex && imgTex->GetId() != 0 &&
                   (e.type == fps::ui::UIElementType::Image || e.type == fps::ui::UIElementType::Button || e.type == fps::ui::UIElementType::Panel)) {
            const glm::vec4 t = (e.type == fps::ui::UIElementType::Image) ? e.fgColor : e.bgColor;
            drawEditorSprite(e, r, *imgTex, t, e.fillMode, e.fillAmount);
        } else {
            const ImU32 fillCol = ImGui::ColorConvertFloat4ToU32(ImVec4(
                e.type == fps::ui::UIElementType::Text ? e.fgColor.r : e.bgColor.r,
                e.type == fps::ui::UIElementType::Text ? e.fgColor.g : e.bgColor.g,
                e.type == fps::ui::UIElementType::Text ? e.fgColor.b : e.bgColor.b,
                std::max(0.28f, e.bgColor.a)));
            dl->AddRectFilled(p0, p1, fillCol);
        }

        const bool isSel = (e.id == m_selectedUiId);
        dl->AddRect(p0, p1, isSel ? IM_COL32(255, 220, 60, 255) : IM_COL32(180, 195, 215, 150), 0.0f, 0, isSel ? 2.0f : 1.0f);
        if (isSel && e.useNineSlice && imgTex && imgTex->GetId() != 0) {
            const float sL = std::min(r.w * 0.5f, e.sliceBorders.x * uiScale);
            const float sR = std::min(r.w * 0.5f, e.sliceBorders.y * uiScale);
            const float sT = std::min(r.h * 0.5f, e.sliceBorders.z * uiScale);
            const float sB = std::min(r.h * 0.5f, e.sliceBorders.w * uiScale);
            const ImU32 guideCol = IM_COL32(90, 220, 255, 190);
            dl->AddLine(ImVec2(p0.x + sL, p0.y), ImVec2(p0.x + sL, p1.y), guideCol, 1.0f);
            dl->AddLine(ImVec2(p1.x - sR, p0.y), ImVec2(p1.x - sR, p1.y), guideCol, 1.0f);
            dl->AddLine(ImVec2(p0.x, p0.y + sT), ImVec2(p1.x, p0.y + sT), guideCol, 1.0f);
            dl->AddLine(ImVec2(p0.x, p1.y - sB), ImVec2(p1.x, p1.y - sB), guideCol, 1.0f);
        }
        if (!e.text.empty() || !imgTex) {
            const char* label = e.text.empty() ? e.name.c_str() : e.text.c_str();
            dl->AddText(ImVec2(p0.x + 3.0f, p0.y + 2.0f), IM_COL32(245, 248, 255, 230), label);
        }

        if (isSel) {
            dl->AddRectFilled(ImVec2(p1.x - 6, p1.y - 6), ImVec2(p1.x + 2, p1.y + 2), IM_COL32(255, 220, 60, 255));
            const float ax = safeMin.x + (safeMax.x - safeMin.x) * e.anchorMin.x;
            const float ay = safeMin.y + (safeMax.y - safeMin.y) * e.anchorMin.y;
            dl->AddLine(ImVec2(ax - 6, ay), ImVec2(ax + 6, ay), IM_COL32(70, 240, 140, 255), 1.5f);
            dl->AddLine(ImVec2(ax, ay - 6), ImVec2(ax, ay + 6), IM_COL32(70, 240, 140, 255), 1.5f);
        }
    }
    dl->PopClipRect();

    // Click-select, drag-move, corner-resize
    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_uiDraggingMove = false;
        m_uiDraggingResize = false;
        if (selectedElem && selectedElem->visible && (!selectedElem->mobileOnly || m_uiPreviewMobile)) {
            const fps::ui::UIRect r = fps::ui::ComputeElementRect(*selectedElem, canvasW, actualH, previewSafe);
            const ImVec2 br(canvasPos.x + r.x + r.w, canvasPos.y + r.y + r.h);
            if (std::abs(mouse.x - br.x) <= 9.0f && std::abs(mouse.y - br.y) <= 9.0f) m_uiDraggingResize = true;
        }
        if (!m_uiDraggingResize) {
            for (int i = static_cast<int>(layout.elements.size()) - 1; i >= 0; --i) {
                const auto& e = layout.elements[i];
                if (!e.visible || (e.mobileOnly && !m_uiPreviewMobile)) continue;
                const fps::ui::UIRect r = fps::ui::ComputeElementRect(e, canvasW, actualH, previewSafe);
                if (mouse.x >= canvasPos.x + r.x && mouse.x <= canvasPos.x + r.x + r.w &&
                    mouse.y >= canvasPos.y + r.y && mouse.y <= canvasPos.y + r.y + r.h) {
                    m_selectedUiId = e.id;
                    selectedElem = &layout.elements[i];
                    m_uiDraggingMove = true;
                    break;
                }
            }
        }
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        m_uiDraggingMove = false;
        m_uiDraggingResize = false;
    }
    if (selectedElem && uiScale > 0.01f && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const ImVec2 d = ImGui::GetIO().MouseDelta;
        if (m_uiDraggingMove) {
            selectedElem->anchoredPos.x += d.x / uiScale;
            selectedElem->anchoredPos.y += d.y / uiScale;
        } else if (m_uiDraggingResize) {
            selectedElem->size.x = std::max(16.0f, selectedElem->size.x + d.x / uiScale);
            selectedElem->size.y = std::max(12.0f, selectedElem->size.y + d.y / uiScale);
        }
    }

    ImGui::Separator();
    auto addWidget = [&](fps::ui::UIElementType type, const char* baseName) {
        fps::ui::UIElement w;
        w.id = layout.AllocateElementId();
        w.name = std::string(baseName) + "_" + std::to_string(w.id);
        w.type = type;
        w.ApplyAnchorPreset(fps::ui::UIAnchorPreset::Center);
        w.size = (type == fps::ui::UIElementType::Image) ? glm::vec2{128.0f, 128.0f} : glm::vec2{140.0f, 36.0f};
        w.fgColor = {1.0f, 1.0f, 1.0f, 1.0f};
        w.text = (type == fps::ui::UIElementType::Text || type == fps::ui::UIElementType::Button) ? "LABEL" : "";
        m_selectedUiId = w.id;
        layout.elements.push_back(std::move(w));
    };

    if (ImGui::Button("+ Image"))  addWidget(fps::ui::UIElementType::Image, "Image");
    ImGui::SameLine();
    if (ImGui::Button("+ Panel"))  addWidget(fps::ui::UIElementType::Panel, "Panel");
    ImGui::SameLine();
    if (ImGui::Button("+ Bar"))    addWidget(fps::ui::UIElementType::ProgressBar, "Bar");
    ImGui::SameLine();
    if (ImGui::Button("+ Text"))   addWidget(fps::ui::UIElementType::Text, "Text");
    ImGui::SameLine();
    if (ImGui::Button("+ Button")) addWidget(fps::ui::UIElementType::Button, "Button");

    if (selectedElem) {
        ImGui::Separator();
        char nameBuf[128] = {};
        std::strncpy(nameBuf, selectedElem->name.c_str(), sizeof(nameBuf) - 1);
        if (ImGui::InputText("Widget Name", nameBuf, sizeof(nameBuf))) selectedElem->name = nameBuf;

        ImGui::Checkbox("Visible", &selectedElem->visible);
        ImGui::SameLine();
        ImGui::Checkbox("Mobile Only", &selectedElem->mobileOnly);

        const char* pLabels[9] = {"TL", "TC", "TR", "ML", "C", "MR", "BL", "BC", "BR"};
        for (int p = 0; p < 9; ++p) {
            if (p > 0) ImGui::SameLine();
            if (ImGui::SmallButton(pLabels[p])) selectedElem->ApplyAnchorPreset(static_cast<fps::ui::UIAnchorPreset>(p));
        }

        ImGui::DragFloat2("Anchored Pos", glm::value_ptr(selectedElem->anchoredPos), 1.0f);
        ImGui::DragFloat2("Size (720p px)", glm::value_ptr(selectedElem->size), 1.0f, 4.0f, 2048.0f);
        if (!selectedElem->imagePath.empty()) {
            const auto* selTex = m_uiRenderer.GetOrLoadTexture(selectedElem->imagePath);
            glm::vec2 fitDims = selectedElem->nativeSize;
            if ((fitDims.x <= 0.5f || fitDims.y <= 0.5f) && selTex && selTex->GetWidth() > 0) {
                fitDims.x = std::round(static_cast<float>(selTex->GetWidth()) * std::abs(selectedElem->uvMax.x - selectedElem->uvMin.x));
                fitDims.y = std::round(static_cast<float>(selTex->GetHeight()) * std::abs(selectedElem->uvMax.y - selectedElem->uvMin.y));
            }
            char fitBtnLabel[64];
            if (fitDims.x > 0.5f && fitDims.y > 0.5f) {
                std::snprintf(fitBtnLabel, sizeof(fitBtnLabel), "Fit Native Size (%.0fx%.0f)", fitDims.x, fitDims.y);
            } else {
                std::snprintf(fitBtnLabel, sizeof(fitBtnLabel), "Fit Native Size");
            }
            if (ImGui::Button(fitBtnLabel)) {
                if (fitDims.x > 0.5f && fitDims.y > 0.5f) {
                    selectedElem->nativeSize = fitDims;
                    selectedElem->size = fitDims;
                    SetStatus("Fitted UI element to native sprite size");
                }
            }
        }
        ImGui::SliderFloat2("Pivot", glm::value_ptr(selectedElem->pivot), 0.0f, 1.0f);

        // UI Image & JSON Sprite Atlas Picker!
        if (ImGui::CollapsingHeader("UI Image & Sprite Atlas Picker", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!m_discoveredTextures.empty()) {
                if (ImGui::BeginCombo("Whole Image (PNG/JPG)", selectedElem->imagePath.empty() ? "<None>" : selectedElem->imagePath.c_str())) {
                    if (ImGui::Selectable("<None>", selectedElem->imagePath.empty())) {
                        selectedElem->imagePath.clear();
                        selectedElem->spriteAtlasPath.clear();
                        selectedElem->spriteName.clear();
                        selectedElem->uvMin = {0, 0};
                        selectedElem->uvMax = {1, 1};
                        selectedElem->nativeSize = {0, 0};
                    }
                    for (const auto& tp : m_discoveredTextures) {
                        if (ImGui::Selectable(tp.c_str(), tp == selectedElem->imagePath && selectedElem->spriteName.empty())) {
                            selectedElem->imagePath = tp;
                            selectedElem->spriteAtlasPath.clear();
                            selectedElem->spriteName.clear();
                            selectedElem->uvMin = {0, 0};
                            selectedElem->uvMax = {1, 1};
                            if (const auto* t = m_uiRenderer.GetOrLoadTexture(tp); t && t->GetWidth() > 0) {
                                selectedElem->nativeSize = {static_cast<float>(t->GetWidth()), static_cast<float>(t->GetHeight())};
                            } else {
                                selectedElem->nativeSize = {0, 0};
                            }
                            if (selectedElem->type == fps::ui::UIElementType::Panel || selectedElem->type == fps::ui::UIElementType::Button) {
                                selectedElem->bgColor = {1.0f, 1.0f, 1.0f, 1.0f};
                            } else {
                                selectedElem->fgColor = {1.0f, 1.0f, 1.0f, 1.0f};
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
            }

            if (!m_discoveredAtlasJsons.empty()) {
                const char* curAtlasLabel = (m_selectedAtlasIndex >= 0 && m_selectedAtlasIndex < static_cast<int>(m_discoveredAtlasJsons.size()))
                    ? m_discoveredAtlasJsons[m_selectedAtlasIndex].c_str() : "<Select Atlas JSON>";
                if (ImGui::BeginCombo("Sprite Sheet JSON", curAtlasLabel)) {
                    for (int ai = 0; ai < static_cast<int>(m_discoveredAtlasJsons.size()); ++ai) {
                        if (ImGui::Selectable(m_discoveredAtlasJsons[ai].c_str(), ai == m_selectedAtlasIndex)) {
                            m_selectedAtlasIndex = ai;
                            const std::filesystem::path projRoot = std::filesystem::path(m_assetsRoot).parent_path();
                            const std::string full = (projRoot / m_discoveredAtlasJsons[ai]).generic_string();
                            fps::ui::LoadSpriteAtlas(std::filesystem::exists(full) ? full : m_discoveredAtlasJsons[ai], m_activeSpriteAtlas, true);
                        }
                    }
                    ImGui::EndCombo();
                }

                if (!m_activeSpriteAtlas.frames.empty()) {
                    ImGui::InputText("Search Sprite", m_spriteFilter, sizeof(m_spriteFilter));
                    const std::string filterLow = ToLowerStr(m_spriteFilter);

                    ImGui::BeginChild("##sprite_grid", ImVec2(0, 150), true);
                    int shown = 0;
                    const ImTextureID atlasTexId = static_cast<ImTextureID>(static_cast<uintptr_t>(m_activeSpriteAtlas.texture.GetId()));
                    for (const auto& fr : m_activeSpriteAtlas.frames) {
                        if (!filterLow.empty() && ToLowerStr(fr.name).find(filterLow) == std::string::npos) continue;
                        if (shown % 4 != 0) ImGui::SameLine();
                        ImGui::PushID(fr.name.c_str());
                        bool clicked = false;
                        if (m_activeSpriteAtlas.textureLoaded && m_activeSpriteAtlas.texture.GetId() != 0) {
                            clicked = ImGui::ImageButton("##sp", atlasTexId, ImVec2(48, 48),
                                                         ImVec2(fr.uvMin.x, fr.uvMin.y), ImVec2(fr.uvMax.x, fr.uvMax.y));
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("%s (%dx%d)", fr.name.c_str(), fr.pixelW, fr.pixelH);
                            }
                        } else {
                            clicked = ImGui::Button(fr.name.c_str(), ImVec2(90, 28));
                        }
                        if (clicked) {
                            // Store project-relative image path so GameRuntime resolves it cleanly
                            const std::filesystem::path projRoot = std::filesystem::path(m_assetsRoot).parent_path();
                            std::error_code ec;
                            std::string relImg = std::filesystem::relative(m_activeSpriteAtlas.imagePath, projRoot, ec).generic_string();
                            selectedElem->imagePath = (!ec && !relImg.empty()) ? relImg : m_activeSpriteAtlas.imagePath;
                            selectedElem->spriteAtlasPath = m_discoveredAtlasJsons[m_selectedAtlasIndex];
                            selectedElem->spriteName = fr.name;
                            selectedElem->uvMin = fr.uvMin;
                            selectedElem->uvMax = fr.uvMax;
                            selectedElem->nativeSize = {static_cast<float>(fr.pixelW), static_cast<float>(fr.pixelH)};
                            // Ensure full-brightness white tint so sprite renders with true colors
                            if (selectedElem->type == fps::ui::UIElementType::Panel || selectedElem->type == fps::ui::UIElementType::Button) {
                                selectedElem->bgColor = {1.0f, 1.0f, 1.0f, 1.0f};
                            } else {
                                selectedElem->fgColor = {1.0f, 1.0f, 1.0f, 1.0f};
                                if (selectedElem->type == fps::ui::UIElementType::ProgressBar) {
                                    selectedElem->bgColor.a = 0.0f;
                                    if (selectedElem->fillMode == fps::ui::UIFillMode::None) {
                                        selectedElem->fillMode = fps::ui::UIFillMode::HorizontalLeftToRight;
                                    }
                                }
                            }
                            // Fit aspect ratio cleanly at reasonable initial HUD size (user can click Fit Native Size for 1:1)
                            const float maxDim = 160.0f;
                            const float s = std::min(1.0f, maxDim / static_cast<float>(std::max({fr.pixelW, fr.pixelH, 1})));
                            selectedElem->size = {std::max(16.0f, fr.pixelW * s), std::max(16.0f, fr.pixelH * s)};
                            SetStatus("Assigned sprite: " + fr.name + " (" + std::to_string(fr.pixelW) + "x" + std::to_string(fr.pixelH) + ")");
                        }
                        ImGui::PopID();
                        ++shown;
                    }
                    ImGui::EndChild();
                }
            }

            if (!selectedElem->imagePath.empty()) {
                ImGui::Separator();
                ImGui::Checkbox("9-Slice Scaling", &selectedElem->useNineSlice);
                if (selectedElem->useNineSlice) {
                    ImGui::DragFloat4("Slice Borders (L,R,T,B)", glm::value_ptr(selectedElem->sliceBorders), 1.0f, 0.0f, 512.0f, "%.0f px");
                    if (ImGui::SmallButton("8px"))  selectedElem->sliceBorders = {8, 8, 8, 8};
                    ImGui::SameLine();
                    if (ImGui::SmallButton("16px")) selectedElem->sliceBorders = {16, 16, 16, 16};
                    ImGui::SameLine();
                    if (ImGui::SmallButton("24px")) selectedElem->sliceBorders = {24, 24, 24, 24};
                    ImGui::SameLine();
                    if (ImGui::SmallButton("32px")) selectedElem->sliceBorders = {32, 32, 32, 32};
                }
            }

            ImGui::Separator();
            const char* fillModes[] = {
                "None",
                "Horizontal (Left -> Right)",
                "Horizontal (Right -> Left)",
                "Vertical (Bottom -> Top)",
                "Vertical (Top -> Bottom)"
            };
            int fmIdx = static_cast<int>(selectedElem->fillMode);
            if (ImGui::Combo("Fill Bar Mode", &fmIdx, fillModes, 5)) {
                selectedElem->fillMode = static_cast<fps::ui::UIFillMode>(fmIdx);
            }
            if (selectedElem->fillMode != fps::ui::UIFillMode::None || selectedElem->type == fps::ui::UIElementType::ProgressBar) {
                ImGui::SliderFloat("Fill Amount", &selectedElem->fillAmount, 0.0f, 1.0f, "%.2f");
                if (selectedElem->binding == fps::ui::UIBinding::PlayerHealthBar || selectedElem->binding == fps::ui::UIBinding::AmmoBar) {
                    ImGui::TextDisabled("Bound to %s (driven live in PIE/Runtime)", fps::ui::GetUIBindingName(selectedElem->binding));
                }
            }
        }

        const char* bindings[] = {
            "None", "PlayerHealthBar", "PlayerHealthText", "AmmoBar", "AmmoText",
            "WeaponNameText", "ScoreText", "TouchFire", "TouchAds", "TouchReload",
            "TouchJump", "TouchSwitch", "TouchAutoFire", "TouchJoystick"
        };
        int bIdx = static_cast<int>(selectedElem->binding);
        if (ImGui::Combo("Data Binding", &bIdx, bindings, 14)) selectedElem->binding = static_cast<fps::ui::UIBinding>(bIdx);

        char textBuf[128] = {};
        std::strncpy(textBuf, selectedElem->text.c_str(), sizeof(textBuf) - 1);
        if (ImGui::InputText("Text", textBuf, sizeof(textBuf))) selectedElem->text = textBuf;
        ImGui::SliderFloat("Font Scale", &selectedElem->fontScale, 0.8f, 5.0f);
        ImGui::ColorEdit4("BG Color", glm::value_ptr(selectedElem->bgColor));
        ImGui::ColorEdit4("FG Color", glm::value_ptr(selectedElem->fgColor));

        if (ImGui::Button("Delete Widget")) {
            const uint32_t delId = selectedElem->id;
            layout.elements.erase(
                std::remove_if(layout.elements.begin(), layout.elements.end(),
                               [delId](const auto& x) { return x.id == delId; }),
                layout.elements.end());
            m_selectedUiId = layout.elements.empty() ? 0 : layout.elements[0].id;
        }
    }

    ImGui::End();
}

void EditorApp::DrawNavigationPanel() {
    if (!ImGui::Begin("Navigation (NavMesh)", &m_showNavigation)) {
        ImGui::End();
        return;
    }

    ImGui::DragFloat("Cell Size", &m_navSettings.cellSize, 0.01f, 0.10f, 1.0f);
    ImGui::DragFloat("Cell Height", &m_navSettings.cellHeight, 0.01f, 0.05f, 0.5f);
    ImGui::DragFloat("Agent Radius", &m_navSettings.agentRadius, 0.02f, 0.15f, 1.5f);
    ImGui::DragFloat("Agent Height", &m_navSettings.agentHeight, 0.05f, 0.5f, 3.0f);
    ImGui::DragFloat("Max Step Climb", &m_navSettings.agentMaxClimb, 0.02f, 0.1f, 1.0f);
    ImGui::SliderFloat("Max Slope (deg)", &m_navSettings.agentMaxSlopeDeg, 15.0f, 65.0f);

    ImGui::Checkbox("Show NavMesh Overlay", &m_showNavOverlay);

    if (ImGui::Button("Bake NavMesh", ImVec2(-1.0f, 32.0f))) {
        if (m_navMesh.BuildFromLevel(m_level, m_navSettings)) {
            m_level.packedNavMesh = m_navMesh.GetSerializedData();
            SetStatus("NavMesh baked (" + std::to_string(m_navMesh.GetPolyCount()) + " polys).");
        } else {
            SetStatus("NavMesh bake failed!");
        }
    }

    if (m_navMesh.IsBuilt()) {
        ImGui::TextColored(ImVec4(0.25f, 0.90f, 1.0f, 1.0f),
                           "NavMesh Ready: %d polys (%.1f KB)",
                           m_navMesh.GetPolyCount(),
                           static_cast<float>(m_navMesh.GetSerializedData().size()) / 1024.0f);
    }

    ImGui::End();
}

void EditorApp::DrawAssetBrowserPanel() {
    if (!ImGui::Begin("Asset Browser", &m_showAssetBrowser)) {
        ImGui::End();
        return;
    }

    if (ImGui::Button("Refresh")) {
        RefreshAssetDiscovery();
        SetStatus("Refreshed Asset Browser (" + std::to_string(m_browserAssets.size()) + " assets).");
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("##AssetFilter", "Search assets...", m_assetFilter, sizeof(m_assetFilter));

    static const char* kCategories[] = {
        "All", "Models", "Textures", "Materials", "Weapons", "UI", "Levels", "Packed"
    };
    for (int c = 0; c < 8; ++c) {
        if (c > 0) ImGui::SameLine();
        const bool active = (m_assetCategoryFilter == c);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.56f, 0.85f, 1.0f));
        }
        if (ImGui::SmallButton(kCategories[c])) {
            m_assetCategoryFilter = c;
            m_selectedBrowserIndex = -1;
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    }

    ImGui::Separator();

    const std::string filterLower = ToLowerStr(m_assetFilter);

    // Split into scrollable asset list (left/top) + details & actions (bottom)
    const float footerH = 118.0f;
    if (ImGui::BeginChild("AssetBrowserList", ImVec2(0.0f, -footerH), true)) {
        const float cellW = 128.0f;
        const float availW = ImGui::GetContentRegionAvail().x;
        const int cols = std::max(1, static_cast<int>(availW / (cellW + 8.0f)));

        int colIdx = 0;
        for (int i = 0; i < static_cast<int>(m_browserAssets.size()); ++i) {
            const auto& item = m_browserAssets[static_cast<size_t>(i)];
            if (m_assetCategoryFilter > 0 && item.category != kCategories[m_assetCategoryFilter]) {
                continue;
            }
            if (!filterLower.empty() &&
                ToLowerStr(item.name).find(filterLower) == std::string::npos &&
                ToLowerStr(item.relPath).find(filterLower) == std::string::npos) {
                continue;
            }

            if (colIdx > 0) {
                ImGui::SameLine();
            }

            ImGui::PushID(i);
            const bool selected = (m_selectedBrowserIndex == i);
            ImGui::BeginGroup();

            ImVec4 badgeCol(0.35f, 0.42f, 0.52f, 1.0f);
            if (item.category == "Models")         badgeCol = ImVec4(0.24f, 0.65f, 0.90f, 1.0f);
            else if (item.category == "Textures")  badgeCol = ImVec4(0.28f, 0.78f, 0.48f, 1.0f);
            else if (item.category == "Materials") badgeCol = ImVec4(0.85f, 0.52f, 0.22f, 1.0f);
            else if (item.category == "Weapons")   badgeCol = ImVec4(0.88f, 0.28f, 0.28f, 1.0f);
            else if (item.category == "UI")        badgeCol = ImVec4(0.72f, 0.42f, 0.92f, 1.0f);
            else if (item.category == "Levels")    badgeCol = ImVec4(0.86f, 0.78f, 0.25f, 1.0f);

            if (selected) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.28f, 0.55f, 0.88f, 0.85f));
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.16f, 0.20f, 1.0f));
            }

            bool clicked = false;
            if (item.category == "Textures") {
                const auto* tex = m_uiRenderer.GetOrLoadTexture(item.relPath);
                if (tex && tex->GetId() != 0) {
                    clicked = ImGui::ImageButton("##Thumb",
                                                 static_cast<ImTextureID>(static_cast<uintptr_t>(tex->GetId())),
                                                 ImVec2(cellW - 12.0f, 68.0f));
                } else {
                    clicked = ImGui::Button("[TEX]", ImVec2(cellW, 74.0f));
                }
            } else {
                char tag[64];
                std::snprintf(tag, sizeof(tag), "[%s]\n%.1f KB",
                              item.category.c_str(),
                              static_cast<float>(item.sizeBytes) / 1024.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, badgeCol);
                clicked = ImGui::Button(tag, ImVec2(cellW, 74.0f));
                ImGui::PopStyleColor();
            }
            ImGui::PopStyleColor();

            if (clicked) {
                m_selectedBrowserIndex = i;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s\nCategory: %s\nSize: %.1f KB",
                                  item.relPath.c_str(),
                                  item.category.c_str(),
                                  static_cast<float>(item.sizeBytes) / 1024.0f);
            }

            // Truncated filename label
            std::string shortName = item.name;
            if (shortName.size() > 16) shortName = shortName.substr(0, 14) + "..";
            ImGui::TextUnformatted(shortName.c_str());

            ImGui::EndGroup();
            ImGui::PopID();

            colIdx = (colIdx + 1) % cols;
        }
    }
    ImGui::EndChild();

    // Bottom Inspector & Quick Actions for selected asset
    ImGui::BeginChild("AssetBrowserFooter", ImVec2(0.0f, 0.0f), true);
    if (m_selectedBrowserIndex >= 0 && m_selectedBrowserIndex < static_cast<int>(m_browserAssets.size())) {
        const auto& sel = m_browserAssets[static_cast<size_t>(m_selectedBrowserIndex)];
        ImGui::Text("%s  (%s | %.1f KB)", sel.relPath.c_str(), sel.category.c_str(), static_cast<float>(sel.sizeBytes) / 1024.0f);

        if (sel.category == "Models") {
            if (ImGui::Button("Spawn in Scene")) {
                fps::scene::LevelEntity e;
                e.id = m_level.AllocateEntityId();
                e.name = sel.name;
                e.type = fps::scene::EntityType::StaticMesh;
                e.position = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * 5.0f;
                e.position.y = std::max(0.0f, e.position.y);
                e.modelPath = sel.relPath;
                m_level.entities.push_back(e);
                m_selectedEntityId = e.id;
                SetStatus("Spawned model entity: " + sel.relPath);
            }
            ImGui::SameLine();
            if (ImGui::Button("Assign to Selected Entity")) {
                if (auto* ent = FindSelectedEntity()) {
                    ent->modelPath = sel.relPath;
                    SetStatus("Assigned model to " + ent->name);
                } else {
                    SetStatus("Select an entity in Scene Hierarchy first.");
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Import Blender Scene")) {
                const auto rep = fps::scene::ImportBlenderScene(m_level, m_models, sel.relPath, "", m_assetsRoot, m_blenderImportOpts);
                if (rep.success) {
                    m_selectedEntityId = rep.rootEntityId;
                    RefreshAssetDiscovery();
                    SetStatus("Blender Import: " + std::to_string(rep.visualMeshes) + " meshes (" +
                              std::to_string(rep.lodMeshes) + " LODs), " + std::to_string(rep.colliders) +
                              " colliders, " + std::to_string(rep.spawns) + " spawns.");
                }
            }
        } else if (sel.category == "Materials") {
            if (ImGui::Button("Assign to Selected Entity")) {
                if (auto* ent = FindSelectedEntity()) {
                    ent->materialPath = sel.relPath;
                    SetStatus("Assigned material to " + ent->name);
                } else {
                    SetStatus("Select an entity in Scene Hierarchy first.");
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Open Material Editor")) {
                m_activeMaterialPath = sel.relPath;
                m_showMaterialEditor = true;
            }
        } else if (sel.category == "Weapons") {
            if (ImGui::Button("Open Live Weapon Tuner")) {
                m_showWeaponTuner = true;
            }
        } else if (sel.category == "UI") {
            if (ToLowerStr(sel.relPath).find(".ui.json") != std::string::npos) {
                if (ImGui::Button("Load HUD Layout")) {
                    if (fps::ui::LoadUILayoutJson(sel.fullPath, m_level.hudLayout)) {
                        std::snprintf(m_uiJsonPath, sizeof(m_uiJsonPath), "%s", sel.fullPath.c_str());
                        m_showUILayoutEditor = true;
                        SetStatus("Loaded HUD layout: " + sel.relPath);
                    }
                }
                ImGui::SameLine();
            }
            if (ImGui::Button("Open UI Layout Editor")) {
                m_showUILayoutEditor = true;
            }
        } else if (sel.category == "Levels") {
            if (ImGui::Button("Load Level JSON")) {
                if (m_inPie) ExitPie();
                if (fps::scene::LoadLevelJson(sel.fullPath, m_level)) {
                    std::snprintf(m_levelJsonPath, sizeof(m_levelJsonPath), "%s", sel.fullPath.c_str());
                    m_selectedEntityId = m_level.entities.empty() ? 0 : m_level.entities[0].id;
                    SetStatus("Loaded level: " + sel.relPath);
                }
            }
        } else if (sel.category == "Textures") {
            if (const auto* tex = m_uiRenderer.GetOrLoadTexture(sel.relPath)) {
                ImGui::Text("Dimensions: %d x %d px", tex->GetWidth(), tex->GetHeight());
            }
        }
    } else {
        ImGui::TextDisabled("Select an asset above to inspect or drag/assign into the active scene.");
        ImGui::TextDisabled("Total discovered: %zu assets in %s", m_browserAssets.size(), m_assetsRoot.c_str());
    }
    ImGui::EndChild();

    ImGui::End();
}

void EditorApp::DrawPackerPanel() {
    if (!ImGui::Begin("Asset & Level Packer", &m_showPacker)) {
        ImGui::End();
        return;
    }

    ImGui::Text("Lighting, Shadows & Offline CPU Lightmap");
    if (ImGui::Checkbox("Real-Time PCF Soft Shadows", &m_shadowsEnabled)) {
        m_renderer.SetShadowsEnabled(m_shadowsEnabled);
    }
    bool lightChanged = false;
    lightChanged |= ImGui::DragFloat3("Sun Direction", glm::value_ptr(m_sunDirection), 0.02f, -1.0f, 1.0f);
    lightChanged |= ImGui::ColorEdit3("Sun Color", glm::value_ptr(m_sunColor));
    if (lightChanged) {
        if (glm::length(m_sunDirection) > 0.01f) {
            m_sunDirection = glm::normalize(m_sunDirection);
        }
        m_renderer.SetDirectionalLight(m_sunDirection, m_sunColor);
    }

    static const int kResOpts[] = {64, 128, 256};
    static const char* kResLabels[] = {"64 x 64 (Fast)", "128 x 128 (Balanced)", "256 x 256 (High)"};
    int resIdx = (m_lightmapSettings.resolution <= 64) ? 0 : ((m_lightmapSettings.resolution <= 128) ? 1 : 2);
    if (ImGui::Combo("Lightmap Resolution", &resIdx, kResLabels, 3)) {
        m_lightmapSettings.resolution = kResOpts[resIdx];
    }
    ImGui::SliderInt("AO Ray Samples", &m_lightmapSettings.aoSamples, 4, 32);
    ImGui::SliderFloat("AO Radius (m)", &m_lightmapSettings.aoRadius, 1.0f, 8.0f);

    if (ImGui::Button("Bake Lightmap (Offline CPU)", ImVec2(-1.0f, 30.0f))) {
        const auto baked = fps::renderer::LightmapBaker::Bake(m_level, m_sunDirection, m_sunColor, m_lightmapSettings);
        m_level.bakedLightmapSize = static_cast<uint32_t>(baked.width);
        m_level.bakedLightmapRGBA = baked.rgbaPixels;
        m_level.lightmapBounds = baked.worldBoundsXZ;
        m_lastLightmapBakeMs = baked.bakeTimeMs;
        m_scene.UploadBakedLightmap(baked.width, baked.height, baked.rgbaPixels.data());
        SetStatus("Baked CPU lightmap (" + std::to_string(baked.width) + "x" + std::to_string(baked.height) +
                  " in " + std::to_string(static_cast<int>(baked.bakeTimeMs)) + " ms).");
    }

    if (m_scene.GetLightmapTexture().GetId() != 0) {
        ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(m_scene.GetLightmapTexture().GetId())),
                     ImVec2(96.0f, 96.0f));
        if (m_lastLightmapBakeMs > 0.0f) {
            ImGui::SameLine();
            ImGui::Text("Last Bake: %.1f ms\nSize: %u x %u",
                        m_lastLightmapBakeMs, m_level.bakedLightmapSize, m_level.bakedLightmapSize);
        }
    }

    ImGui::Separator();
    ImGui::InputText("Level JSON Path", m_levelJsonPath, sizeof(m_levelJsonPath));
    ImGui::InputText("Binary Output", m_packedArchivePath, sizeof(m_packedArchivePath));

    const char* profiles[] = {"Universal (PC BC1 + Mobile ASTC)", "PC Only (BC1 / DXT1)", "Mobile Only (ASTC 4x4)"};
    ImGui::Combo("Texture Compression", &m_packProfileIndex, profiles, 3);
    ImGui::Checkbox("Bake & Pack Lightmap", &m_packIncludeLightmap);

    ImGui::Text("Entities: %zu | Weapons: %zu", m_level.entities.size(), m_level.weapons.size());

    const auto& stats = m_renderer.GetLastFrameStats();
    ImGui::Separator();
    ImGui::Text("Renderer Stats (Instanced + Culled + PCF)");
    ImGui::Text("World Submitted: %u | Culled: %u", stats.submittedWorld, stats.culledWorld);
    ImGui::Text("Shadow Calls: %u | World Calls: %u | VM Calls: %u",
                stats.shadowDrawCalls, stats.worldDrawCalls, stats.viewmodelDrawCalls);
    ImGui::Separator();

    if (ImGui::Button("Export Binary Archive (.fpsbin)", ImVec2(-1.0f, 34.0f))) {
        m_level.materials = m_materials.CollectLoadedAssets();
        m_level.packedNavMesh = m_navMesh.GetSerializedData();
        const auto profile = static_cast<fps::scene::PackTextureProfile>(m_packProfileIndex);
        if (fps::scene::PackBinaryArchive(m_packedArchivePath, m_level, profile, m_packIncludeLightmap)) {
            SyncPackedToRuntimeIfPresent(m_packedArchivePath);
            SetStatus(std::string("Exported binary archive v11 to ") + m_packedArchivePath);
        } else {
            SetStatus("Failed to export binary archive!");
        }
    }

    ImGui::End();
}

fps::scene::LevelEntity* EditorApp::FindSelectedEntity() {
    for (auto& e : m_level.entities) {
        if (e.id == m_selectedEntityId) return &e;
    }
    return nullptr;
}

void EditorApp::SelectEntity(uint32_t entityId, bool scrollHierarchy) {
    m_selectedEntityId = entityId;
    m_selectedModelNodeIndex = -1;
    if (scrollHierarchy) {
        m_scrollHierarchyToSelected = true;
    }
    if (m_showMaterialEditor) {
        if (const auto* e = FindSelectedEntity(); e && !e->materialPath.empty()) {
            m_activeMaterialPath = e->materialPath;
            m_materials.GetOrLoad(m_activeMaterialPath);
        }
    }
}

void EditorApp::DrawViewportSelectionOutline(const ImVec2& imgPos, const ImVec2& imgSize) {
    const auto* e = FindSelectedEntity();
    if (!e || imgSize.x <= 1.0f || imgSize.y <= 1.0f) return;

    const glm::mat4 viewProj = m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(imgPos, ImVec2(imgPos.x + imgSize.x, imgPos.y + imgSize.y), true);

    auto drawOrientedBox = [&](const glm::mat4& worldMat, const glm::vec3& bMin, const glm::vec3& bMax, ImU32 color, float thickness) {
        const glm::vec3 corners[8] = {
            {bMin.x, bMin.y, bMin.z}, {bMax.x, bMin.y, bMin.z},
            {bMax.x, bMax.y, bMin.z}, {bMin.x, bMax.y, bMin.z},
            {bMin.x, bMin.y, bMax.z}, {bMax.x, bMin.y, bMax.z},
            {bMax.x, bMax.y, bMax.z}, {bMin.x, bMax.y, bMax.z}
        };
        ImVec2 screen[8];
        bool valid[8];
        for (int i = 0; i < 8; ++i) {
            const glm::vec4 clip = viewProj * worldMat * glm::vec4(corners[i], 1.0f);
            if (clip.w <= 0.02f) {
                valid[i] = false;
                continue;
            }
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            screen[i] = ImVec2(
                imgPos.x + (ndc.x * 0.5f + 0.5f) * imgSize.x,
                imgPos.y + (0.5f - ndc.y * 0.5f) * imgSize.y);
            valid[i] = true;
        }
        static constexpr int kEdges[12][2] = {
            {0,1}, {1,2}, {2,3}, {3,0},
            {4,5}, {5,6}, {6,7}, {7,4},
            {0,4}, {1,5}, {2,6}, {3,7}
        };
        for (int i = 0; i < 12; ++i) {
            const int a = kEdges[i][0];
            const int b = kEdges[i][1];
            if (valid[a] && valid[b]) {
                dl->AddLine(screen[a], screen[b], IM_COL32(0, 0, 0, 160), thickness + 2.0f);
                dl->AddLine(screen[a], screen[b], color, thickness);
            }
        }
    };

    const ImU32 outlineCol = IM_COL32(255, 182, 36, 255);
    glm::mat4 world = m_level.ComputeEntityWorldMatrix(*e);

    if (e->type == fps::scene::EntityType::Empty) {
        drawOrientedBox(world, {-0.28f, -0.28f, -0.28f}, {0.28f, 0.28f, 0.28f}, IM_COL32(80, 225, 255, 255), 2.0f);
    } else if (e->modelPath.empty()) {
        if (e->type == fps::scene::EntityType::PlayerSpawn || e->type == fps::scene::EntityType::EnemySpawn) {
            world = glm::translate(glm::mat4(1.0f), e->position + glm::vec3{0.0f, e->scale.y * 0.5f, 0.0f});
            world = glm::scale(world, e->scale);
        }
        drawOrientedBox(world, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, outlineCol, 2.2f);
    } else if (const auto* mdl = m_models.GetOrLoad(e->modelPath, e->modelTexturePath)) {
        const auto& subs = mdl->GetSubMeshes();
        if (e->modelSubMeshIndex >= 0 && e->modelSubMeshIndex < static_cast<int>(subs.size())) {
            const auto& sub = subs[e->modelSubMeshIndex];
            drawOrientedBox(world, sub.aabbMin, sub.aabbMax, outlineCol, 2.2f);
        } else {
            // Compute tight world-space bounding box across all submeshes of the model
            glm::vec3 wMin{ 1e9f};
            glm::vec3 wMax{-1e9f};
            bool any = false;
            auto expandBox = [&](const glm::mat4& mat, const glm::vec3& bMin, const glm::vec3& bMax) {
                for (int cx = 0; cx < 2; ++cx)
                    for (int cy = 0; cy < 2; ++cy)
                        for (int cz = 0; cz < 2; ++cz) {
                            const glm::vec3 p(cx ? bMax.x : bMin.x, cy ? bMax.y : bMin.y, cz ? bMax.z : bMin.z);
                            const glm::vec3 wp = glm::vec3(mat * glm::vec4(p, 1.0f));
                            wMin = glm::min(wMin, wp);
                            wMax = glm::max(wMax, wp);
                            any = true;
                        }
            };
            const auto& nodes = mdl->GetNodes();
            if (nodes.empty()) {
                for (const auto& sub : subs) expandBox(world, sub.aabbMin, sub.aabbMax);
            } else {
                std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                for (size_t ni = 0; ni < nodes.size(); ++ni) {
                    const auto& nd = nodes[ni];
                    const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? nodeWorld[nd.parentIndex] : world;
                    nodeWorld[ni] = pMat * nd.localMatrix;
                    for (int subIdx : nd.subMeshIndices) {
                        if (subIdx >= 0 && subIdx < static_cast<int>(subs.size())) {
                            expandBox(subs[subIdx].isSkinned ? world : nodeWorld[ni], subs[subIdx].aabbMin, subs[subIdx].aabbMax);
                        }
                    }
                }
            }
            if (any) {
                drawOrientedBox(glm::mat4(1.0f), wMin, wMax, outlineCol, 2.2f);
            }
        }
    }

    dl->PopClipRect();
}

void EditorApp::PickEntityInViewport(const ImVec2& imgPos, const ImVec2& imgSize) {
    if (imgSize.x <= 1.0f || imgSize.y <= 1.0f) return;

    const ImVec2 mouse = ImGui::GetMousePos();
    const float u = (mouse.x - imgPos.x) / imgSize.x;
    const float v = (mouse.y - imgPos.y) / imgSize.y;
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return;

    const float ndcX = u * 2.0f - 1.0f;
    const float ndcY = 1.0f - v * 2.0f;

    const glm::mat4 invViewProj = glm::inverse(m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix());
    glm::vec4 nearW = invViewProj * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
    glm::vec4 farW  = invViewProj * glm::vec4(ndcX, ndcY,  1.0f, 1.0f);
    if (std::abs(nearW.w) < 1e-6f || std::abs(farW.w) < 1e-6f) return;
    nearW /= nearW.w;
    farW  /= farW.w;

    const glm::vec3 rayOrigin = glm::vec3(nearW);
    const glm::vec3 rayDir = glm::normalize(glm::vec3(farW - nearW));

    auto rayIntersectsBoxLocal = [](const glm::vec3& orig, const glm::vec3& dir,
                                    const glm::vec3& bMin, const glm::vec3& bMax, float& outT) -> bool {
        float tMin = 0.0f;
        float tMax = 1e6f;
        for (int axis = 0; axis < 3; ++axis) {
            const float o = orig[axis];
            const float d = dir[axis];
            if (std::abs(d) < 1e-6f) {
                if (o < bMin[axis] || o > bMax[axis]) return false;
            } else {
                const float invD = 1.0f / d;
                float t1 = (bMin[axis] - o) * invD;
                float t2 = (bMax[axis] - o) * invD;
                if (t1 > t2) std::swap(t1, t2);
                tMin = std::max(tMin, t1);
                tMax = std::min(tMax, t2);
                if (tMin > tMax) return false;
            }
        }
        if (tMin > 0.001f) {
            outT = tMin;
            return true;
        }
        return false;
    };

    auto testMatrixBox = [&](const glm::mat4& worldMat, const glm::vec3& bMin, const glm::vec3& bMax, float& outWorldDist) -> bool {
        const glm::mat4 invM = glm::inverse(worldMat);
        const glm::vec3 localOrig = glm::vec3(invM * glm::vec4(rayOrigin, 1.0f));
        const glm::vec3 localDir  = glm::vec3(invM * glm::vec4(rayDir, 0.0f));
        float localT = 0.0f;
        if (!rayIntersectsBoxLocal(localOrig, localDir, bMin, bMax, localT)) return false;
        const glm::vec3 hitWorld = glm::vec3(worldMat * glm::vec4(localOrig + localDir * localT, 1.0f));
        outWorldDist = glm::length(hitWorld - rayOrigin);
        return true;
    };

    uint32_t bestEntityId = 0;
    float bestDist = 1e6f;

    for (const auto& e : m_level.entities) {
        if (!m_level.IsEntityEffectivelyEnabled(e)) continue;
        if (e.type == fps::scene::EntityType::Empty) continue;
        if (e.colliderOnly && !m_showColliders) continue;

        glm::mat4 world = m_level.ComputeEntityWorldMatrix(e);
        if (e.modelPath.empty()) {
            if (e.type == fps::scene::EntityType::PlayerSpawn || e.type == fps::scene::EntityType::EnemySpawn) {
                world = glm::translate(glm::mat4(1.0f), e.position + glm::vec3{0.0f, e.scale.y * 0.5f, 0.0f});
                world = glm::scale(world, e.scale);
            }
            float dist = 0.0f;
            if (testMatrixBox(world, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, dist) && dist < bestDist) {
                bestDist = dist;
                bestEntityId = e.id;
            }
        } else {
            const auto* mdl = m_models.GetOrLoad(e.modelPath, e.modelTexturePath);
            if (!mdl) continue;
            const auto& subs = mdl->GetSubMeshes();
            if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size())) {
                const auto& sub = subs[e.modelSubMeshIndex];
                float dist = 0.0f;
                if (testMatrixBox(world, sub.aabbMin, sub.aabbMax, dist) && dist < bestDist) {
                    bestDist = dist;
                    bestEntityId = e.id;
                }
            } else {
                const auto& nodes = mdl->GetNodes();
                if (nodes.empty()) {
                    for (const auto& sub : subs) {
                        float dist = 0.0f;
                        if (testMatrixBox(world, sub.aabbMin, sub.aabbMax, dist) && dist < bestDist) {
                            bestDist = dist;
                            bestEntityId = e.id;
                        }
                    }
                } else {
                    std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                    for (size_t ni = 0; ni < nodes.size(); ++ni) {
                        const auto& nd = nodes[ni];
                        const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                            ? nodeWorld[nd.parentIndex] : world;
                        nodeWorld[ni] = pMat * nd.localMatrix;
                        if (nd.isColliderNode && !m_showColliders) continue;
                        for (int subIdx : nd.subMeshIndices) {
                            if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
                            const auto& sub = subs[subIdx];
                            float dist = 0.0f;
                            const glm::mat4 mat = sub.isSkinned ? world : nodeWorld[ni];
                            if (testMatrixBox(mat, sub.aabbMin, sub.aabbMax, dist) && dist < bestDist) {
                                bestDist = dist;
                                bestEntityId = e.id;
                            }
                        }
                    }
                }
            }
        }
    }

    if (bestEntityId != 0) {
        SelectEntity(bestEntityId, true);
    } else {
        SelectEntity(0, false);
    }
}

void EditorApp::FocusSelectedEntity() {
    const auto* e = FindSelectedEntity();
    if (!e) return;

    const glm::mat4 world = m_level.ComputeEntityWorldMatrix(*e);
    glm::vec3 target = glm::vec3(world[3]);
    float radius = std::max({
        glm::length(glm::vec3(world[0])),
        glm::length(glm::vec3(world[1])),
        glm::length(glm::vec3(world[2])),
        1.0f
    });

    // If entity uses a custom model submesh, frame its actual world-space AABB center & radius
    if (!e->modelPath.empty()) {
        if (const auto* mdl = m_models.GetOrLoad(e->modelPath, e->modelTexturePath)) {
            const auto& subs = mdl->GetSubMeshes();
            if (e->modelSubMeshIndex >= 0 && e->modelSubMeshIndex < static_cast<int>(subs.size())) {
                const auto& sub = subs[e->modelSubMeshIndex];
                const glm::vec3 localCenter = (sub.aabbMin + sub.aabbMax) * 0.5f;
                const glm::vec3 localHalf = (sub.aabbMax - sub.aabbMin) * 0.5f;
                target = glm::vec3(world * glm::vec4(localCenter, 1.0f));
                radius = std::max(radius * glm::length(localHalf), 1.0f);
            }
        }
    }

    const float focusDist = std::clamp(radius * 2.4f, 3.0f, 45.0f);
    glm::vec3 fwd = m_editorCamera.GetForward();
    if (glm::length(fwd) < 0.001f) {
        fwd = glm::normalize(glm::vec3{0.0f, -0.35f, -1.0f});
    }
    m_editorCamera.SetPosition(target - fwd * focusDist);
    SetStatus("Focused on: " + e->name);
}

void EditorApp::DeleteEntityRecursive(uint32_t entityId) {
    if (entityId == 0) return;

    // Collect entityId and all its descendants (children, grandchildren, ...)
    std::vector<uint32_t> toDelete;
    toDelete.push_back(entityId);
    bool added = true;
    while (added) {
        added = false;
        for (const auto& item : m_level.entities) {
            if (item.parentId == 0) continue;
            if (std::find(toDelete.begin(), toDelete.end(), item.parentId) != toDelete.end() &&
                std::find(toDelete.begin(), toDelete.end(), item.id) == toDelete.end()) {
                toDelete.push_back(item.id);
                added = true;
            }
        }
    }

    const size_t removedCount = toDelete.size();
    m_level.entities.erase(
        std::remove_if(m_level.entities.begin(), m_level.entities.end(),
                       [&](const auto& item) {
                           return std::find(toDelete.begin(), toDelete.end(), item.id) != toDelete.end();
                       }),
        m_level.entities.end());

    if (std::find(toDelete.begin(), toDelete.end(), m_selectedEntityId) != toDelete.end()) {
        m_selectedEntityId = m_level.entities.empty() ? 0 : m_level.entities[0].id;
        m_selectedModelNodeIndex = -1;
    }
    SetStatus("Deleted " + std::to_string(removedCount) + (removedCount == 1 ? " entity." : " entities (including children)."));
}

void EditorApp::MergeDuplicateMaterials() {
    namespace fs = std::filesystem;
    RefreshAssetDiscovery();

    struct MatEntry {
        std::string relPath;
        std::string fullPath;
        std::string signature;
    };

    auto normPath = [](std::string p) {
        std::replace(p.begin(), p.end(), '\\', '/');
        return ToLowerStr(p);
    };

    std::unordered_map<std::string, std::vector<MatEntry>> groups;
    for (const auto& item : m_browserAssets) {
        if (item.category != "Materials") continue;
        fps::renderer::MaterialAsset ma;
        if (!fps::renderer::LoadMaterialJson(item.fullPath, ma)) continue;

        char sigBuf[512];
        const std::string alb = normPath(ma.albedoPath);
        const std::string nrm = normPath(ma.normalPath);
        const std::string orm = normPath(ma.ormPath);
        const std::string emi = normPath(ma.emissivePath);
        const bool hasAnyTex = !alb.empty() || !nrm.empty() || !orm.empty() || !emi.empty();

        std::snprintf(sigBuf, sizeof(sigBuf),
                      "%.3f,%.3f,%.3f,%.3f|%.3f,%.3f,%.3f|%.3f|%.3f|%.3f,%.3f|%d|%.3f|%s",
                      ma.baseColor.r, ma.baseColor.g, ma.baseColor.b, ma.baseColor.a,
                      ma.emissiveColor.r, ma.emissiveColor.g, ma.emissiveColor.b,
                      ma.metallic, ma.roughness, ma.uvTiling.x, ma.uvTiling.y,
                      static_cast<int>(ma.alphaMode), ma.alphaCutoff,
                      hasAnyTex ? "" : ToLowerStr(ma.name).c_str());

        const std::string fullSig = alb + "|" + nrm + "|" + orm + "|" + emi + "|" + sigBuf;
        groups[fullSig].push_back({item.relPath, item.fullPath, fullSig});
    }

    std::unordered_map<std::string, std::string> remapOldToKeeper;
    int removedFiles = 0;
    int mergedGroups = 0;

    for (auto& [sig, entries] : groups) {
        if (entries.size() < 2) continue;
        ++mergedGroups;

        // Prefer the shortest path (e.g. top-level Assets/Materials/) as the canonical keeper
        std::sort(entries.begin(), entries.end(), [](const MatEntry& a, const MatEntry& b) {
            if (a.relPath.size() != b.relPath.size()) return a.relPath.size() < b.relPath.size();
            return a.relPath < b.relPath;
        });

        const std::string& keeperRel = entries[0].relPath;
        for (size_t i = 1; i < entries.size(); ++i) {
            remapOldToKeeper[entries[i].relPath] = keeperRel;
            std::error_code ec;
            if (fs::remove(entries[i].fullPath, ec)) {
                ++removedFiles;
            }
        }
    }

    if (remapOldToKeeper.empty()) {
        SetStatus("No duplicate materials found.");
        return;
    }

    int updatedEntities = 0;
    for (auto& e : m_level.entities) {
        auto it = remapOldToKeeper.find(e.materialPath);
        if (it != remapOldToKeeper.end()) {
            e.materialPath = it->second;
            ++updatedEntities;
        }
    }
    for (auto& w : m_level.weapons) {
        auto it = remapOldToKeeper.find(w.viewmodel.materialPath);
        if (it != remapOldToKeeper.end()) {
            w.viewmodel.materialPath = it->second;
        }
    }
    if (auto it = remapOldToKeeper.find(m_activeMaterialPath); it != remapOldToKeeper.end()) {
        m_activeMaterialPath = it->second;
    }

    m_materials.Clear();
    RefreshAssetDiscovery();
    SetStatus("Merged " + std::to_string(removedFiles) + " duplicate materials across " +
              std::to_string(mergedGroups) + " groups (updated " + std::to_string(updatedEntities) + " scene entities).");
}

void EditorApp::SetStatus(const std::string& msg) {
    m_statusMessage = msg;
    m_statusTimer = 5.0f;
    FPS_LOG_INFO("[Editor] %s", msg.c_str());
}

} // namespace fps::editor
