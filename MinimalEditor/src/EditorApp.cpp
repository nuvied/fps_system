#include "EditorApp.h"
#include "Assets/ModelLoader.h"
#include "Core/Events.h"
#include "Core/Log.h"
#include "Renderer/GLApi.h"
#include "Shooting/WeaponAttachment.h"
#include "Shooting/WeaponConfig.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_opengl3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_set>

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
                const SDL_Keymod mods = SDL_GetModState();
                const bool altHeld = (mods & SDL_KMOD_ALT) != 0;
                const bool ctrlHeld = (mods & SDL_KMOD_CTRL) != 0;
                const bool shiftHeld = (mods & SDL_KMOD_SHIFT) != 0;

                if (evt.type == SDL_EVENT_MOUSE_BUTTON_DOWN && m_viewportHovered && !ImGuizmo::IsUsing()) {
                    if (evt.button.button == SDL_BUTTON_LEFT && altHeld) {
                        m_viewportNavMode = ViewportNavMode::Orbit;
                        m_orbitPivot = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * m_orbitDistance;
                        m_window.SetRelativeMouseMode(true);
                    } else if (evt.button.button == SDL_BUTTON_MIDDLE) {
                        m_viewportNavMode = ViewportNavMode::Pan;
                        m_window.SetRelativeMouseMode(true);
                    } else if (evt.button.button == SDL_BUTTON_RIGHT && altHeld) {
                        m_viewportNavMode = ViewportNavMode::Dolly;
                        m_orbitPivot = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * m_orbitDistance;
                        m_window.SetRelativeMouseMode(true);
                    } else if (evt.button.button == SDL_BUTTON_RIGHT && !altHeld) {
                        m_viewportNavMode = ViewportNavMode::Fly;
                        m_flyCamActive = true;
                        m_window.SetRelativeMouseMode(true);
                    }
                } else if (evt.type == SDL_EVENT_MOUSE_BUTTON_UP && m_viewportNavMode != ViewportNavMode::None) {
                    const bool matchFly = (m_viewportNavMode == ViewportNavMode::Fly && evt.button.button == SDL_BUTTON_RIGHT);
                    const bool matchOrbit = (m_viewportNavMode == ViewportNavMode::Orbit && evt.button.button == SDL_BUTTON_LEFT);
                    const bool matchPan = (m_viewportNavMode == ViewportNavMode::Pan && evt.button.button == SDL_BUTTON_MIDDLE);
                    const bool matchDolly = (m_viewportNavMode == ViewportNavMode::Dolly && evt.button.button == SDL_BUTTON_RIGHT);
                    if (matchFly || matchOrbit || matchPan || matchDolly) {
                        if (matchFly) {
                            m_orbitPivot = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * m_orbitDistance;
                        }
                        m_viewportNavMode = ViewportNavMode::None;
                        m_flyCamActive = false;
                        m_window.SetRelativeMouseMode(false);
                    }
                } else if (evt.type == SDL_EVENT_MOUSE_MOTION && m_viewportNavMode != ViewportNavMode::None) {
                    if (m_viewportNavMode == ViewportNavMode::Fly) {
                        m_editorCamera.AddLookDelta(evt.motion.xrel * 0.0025f, evt.motion.yrel * 0.0025f);
                    } else if (m_viewportNavMode == ViewportNavMode::Orbit) {
                        m_editorCamera.AddLookDelta(evt.motion.xrel * 0.0045f, evt.motion.yrel * 0.0045f);
                        m_editorCamera.SetPosition(m_orbitPivot - m_editorCamera.GetForward() * m_orbitDistance);
                    } else if (m_viewportNavMode == ViewportNavMode::Pan) {
                        const float panScale = std::max(0.003f, m_orbitDistance * 0.0018f);
                        const glm::vec3 delta = (-m_editorCamera.GetRight() * evt.motion.xrel +
                                                 m_editorCamera.GetUp() * evt.motion.yrel) * panScale;
                        m_editorCamera.SetPosition(m_editorCamera.GetPosition() + delta);
                        m_orbitPivot += delta;
                    } else if (m_viewportNavMode == ViewportNavMode::Dolly) {
                        const float dollyScale = std::max(0.01f, m_orbitDistance * 0.008f);
                        const float dollyDelta = (evt.motion.xrel - evt.motion.yrel) * dollyScale;
                        m_orbitDistance = std::clamp(m_orbitDistance - dollyDelta, 0.5f, 400.0f);
                        m_editorCamera.SetPosition(m_orbitPivot - m_editorCamera.GetForward() * m_orbitDistance);
                    }
                } else if (evt.type == SDL_EVENT_MOUSE_WHEEL && m_viewportHovered) {
                    const float wheelY = evt.wheel.y;
                    if (std::abs(wheelY) > 1e-4f) {
                        const glm::vec3 fwd = m_editorCamera.GetForward();
                        if (m_viewportNavMode == ViewportNavMode::Fly) {
                            const float step = wheelY * 2.5f;
                            m_editorCamera.SetPosition(m_editorCamera.GetPosition() + fwd * step);
                            m_orbitPivot += fwd * step;
                        } else {
                            const float step = wheelY * std::max(0.8f, m_orbitDistance * 0.14f);
                            const float nextDist = m_orbitDistance - step;
                            if (nextDist < 0.5f) {
                                m_editorCamera.SetPosition(m_editorCamera.GetPosition() + fwd * step);
                                m_orbitPivot = m_editorCamera.GetPosition() + fwd * 0.5f;
                                m_orbitDistance = 0.5f;
                            } else {
                                m_orbitDistance = std::clamp(nextDist, 0.5f, 400.0f);
                                m_editorCamera.SetPosition(m_editorCamera.GetPosition() + fwd * step);
                            }
                        }
                    }
                } else if (evt.type == SDL_EVENT_KEY_DOWN && !evt.key.repeat && m_viewportNavMode == ViewportNavMode::None) {
                    if (ctrlHeld && evt.key.scancode == SDL_SCANCODE_Z && !ImGui::GetIO().WantTextInput) {
                        if (shiftHeld) Redo();
                        else Undo();
                    } else if (ctrlHeld && evt.key.scancode == SDL_SCANCODE_Y && !ImGui::GetIO().WantTextInput) {
                        Redo();
                    } else if (ctrlHeld && evt.key.scancode == SDL_SCANCODE_S) {
                        SaveCurrentProject();
                    } else if (ctrlHeld && evt.key.scancode == SDL_SCANCODE_UP && !ImGui::GetIO().WantTextInput) {
                        if (const auto* sel = FindSelectedEntity(); sel && sel->parentId != 0) {
                            AddToSelection(sel->parentId, true);
                        }
                    } else if (ctrlHeld && evt.key.scancode == SDL_SCANCODE_D && !ImGui::GetIO().WantTextInput) {
                        if (m_selectedEntityId != 0) {
                            PushUndoEntry(CaptureEntityListUndo("Duplicate Entity"));
                            std::vector<uint32_t> roots = m_selectedEntityIds.empty()
                                ? std::vector<uint32_t>{m_selectedEntityId} : m_selectedEntityIds;
                            std::vector<uint32_t> newIds;
                            for (uint32_t rid : roots) {
                                bool hasSelAncestor = false;
                                if (const auto* ent = m_level.FindEntityById(rid)) {
                                    uint32_t cur = ent->parentId;
                                    for (int g = 0; cur != 0 && g < 32; ++g) {
                                        if (IsEntitySelected(cur)) { hasSelAncestor = true; break; }
                                        const auto* p = m_level.FindEntityById(cur);
                                        cur = p ? p->parentId : 0;
                                    }
                                }
                                if (!hasSelAncestor) {
                                    const uint32_t cid = DuplicateEntityRecursive(rid, {1.5f, 0.0f, 0.0f});
                                    if (cid != 0) newIds.push_back(cid);
                                }
                            }
                            if (!newIds.empty()) {
                                m_selectedEntityIds = newIds;
                                m_selectedEntityId = newIds.back();
                                m_scrollHierarchyToSelected = true;
                            }
                        }
                    } else if (!ctrlHeld && !altHeld && !ImGui::GetIO().WantTextInput) {
                        if (evt.key.scancode == SDL_SCANCODE_W) m_gizmoOp = ImGuizmo::TRANSLATE;
                        else if (evt.key.scancode == SDL_SCANCODE_E) m_gizmoOp = ImGuizmo::ROTATE;
                        else if (evt.key.scancode == SDL_SCANCODE_R) m_gizmoOp = ImGuizmo::SCALE;
                        else if (evt.key.scancode == SDL_SCANCODE_F) FocusSelectedEntity();
                        else if (evt.key.scancode == SDL_SCANCODE_END) SnapSelectedEntitiesToGround();
                        else if (evt.key.scancode == SDL_SCANCODE_UP) {
                            if (const auto* sel = FindSelectedEntity(); sel && sel->parentId != 0) {
                                SelectEntity(sel->parentId, true);
                            }
                        }
                        else if (evt.key.scancode == SDL_SCANCODE_F7) m_showCoverDebug = !m_showCoverDebug;
                        else if (evt.key.scancode == SDL_SCANCODE_DELETE && m_selectedEntityId != 0) {
                            std::vector<uint32_t> toDel = m_selectedEntityIds.empty()
                                ? std::vector<uint32_t>{m_selectedEntityId} : m_selectedEntityIds;
                            for (uint32_t id : toDel) {
                                if (m_level.FindEntityById(id)) DeleteEntityRecursive(id);
                            }
                        }
                    }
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
            if (m_showWeaponVisualEditor) {
                RenderWeaponPreview(static_cast<float>(std::clamp(frameDt, 0.0, 0.05)));
            }
            if (m_showEnemyEditor) {
                RenderEnemyEditorPreview(static_cast<float>(std::clamp(frameDt, 0.0, 0.05)));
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
            if (m_showWeaponTuner)        DrawWeaponTunerPanel();
            if (m_showWeaponVisualEditor) DrawWeaponVisualEditorPanel();
            if (m_showEnemyEditor)        DrawEnemyEditorPanel();
            if (m_showAnimRetarget)   DrawAnimRetargetPanel();
            if (m_showMaterialEditor) DrawMaterialEditorPanel();
            if (m_showUILayoutEditor) DrawUILayoutEditorPanel();
            if (m_showNavigation)     DrawNavigationPanel();
            if (m_showEnvironment)    DrawEnvironmentPanel();
            if (m_showActionLists)    DrawActionListsPanel();
            if (m_showCutscenes)      DrawCutscenesPanel();
            if (m_showCampaignData)   DrawCampaignDataPanel();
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

void EditorApp::PresentLoadingScreen(const char* statusText, float progress, const char* assetName) {
    int winW = 1600, winH = 920;
    m_window.GetDrawableSize(winW, winH);
    fps::renderer::Framebuffer::Unbind();
    m_uiRenderer.RenderLoadingScreen(winW, winH, "FPS ENGINE EDITOR", statusText, progress, assetName);
    m_window.SwapBuffers();
    SDL_PumpEvents();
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

    if (!m_renderer.Initialize() || !m_uiRenderer.Initialize()) {
        return false;
    }
    PresentLoadingScreen("INITIALIZING RENDERER & RESOURCES...", 0.15f);

    if (!m_viewmodel.Initialize() || !m_vfx.Initialize() ||
        !m_scene.InitializeResources() || !m_pieCombat.InitializeResources() ||
        !m_pieGameplay.InitializeResources() || !m_pieGrenades.InitializeResources()) {
        return false;
    }

    PresentLoadingScreen("INITIALIZING AUDIO & EDITOR UI...", 0.35f, "AudioSystem");
    m_assetsRoot = FindAssetsRoot();
    m_audio.SetAssetsRoot(m_assetsRoot);
    m_audio.Initialize();
    m_audio.BindEvents(m_eventBus);
    m_vfx.BindEvents(m_eventBus);
    m_eventBus.Subscribe<fps::core::EntityKilledEvent>([this](const fps::core::EntityKilledEvent& e) {
        if (!e.isPlayer) ++m_pieKills;
    });
    m_eventBus.Subscribe<fps::core::EntityDamagedEvent>([this](const fps::core::EntityDamagedEvent& e) {
        if (e.isPlayer) {
            static uint32_t s_pieHitCounter = 0;
            ++s_pieHitCounter;
            const float altSign = (s_pieHitCounter & 1u) ? 1.0f : -1.0f;
            if (e.isMelee) {
                const float sideSign = (glm::dot(e.impulseDir, m_pieCamera.GetRight()) >= 0.0f) ? 1.0f : -1.0f;
                m_screenEffects.AddImpactPunch(sideSign * 0.11f, 0.12f, sideSign * 0.17f, 0.98f, 0.085f, 6.0f);
                m_pieCamera.AddLookDelta(sideSign * 0.06f, -0.055f);
            } else {
                const float dmgScale = std::clamp(e.damage / 12.0f, 0.7f, 2.0f);
                m_screenEffects.AddImpactPunch(altSign * 0.032f * dmgScale,
                                               0.044f * dmgScale,
                                               altSign * 0.048f * dmgScale,
                                               0.48f * dmgScale,
                                               0.050f * dmgScale,
                                               2.8f * dmgScale);
                m_pieCamera.AddLookDelta(altSign * 0.018f * dmgScale, -0.026f * dmgScale);
            }
        }
    });

    m_viewportFbo.Resize(m_viewportWidth, m_viewportHeight);
    m_matPreviewFbo.Resize(340, 240);
    m_matPreviewSphere = fps::renderer::Mesh::CreateSphere(0.85f, 32, 20);
    m_matPreviewCube = fps::renderer::Mesh::CreateBox({1.3f, 1.3f, 1.3f}, 1.0f);
    m_outlineBoxMesh = fps::renderer::Mesh::CreateBox({1.0f, 1.0f, 1.0f}, 1.0f);
    {
        static constexpr const char* kOutlineVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 3) in uvec4 aBoneIds;
layout(location = 4) in vec4 aBoneWeights;
uniform mat4 uViewProj;
uniform mat4 uModel;
uniform vec4 uScreenOffset;
uniform float uUseBones;
uniform mat4 uBones[64];
void main() {
    vec4 localPos = vec4(aPos, 1.0);
    if (uUseBones > 0.5) {
        mat4 skinMat = uBones[aBoneIds.x] * aBoneWeights.x
                     + uBones[aBoneIds.y] * aBoneWeights.y
                     + uBones[aBoneIds.z] * aBoneWeights.z
                     + uBones[aBoneIds.w] * aBoneWeights.w;
        localPos = skinMat * localPos;
    }
    vec4 clipPos = uViewProj * uModel * localPos;
    clipPos.xy += uScreenOffset.xy * clipPos.w;
    gl_Position = clipPos;
}
)";
        static constexpr const char* kOutlineFS = R"(
uniform vec4 uColor;
out vec4 FragColor;
void main() {
    FragColor = uColor;
}
)";
        if (m_outlineShader.Compile(kOutlineVS, kOutlineFS)) {
            m_uOutViewProj = m_outlineShader.GetUniformLocation("uViewProj");
            m_uOutModel    = m_outlineShader.GetUniformLocation("uModel");
            m_uOutColor    = m_outlineShader.GetUniformLocation("uColor");
            m_uOutOffset   = m_outlineShader.GetUniformLocation("uScreenOffset");
            m_uOutUseBones = m_outlineShader.GetUniformLocation("uUseBones");
            m_uOutBones    = m_outlineShader.GetUniformLocation("uBones[0]");
        }
    }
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

    m_uiRenderer.SetAssetsRoot(m_assetsRoot);
    m_models.SetAssetsRoot(m_assetsRoot);
    m_materials.SetAssetsRoot(m_assetsRoot);
    m_vfx.SetAssetsRoot(m_assetsRoot);
    const std::filesystem::path defaultProjPath = std::filesystem::path(m_assetsRoot).parent_path() / "project.fpsproj.json";
    std::snprintf(m_openProjectPath, sizeof(m_openProjectPath), "%s", defaultProjPath.generic_string().c_str());

    PresentLoadingScreen("LOADING PROJECT & START SCENE...", 0.55f);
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

    m_eventBus.Subscribe<fps::core::HitConfirmedEvent>([this](const fps::core::HitConfirmedEvent& e) {
        if (e.isKill) {
            std::string msg = "ELIMINATED TARGET #" + std::to_string(e.entityId);
            if (e.isHeadshot) msg += " [HS]";
            m_pieKillFeed.insert(m_pieKillFeed.begin(), {std::move(msg), e.isHeadshot, 4.2f});
            if (m_pieKillFeed.size() > 4) m_pieKillFeed.resize(4);
        }
    });

    PresentLoadingScreen("EDITOR READY", 1.0f);
    m_editorCamera.SetPosition({0.0f, 5.0f, 12.0f});
    m_editorCamera.SetYawPitch(0.0f, -0.35f);
    LoadEditorState();
    return true;
}

void EditorApp::LoadEditorState() {
    namespace fs = std::filesystem;
    const fs::path statePath = fs::path(m_assetsRoot).parent_path() / "editor_state.json";
    std::ifstream is(statePath);
    if (!is.is_open()) return;
    nlohmann::json j;
    try {
        is >> j;
    } catch (...) {
        return;
    }
    if (j.contains("editor_camera") && j["editor_camera"].is_object()) {
        const auto& c = j["editor_camera"];
        if (c.contains("position") && c["position"].size() == 3) {
            m_editorCamera.SetPosition({c["position"][0], c["position"][1], c["position"][2]});
        }
        m_editorCamera.SetYawPitch(c.value("yaw", m_editorCamera.GetYaw()),
                                   c.value("pitch", m_editorCamera.GetPitch()));
    }
    if (j.contains("enemy_editor_camera") && j["enemy_editor_camera"].is_object()) {
        const auto& c = j["enemy_editor_camera"];
        m_enemyPrevYaw   = c.value("yaw", m_enemyPrevYaw);
        m_enemyPrevPitch = std::clamp(c.value("pitch", m_enemyPrevPitch), -1.35f, 1.35f);
        m_enemyPrevDist  = std::clamp(c.value("dist", m_enemyPrevDist), 0.6f, 12.0f);
        if (c.contains("pan") && c["pan"].size() == 2) {
            m_enemyPrevPan = {c["pan"][0], c["pan"][1]};
        }
    }
    if (j.contains("weapon_editor_camera") && j["weapon_editor_camera"].is_object()) {
        const auto& c = j["weapon_editor_camera"];
        m_weaponPreviewYaw   = c.value("yaw", m_weaponPreviewYaw);
        m_weaponPreviewPitch = std::clamp(c.value("pitch", m_weaponPreviewPitch), -1.48f, 1.48f);
        m_weaponPreviewDist  = std::clamp(c.value("dist", m_weaponPreviewDist), 0.15f, 10.0f);
        if (c.contains("target") && c["target"].size() == 3) {
            m_weaponPreviewTarget = {c["target"][0], c["target"][1], c["target"][2]};
        }
    }
    if (j.contains("editor_prefs") && j["editor_prefs"].is_object()) {
        const auto& p = j["editor_prefs"];
        m_showNavOverlay = p.value("show_nav_overlay", m_showNavOverlay);
        m_navOverlayXRay = p.value("nav_overlay_xray", m_navOverlayXRay);
        m_useSnap        = p.value("snap_enabled", m_useSnap);
        m_translateSnap  = std::clamp(p.value("translate_snap", m_translateSnap), 0.01f, 100.0f);
        m_rotateSnap     = std::clamp(p.value("rotate_snap", m_rotateSnap), 0.5f, 180.0f);
        m_scaleSnap      = std::clamp(p.value("scale_snap", m_scaleSnap), 0.01f, 10.0f);
    }
    m_orbitPivot = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * m_orbitDistance;
    FPS_LOG_INFO("Restored editor camera state from %s", statePath.generic_string().c_str());
}

void EditorApp::SaveEditorState() const {
    namespace fs = std::filesystem;
    const fs::path statePath = fs::path(m_assetsRoot).parent_path() / "editor_state.json";
    const glm::vec3 edPos = m_editorCamera.GetPosition();
    nlohmann::json j = {
        {"editor_camera", {
            {"position", {edPos.x, edPos.y, edPos.z}},
            {"yaw", m_editorCamera.GetYaw()},
            {"pitch", m_editorCamera.GetPitch()}
        }},
        {"enemy_editor_camera", {
            {"yaw", m_enemyPrevYaw},
            {"pitch", m_enemyPrevPitch},
            {"dist", m_enemyPrevDist},
            {"pan", {m_enemyPrevPan.x, m_enemyPrevPan.y}}
        }},
        {"weapon_editor_camera", {
            {"yaw", m_weaponPreviewYaw},
            {"pitch", m_weaponPreviewPitch},
            {"dist", m_weaponPreviewDist},
            {"target", {m_weaponPreviewTarget.x, m_weaponPreviewTarget.y, m_weaponPreviewTarget.z}}
        }},
        {"editor_prefs", {
            {"show_nav_overlay", m_showNavOverlay},
            {"nav_overlay_xray", m_navOverlayXRay},
            {"snap_enabled", m_useSnap},
            {"translate_snap", m_translateSnap},
            {"rotate_snap", m_rotateSnap},
            {"scale_snap", m_scaleSnap}
        }}
    };
    std::ofstream os(statePath);
    if (os.is_open()) {
        os << j.dump(2);
    }
}

void EditorApp::Shutdown() {
    SaveEditorState();
    if (m_inPie) {
        ExitPie();
    }

    m_activeSpriteAtlas.Destroy();
    m_matPreviewSphere.Destroy();
    m_matPreviewCube.Destroy();
    m_outlineBoxMesh.Destroy();
    m_outlineShader.Destroy();
    m_matPreviewWhiteTex.Destroy();
    m_matPreviewFbo.Destroy();
    m_weaponPreviewFbo.Destroy();
    m_enemyPreviewFbo.Destroy();
    m_enemyPrevCharMat.Destroy();
    m_enemyPrevCharModel.Destroy();
    m_enemyPrevSrcModel.Destroy();
    m_enemyPrevWepMat.Destroy();
    m_enemyPrevWepModel.Destroy();

    if (ImGui::GetCurrentContext()) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }

    m_audio.Shutdown();
    m_eventBus.Clear();
    m_viewportFbo.Destroy();
    m_pieGrenades.DestroyResources();
    m_pieGameplay.DestroyResources();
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
    m_vfx.SetAssetsRoot(m_assetsRoot);
    m_audio.SetAssetsRoot(m_assetsRoot);
    std::snprintf(m_openProjectPath, sizeof(m_openProjectPath), "%s", projectFilePath.c_str());
    std::snprintf(m_uiJsonPath, sizeof(m_uiJsonPath), "%s", m_project.hudUiPath.c_str());
    const std::string menuPath = m_assetsRoot + "/UI/main_menu.ui.json";
    std::snprintf(m_mainMenuJsonPath, sizeof(m_mainMenuJsonPath), "%s", menuPath.c_str());
    if (!fps::ui::LoadUILayoutJson(m_mainMenuJsonPath, m_mainMenuLayout)) {
        m_mainMenuLayout = fps::ui::CreateDefaultMainMenuLayout();
    }

    m_models.Clear();
    m_materials.Clear();
    m_navMesh.Destroy();
    RefreshAssetDiscovery();

    if (m_project.scenes.empty()) {
        m_project.scenes.push_back({"FiringRange", m_assetsRoot + "/Levels/firing_range.json", m_assetsRoot + "/Packed/level.fpsbin"});
    }

    m_campaignData.LoadFromJson(m_assetsRoot + "/Campaign/missions.json");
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
    ClearUndoHistory();
    m_selectedCutsceneIndex = m_level.cutscenes.empty() ? -1 : 0;
    m_cutscenePreviewPlaying = false;
    m_cutscenePreviewTime = 0.0f;
    if (!m_level.cutscenes.empty()) {
        FPS_LOG_INFO("Loaded %zu cutscene(s) for scene '%s'", m_level.cutscenes.size(), m_level.name.c_str());
    }
    SetStatus("Project closed.");
}

void EditorApp::SaveCurrentProject() {
    if (!m_projectOpen) return;
    SaveActiveScene();
    fps::ui::SaveUILayoutJson(m_uiJsonPath, m_level.hudLayout);
    fps::ui::SaveUILayoutJson(m_mainMenuJsonPath, m_mainMenuLayout);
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

    const uint64_t tSceneStart = SDL_GetTicks();
    PresentLoadingScreen("LOADING SCENE & LIGHTMAPS...", 0.72f);
    if (!fps::scene::LoadLevelJson(entry.jsonPath, m_level)) {
        m_level = (m_activeSceneIndex == 0) ? fps::scene::CreateDefaultGrayboxLevel() : fps::scene::CreateMinimalNewLevel();
        m_level.name = entry.name;
    }
    const uint64_t tAfterJson = SDL_GetTicks();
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
    } else if (m_level.bakedLightmapSize > 0 && !m_level.bakedLightmapRGBA.empty()) {
        m_scene.UploadBakedLightmap(static_cast<int>(m_level.bakedLightmapSize),
                                    static_cast<int>(m_level.bakedLightmapSize),
                                    m_level.bakedLightmapRGBA.data());
    } else {
        m_scene.UploadBakedLightmapPages({});
    }
    {
        namespace fs = std::filesystem;
        const fs::path lvlPath(entry.jsonPath);
        const fs::path lvlDir = lvlPath.has_parent_path() ? lvlPath.parent_path() : fs::path(".");
        int loadedUv2 = 0;
        if (!m_level.uv2CacheFile.empty()) {
            PresentLoadingScreen("LOADING UV2 CACHE...", 0.78f, m_level.uv2CacheFile.c_str());
            loadedUv2 = fps::renderer::LightmapBaker::LoadUv2Cache(&m_models, (lvlDir / m_level.uv2CacheFile).string());
        }
        if (loadedUv2 == 0) {
            const std::string autoRel = "Lightmaps/" + lvlPath.stem().string() + "_uv2.bin";
            const fs::path autoAbs = lvlDir / autoRel;
            std::error_code ec;
            if (fs::exists(autoAbs, ec)) {
                PresentLoadingScreen("LOADING UV2 CACHE...", 0.78f, autoRel.c_str());
                loadedUv2 = fps::renderer::LightmapBaker::LoadUv2Cache(&m_models, autoAbs.string());
                if (loadedUv2 > 0 && m_level.uv2CacheFile.empty()) {
                    m_level.uv2CacheFile = autoRel;
                }
            }
        }
    }
    const uint64_t tAfterUv2 = SDL_GetTicks();
    // Pre-warm unique scene models and materials behind the splash screen so first frame never freezes
    {
        std::vector<std::string> uniqueModels;
        std::vector<std::string> uniqueMats;
        std::unordered_set<std::string> seenMdl, seenMat;
        for (const auto& e : m_level.entities) {
            if (!e.modelPath.empty() && seenMdl.insert(e.modelPath).second) {
                uniqueModels.push_back(e.modelPath);
            }
            if (!e.materialPath.empty() && seenMat.insert(e.materialPath).second) {
                uniqueMats.push_back(e.materialPath);
            }
            for (const auto& ov : e.materialSlotOverrides) {
                if (!ov.empty() && ov != "__DELETED__" && seenMat.insert(ov).second) {
                    uniqueMats.push_back(ov);
                }
            }
        }
        const size_t totalAssets = uniqueModels.size() + uniqueMats.size();
        size_t done = 0;
        auto baseName = [](const std::string& p) -> std::string {
            const size_t s = p.find_last_of("/\\");
            return (s != std::string::npos) ? p.substr(s + 1) : p;
        };
        for (const auto& mp : uniqueModels) {
            const float prog = 0.78f + 0.10f * (totalAssets > 0 ? static_cast<float>(done) / static_cast<float>(totalAssets) : 1.0f);
            const std::string label = "Model: " + baseName(mp);
            PresentLoadingScreen("LOADING 3D ASSETS...", prog, label.c_str());
            m_models.GetOrLoad(mp);
            ++done;
        }
        for (size_t mi = 0; mi < uniqueMats.size(); ++mi) {
            const auto& matp = uniqueMats[mi];
            if ((mi % 8) == 0 || mi + 1 == uniqueMats.size()) {
                const float prog = 0.78f + 0.10f * (totalAssets > 0 ? static_cast<float>(done) / static_cast<float>(totalAssets) : 1.0f);
                const std::string label = "Material: " + baseName(matp);
                PresentLoadingScreen("LOADING MATERIALS...", prog, label.c_str());
            }
            m_materials.GetOrLoad(matp);
            ++done;
        }
    }
    const uint64_t tAfterAssets = SDL_GetTicks();
    FPS_LOG_INFO("[PERF] OpenScene '%s': JSON=%llums, UV2+Models=%llums, Prewarm=%llums, Total=%llums",
                 entry.name.c_str(),
                 static_cast<unsigned long long>(tAfterJson - tSceneStart),
                 static_cast<unsigned long long>(tAfterUv2 - tAfterJson),
                 static_cast<unsigned long long>(tAfterAssets - tAfterUv2),
                 static_cast<unsigned long long>(tAfterAssets - tSceneStart));
    fps::core::FlushLogFile();
    ApplyLevelEnvironment();

    PresentLoadingScreen("LOADING HUD & WEAPONS...", 0.88f);
    if (!fps::ui::LoadUILayoutJson(m_uiJsonPath, m_level.hudLayout)) {
        m_level.hudLayout = fps::ui::CreateDefaultHudLayout();
    }
    fps::ui::EnsureDefaultHudWidgets(m_level.hudLayout);
    if (!m_level.hudLayout.elements.empty()) {
        m_selectedUiId = m_level.hudLayout.elements[0].id;
    }

    LoadWeaponsFromDisk();
    m_navSettings = m_level.navBakeSettings;
    m_navMesh.Destroy();
    if (!m_level.packedNavMesh.empty()) {
        if (m_navMesh.LoadFromBinary(m_level.packedNavMesh)) {
            FPS_LOG_INFO("Restored baked NavMesh for scene '%s' (%d polys)", entry.name.c_str(), m_navMesh.GetPolyCount());
        }
    }
    ClearUndoHistory();
    m_selectedCutsceneIndex = m_level.cutscenes.empty() ? -1 : 0;
    m_cutscenePreviewPlaying = false;
    m_cutscenePreviewTime = 0.0f;
    if (!m_level.cutscenes.empty()) {
        FPS_LOG_INFO("Loaded %zu cutscene(s) for scene '%s'", m_level.cutscenes.size(), m_level.name.c_str());
    }
    m_selectedEntityId = m_level.entities.empty() ? 0 : m_level.entities[0].id;
    SetStatus("Active scene: " + entry.name);
}

void EditorApp::SaveActiveScene() {
    if (!m_projectOpen || m_project.scenes.empty()) return;
    if (m_missionPreviewActive) {
        fps::gameplay::CampaignDataManager::RestoreLevelState(m_level, m_missionPreviewRestore);
        m_missionPreviewActive = false;
    }
    m_level.navBakeSettings = m_navSettings;
    if (m_navMesh.IsBuilt()) {
        m_level.packedNavMesh = m_navMesh.GetSerializedData();
    }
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

    try {
        std::error_code iterEc;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, iterEc);
        fs::recursive_directory_iterator end;
        while (!iterEc && it != end) {
            const auto& entry = *it;
            std::error_code entryEc;
            if (entry.is_directory(entryEc) && !entryEc) {
                std::error_code relEc;
                std::string relDir = fs::relative(entry.path(), projectParent, relEc).generic_string();
                if (!relEc && !relDir.empty()) {
                    m_discoveredTextureDirs.push_back(relDir);
                }
                it.increment(iterEc);
                continue;
            }
            if (!entry.is_regular_file(entryEc) || entryEc) {
                it.increment(iterEc);
                continue;
            }
            const std::string ext = ToLowerStr(entry.path().extension().string());
            std::error_code relEc;
            std::string rel = fs::relative(entry.path(), projectParent, relEc).generic_string();
            if (relEc || rel.empty()) rel = entry.path().generic_string();
            const std::string relLower = ToLowerStr(rel);
            const std::string fileName = entry.path().filename().string();

            // Classify for Asset Browser
            AssetBrowserEntry item;
            item.name = fileName;
            item.relPath = rel;
            item.fullPath = entry.path().generic_string();
            item.sizeBytes = entry.file_size(entryEc);
            if (entryEc) item.sizeBytes = 0;

            if (ext == ".gltf" || ext == ".glb" || ext == ".fbx") {
                item.category = "Models";
                m_discoveredModels.push_back(rel);
                m_browserAssets.push_back(std::move(item));
            } else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".hdr") {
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
            it.increment(iterEc);
        }
    } catch (const std::exception& ex) {
        FPS_LOG_ERROR("RefreshAssetDiscovery exception: %s", ex.what());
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
    prioritize("ak47.json");

    for (const auto& fullPath : files) {
        fps::shooting::WeaponConfig cfg;
        if (fps::shooting::LoadWeaponConfigFromFile(fullPath, cfg)) {
            const auto& vm = cfg.viewmodel;
            if (!vm.materialPath.empty()) m_materials.GetOrLoad(vm.materialPath);
            for (const auto& s : vm.materialSlotOverrides) {
                if (!s.empty() && s != fps::shooting::ViewmodelVisualConfig::kDeletedMaterialSlot) m_materials.GetOrLoad(s);
            }
            if (!vm.handsMaterialPath.empty()) m_materials.GetOrLoad(vm.handsMaterialPath);
            for (const auto& s : vm.handsMaterialSlotOverrides) {
                if (!s.empty() && s != fps::shooting::ViewmodelVisualConfig::kDeletedMaterialSlot) m_materials.GetOrLoad(s);
            }
            for (const auto& sock : vm.childSockets) {
                if (!sock.materialPath.empty()) m_materials.GetOrLoad(sock.materialPath);
            }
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
    m_viewportNavMode = ViewportNavMode::None;
    m_vfx.Reset();
    m_piePhysics.Initialize();
    m_scene.BuildPhysicsFromLevel(m_piePhysics, m_level, false, &m_models);
    if (!m_pieCombat.HasRiggedCharacter()) {
        m_pieCombat.LoadEnemyCharacterConfig("Assets/Characters/enemy_soldier.json", m_assetsRoot);
    }
    m_pieCombat.LoadArchetypePresets("Assets/Characters/enemy_archetypes.json", m_assetsRoot);
    m_pieCombat.SpawnFromLevel(m_piePhysics, m_level);
    m_pieGameplay.BuildFromLevel(m_level, &m_piePhysics);
    m_pieGameplay.StartIntroCutsceneIfAny();
    if (!m_pieGameplay.GetObjectives().empty()) {
        glm::vec3 objPts[8];
        const int oc = std::min(static_cast<int>(m_pieGameplay.GetObjectives().size()), 8);
        for (int oi = 0; oi < oc; ++oi) objPts[oi] = m_pieGameplay.GetObjectives()[static_cast<size_t>(oi)].center;
        m_pieCombat.SetObjectiveTargets(objPts, oc);
    }
    m_pieGrenades.Reset();
    m_pieKillFeed.clear();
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

void EditorApp::EnterPieForMission(int missionIndex) {
    if (!m_projectOpen) return;
    if (missionIndex < 0 || missionIndex >= static_cast<int>(m_campaignData.missions.size())) return;
    if (m_inPie) ExitPie();

    // Copy mission definition before potential scene reload
    const fps::gameplay::MissionDefinition mission = m_campaignData.missions[static_cast<size_t>(missionIndex)];

    // Restore any active viewport isolation preview before switching/capturing
    if (m_missionPreviewActive) {
        fps::gameplay::CampaignDataManager::RestoreLevelState(m_level, m_missionPreviewRestore);
        m_missionPreviewActive = false;
    }

    // Auto-open the mission's linked scene if it isn't currently loaded
    if (!mission.linkedSceneName.empty()) {
        const bool alreadyOpen = (m_activeSceneIndex >= 0 &&
                                  m_activeSceneIndex < static_cast<int>(m_project.scenes.size()) &&
                                  m_project.scenes[static_cast<size_t>(m_activeSceneIndex)].name == mission.linkedSceneName);
        if (!alreadyOpen) {
            for (int si = 0; si < static_cast<int>(m_project.scenes.size()); ++si) {
                if (m_project.scenes[static_cast<size_t>(si)].name == mission.linkedSceneName) {
                    OpenSceneByIndex(si);
                    break;
                }
            }
        }
    }

    // Snapshot authored scene state, apply mission isolation, then launch PIE
    m_pieMissionRestore = fps::gameplay::CampaignDataManager::CaptureRestoreState(m_level);
    m_campaignData.ApplyMissionToLevel(mission, m_level);
    m_activePieMissionName = mission.name;

    EnterPie();

    // Override intro cutscene & fire on-start Action List for this specific mission
    if (mission.introCutsceneId != 0) {
        m_pieGameplay.StartCutscene(mission.introCutsceneId);
    }
    if (mission.onStartActionListId != 0) {
        m_pieGameplay.TriggerActionList(mission.onStartActionListId);
    }
    SetStatus("PIE Mission '" + mission.name + "' started (ESC for cursor).");
}

void EditorApp::ExitPie() {
    if (!m_inPie) return;

    m_inPie = false;
    m_weaponPreviewViewMode = 0;
    m_window.SetRelativeMouseMode(false);
    m_pieWeapons.ClearWeapons();
    m_pieGrenades.Reset();
    m_pieGameplay.RestoreDoorTransforms(m_level);
    m_pieGameplay.Reset();
    m_pieKillFeed.clear();
    m_pieCombat.Reset();
    m_vfx.Reset();
    m_piePlayer.Shutdown();
    m_piePhysics.Shutdown();
    if (m_pieMissionRestore.valid) {
        fps::gameplay::CampaignDataManager::RestoreLevelState(m_level, m_pieMissionRestore);
        m_pieMissionRestore = {};
    }
    m_activePieMissionName.clear();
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

    if (m_pieGameplay.IsCutsceneActive()) {
        const auto& cs = m_pieGameplay.GetActiveCutscene();
        if (cs.skippable && (input.jumpPressed || input.menuConfirmPressed || input.pausePressed)) {
            m_pieGameplay.SkipCutscene();
            m_screenEffects.StartFadeIn(0.28f);
            return;
        }
        m_pieGameplay.FixedUpdate(fixedDt, m_piePlayer.GetInterpolatedPosition(1.0f), &m_piePhysics, &m_pieCombat.GetAgents(), m_pieCamera.GetForward(), false);
        m_pieGameplay.ApplyDoorUpdates(m_level, m_scene, m_piePhysics);
        std::string csAudio;
        if (m_pieGameplay.ConsumeRadioAudio(csAudio) && !csAudio.empty()) {
            m_audio.PlayCustom2D(csAudio, fps::audio::SoundId::Pickup, 0.85f, 0.0f);
        }
        m_models.UpdateAnimations(fixedDt, m_level);
        return;
    }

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
    m_pieCombat.SetPlayerInvulnerable(m_piePlayer.HasSlideIFrames());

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
    if (m_weaponPreviewViewMode == 1 || m_weaponPreviewViewMode == 3 || m_weaponPreviewViewMode == 4) {
        effectiveInput.adsHeld = false;
    } else if (m_weaponPreviewViewMode == 2) {
        effectiveInput.adsHeld = true;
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
        fe.isSuppressed = active.config.isSuppressed;
        fe.hasCustomMuzzle = true;
        fe.muzzleViewPos = m_viewmodel.GetMuzzleViewSpacePos(m_pieWeapons);
        fe.muzzleWorldPos = m_viewmodel.GetMuzzleWorldPos(
            m_pieWeapons, m_pieCamera.GetPosition(), m_pieCamera.GetRight(), m_pieCamera.GetUp(), m_pieCamera.GetForward());
        fe.hasCustomShellEject = true;
        fe.shellEjectWorldPos = m_viewmodel.GetShellEjectWorldPos(
            m_pieWeapons, m_pieCamera.GetPosition(), m_pieCamera.GetRight(), m_pieCamera.GetUp(), m_pieCamera.GetForward());
        fe.shellEjectWorldDir = m_viewmodel.GetShellEjectWorldDir(
            m_pieWeapons, m_pieCamera.GetRight(), m_pieCamera.GetUp(), m_pieCamera.GetForward());
        if (stepOut.hitCount > 0 && stepOut.hits[0].valid) {
            fe.hasHitPoint = true;
            fe.hitPoint = stepOut.hits[0].point;
        }
        if (!active.config.audio.fireSound.empty()) {
            fe.customFireSoundPath = active.config.audio.fireSound.c_str();
        }
        m_eventBus.Publish(fe);
        const glm::vec3 suppImpact = fe.hasHitPoint ? fe.hitPoint : (m_pieCamera.GetPosition() + m_pieCamera.GetForward() * 45.0f);
        m_pieCombat.NotifyPlayerShot(m_pieCamera.GetPosition(), suppImpact, active.config.isSuppressed);
    }
    if (stepOut.dryFired && m_pieWeapons.HasActiveWeapon()) {
        const auto& au = m_pieWeapons.GetActiveWeapon().config.audio;
        if (!au.dryFireSound.empty()) m_audio.PlayCustom2D(au.dryFireSound, fps::audio::SoundId::DryFire, 0.75f, 0.04f);
        else m_audio.Play2D(fps::audio::SoundId::DryFire, 0.75f, 0.04f);
    }
    if (stepOut.switchedWeapon && m_pieWeapons.HasActiveWeapon()) {
        const auto& au = m_pieWeapons.GetActiveWeapon().config.audio;
        if (!au.equipSound.empty()) m_audio.PlayCustom2D(au.equipSound, fps::audio::SoundId::Equip, 0.72f, 0.04f);
        else m_audio.Play2D(fps::audio::SoundId::Equip, 0.72f, 0.04f);
    }

    if ((stepOut.startedReload || stepOut.finishedReload) && m_pieWeapons.HasActiveWeapon()) {
        const auto& active = m_pieWeapons.GetActiveWeapon();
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
            if (m_pieGameplay.ApplyBarrelHit(m_piePhysics, hit.entityId, hit.finalDamage)) {
                m_hitmarkerTimer = 0.14f;
                m_hitmarkerHeadshot = false;
            } else {
                m_pieCombat.ApplyEnemyHit(m_piePhysics, m_eventBus, hit.entityId, hit.zone, hit.finalDamage, hit.point, hit.normal);
                m_hitmarkerTimer = 0.18f;
                m_hitmarkerHeadshot = (hit.zone == fps::physics::HitboxZone::Head);
            }
        } else {
            m_eventBus.Publish(fps::core::HitConfirmedEvent{
                .entityId = 0, .zone = fps::physics::HitboxZone::None, .surfaceType = hit.surfaceType, .damage = 0.0f,
                .hitPoint = hit.point, .hitNormal = hit.normal, .isHitbox = false, .isHeadshot = false, .isKill = false
            });
        }
    }

    // Player grenade throw (G) + step active grenades (player + enemy cover grenades)
    if (input.grenadePressed && m_window.IsRelativeMouseMode()) {
        if (m_pieGrenades.ThrowGrenade(m_pieCamera.GetPosition(), m_pieCamera.GetForward())) {
            m_audio.Play2D(fps::audio::SoundId::MeleeSwing, 0.7f, 0.08f);
        }
    }
    fps::shooting::GrenadeExplosion pieExps[4];
    const int pieExpCount = m_pieGrenades.FixedUpdate(m_piePhysics, fixedDt, pieExps, 4);
    for (int ei = 0; ei < pieExpCount; ++ei) {
        const auto& exp = pieExps[ei];
        m_audio.PlaySpatial(fps::audio::SoundId::Explosion, exp.position, 1.0f, 0.08f, 45.0f);
        m_vfx.SpawnExplosion(exp.position);
        m_vfx.SpawnImpactDecal(exp.position, {0.0f, 1.0f, 0.0f}, false, false, fps::physics::SurfaceType::Generic);
        const int enemiesHit = m_pieCombat.ApplyRadialExplosion(m_piePhysics, m_eventBus, exp.position, exp.radius, exp.maxDamage);
        m_pieGameplay.TriggerBarrelsInRadius(exp.position, exp.radius, 0.14f);
        if (enemiesHit > 0 && !exp.isEnemy) {
            m_hitmarkerTimer = 0.25f;
            m_hitmarkerHeadshot = true;
        }
        if (exp.isEnemy) {
            m_pieCombat.ApplyPlayerRadialExplosion(m_piePhysics, m_eventBus, exp.position, exp.radius, exp.maxDamage, m_pieCamera.GetPosition());
        }
        const float distToPlayer = glm::length(m_pieCamera.GetPosition() - exp.position);
        if (distToPlayer < 16.0f) {
            m_screenEffects.AddShake(1.0f - distToPlayer / 16.0f, 0.06f);
        }
    }

    // Step GameplaySystem (Pickups, Explosive Barrels, Triggers, Interaction Points, Action Lists, Level End)
    {
        const auto gpEv = m_pieGameplay.FixedUpdate(
            fixedDt,
            m_piePlayer.GetInterpolatedPosition(1.0f),
            &m_piePhysics,
            &m_pieCombat.GetAgents(),
            m_pieCamera.GetForward(),
            m_window.IsRelativeMouseMode() && input.interactPressed);
        if (gpEv.pickedUpSupply || gpEv.pickedUpLoot) {
            if (gpEv.ammoRefills > 0) m_pieWeapons.RefillAllAmmo();
            if (gpEv.grenadesAdded > 0) m_pieGrenades.AddGrenades(gpEv.grenadesAdded);
            if (gpEv.healthAdded > 0.0f) m_pieCombat.HealPlayer(gpEv.healthAdded);
            if (gpEv.armorAdded > 0.0f) m_pieCombat.AddPlayerArmor(gpEv.armorAdded);
            m_audio.Play2D(fps::audio::SoundId::Pickup, 0.75f, 0.04f);
            if (gpEv.pickupLabel) {
                m_pieKillFeed.insert(m_pieKillFeed.begin(), {gpEv.pickupLabel, false, 2.8f});
                if (m_pieKillFeed.size() > 4) m_pieKillFeed.resize(4);
            }
        }
        if (gpEv.interacted) {
            m_audio.Play2D(fps::audio::SoundId::Pickup, 0.72f, 0.04f);
        }
        fps::scene::ExplosiveBarrelDetonation barrelExps[4];
        const int bExpCount = m_pieGameplay.ConsumeBarrelDetonations(barrelExps, 4);
        for (int bi = 0; bi < bExpCount; ++bi) {
            const auto& be = barrelExps[bi];
            m_audio.PlaySpatial(fps::audio::SoundId::Explosion, be.position, 1.0f, 0.08f, 45.0f);
            m_vfx.SpawnExplosion(be.position);
            m_vfx.SpawnImpactDecal(be.position, {0.0f, 1.0f, 0.0f}, false, false, fps::physics::SurfaceType::Generic);
            m_pieCombat.ApplyRadialExplosion(m_piePhysics, m_eventBus, be.position, be.radius, be.maxDamage);
            m_pieCombat.ApplyPlayerRadialExplosion(m_piePhysics, m_eventBus, be.position, be.radius, be.maxDamage * 0.55f, m_pieCamera.GetPosition());
            const float dPlayer = glm::length(m_pieCamera.GetPosition() - be.position);
            if (dPlayer < 18.0f) {
                m_screenEffects.AddShake(1.0f - dPlayer / 18.0f, 0.08f);
            }
        }
        fps::scene::AiMoveCommand moveCmds[8];
        const int moveCmdCount = m_pieGameplay.ConsumeAiMoveCommands(moveCmds, 8);
        for (int mi = 0; mi < moveCmdCount; ++mi) {
            m_pieCombat.CommandMoveAgentsTo(moveCmds[mi].aiEntityId,
                                            moveCmds[mi].filterTeam,
                                            moveCmds[mi].destination,
                                            moveCmds[mi].onlyIfNotEngaged,
                                            &m_navMesh);
        }
        fps::scene::SpawnEnemiesCommand spawnCmds[8];
        const int spawnCmdCount = m_pieGameplay.ConsumeSpawnEnemiesCommands(spawnCmds, 8);
        for (int si = 0; si < spawnCmdCount; ++si) {
            m_pieCombat.SpawnEnemiesFromEvent(m_piePhysics, spawnCmds[si].spawnEntityId, spawnCmds[si].filterTeam);
        }
        fps::scene::WaveSpawnCommand waveCmds[8];
        const int waveCmdCount = m_pieGameplay.ConsumeWaveSpawnCommands(waveCmds, 8);
        for (int wi = 0; wi < waveCmdCount; ++wi) {
            m_pieCombat.SpawnWaveEnemyFromPoint(m_piePhysics, waveCmds[wi].spawnPointEntityId, waveCmds[wi].waveManagerEntityId);
        }
        m_pieGameplay.ApplyDoorUpdates(m_level, m_scene, m_piePhysics);
        std::string radioClip;
        if (m_pieGameplay.ConsumeRadioAudio(radioClip)) {
            if (!radioClip.empty()) {
                m_audio.PlayCustom2D(radioClip, fps::audio::SoundId::Pickup, 0.80f, 0.0f);
            } else {
                m_audio.Play2D(fps::audio::SoundId::Pickup, 0.45f, 0.02f);
            }
        }
        glm::vec3 cpOverridePos{0.0f};
        bool cpUseOverride = false;
        std::string cpLabel;
        if (m_pieGameplay.ConsumePendingCheckpoint(cpOverridePos, cpUseOverride, cpLabel)) {
            fps::scene::CheckpointSnapshot snap{};
            snap.playerPos = cpUseOverride ? cpOverridePos : m_piePlayer.GetInterpolatedPosition(1.0f);
            snap.playerYaw = m_pieCamera.GetYaw();
            snap.playerHealth = m_pieCombat.GetPlayerHealth().health;
            snap.playerArmor = m_pieCombat.GetPlayerHealth().armor;
            snap.label = cpLabel;
            m_pieGameplay.CommitCheckpoint(snap);
        }
    }

    glm::vec3 pieGrenadePos[8];
    const int pieGrenadeCount = m_pieGrenades.GetActiveGrenadePositions(pieGrenadePos, 8);
    m_pieCombat.NotifyActiveGrenades(pieGrenadePos, pieGrenadeCount);
    m_pieCombat.FixedUpdate(m_piePhysics, m_eventBus, fixedDt, m_pieCamera.GetPosition(), &m_navMesh);
    fps::scene::EnemyGrenadeThrow pieThrows[4];
    const int pieThrowCount = m_pieCombat.ConsumeEnemyGrenadeThrows(pieThrows, 4);
    for (int ti = 0; ti < pieThrowCount; ++ti) {
        m_pieGrenades.ThrowEnemyGrenade(pieThrows[ti].origin, pieThrows[ti].velocity, 2.4f);
    }
    m_pieHudPulse += fixedDt;
    for (auto it = m_pieKillFeed.begin(); it != m_pieKillFeed.end(); ) {
        it->timeRemaining -= fixedDt;
        if (it->timeRemaining <= 0.0f) it = m_pieKillFeed.erase(it);
        else ++it;
    }
    if (m_pieCombat.ConsumePlayerRespawnRequest()) {
        if (m_pieGameplay.HasCheckpoint()) {
            const auto cp = m_pieGameplay.GetCheckpoint();
            m_piePlayer.Initialize(m_piePhysics, cp.playerPos);
            m_pieCamera.SetYawPitch(cp.playerYaw, 0.0f);
            m_pieCombat.RestorePlayerState(std::max(cp.playerHealth, 65.0f), cp.playerArmor);
            m_pieGameplay.RestoreFromCheckpoint(cp);
        } else {
            m_piePlayer.Initialize(m_piePhysics, m_scene.FindPlayerSpawn(m_level));
        }
    }

    m_vfx.FixedUpdate(fixedDt);
    m_models.UpdateAnimations(fixedDt, m_level);
    {
        fps::renderer::ViewmodelMotionInput vmMotion{};
        if (m_window.IsRelativeMouseMode()) {
            vmMotion.lookDelta = input.lookDelta;
            vmMotion.moveInput = input.moveVec2;
            vmMotion.sprinting = input.sprintHeld;
        }
        vmMotion.horizontalSpeed = m_piePlayer.GetHorizontalSpeed();
        vmMotion.grounded = m_piePlayer.IsGrounded();
        vmMotion.crouching = m_piePlayer.IsCrouching();
        vmMotion.sliding = m_piePlayer.IsSliding();
        if (m_weaponPreviewViewMode == 3) {
            vmMotion.grounded = true;
            vmMotion.sprinting = true;
            vmMotion.crouching = false;
            vmMotion.sliding = false;
            vmMotion.horizontalSpeed = 7.0f;
        } else if (m_weaponPreviewViewMode == 4) {
            vmMotion.grounded = true;
            vmMotion.sprinting = false;
            vmMotion.crouching = true;
            vmMotion.sliding = false;
        }
        m_viewmodel.Update(fixedDt, m_pieWeapons, m_models, vmMotion);
    }
    m_hitmarkerTimer = std::max(0.0f, m_hitmarkerTimer - fixedDt);
    m_scene.FixedUpdate(fixedDt);
}

void EditorApp::RenderViewport(float alpha) {
    if (!m_viewportFbo.Resize(m_viewportWidth, m_viewportHeight)) {
        return;
    }

    ApplyLevelEnvironment();
    m_renderer.SetSkyboxEnabled(true);
    m_viewportFbo.Bind();
    m_renderer.SetViewport(m_viewportWidth, m_viewportHeight);

    const float aspect = static_cast<float>(m_viewportWidth) / static_cast<float>(std::max(m_viewportHeight, 1));
    m_renderer.BeginFrame();

    if (m_inPie) {
        const bool inCutscene = m_pieGameplay.IsCutsceneActive();
        glm::vec3 eyePos = m_piePlayer.GetInterpolatedEyePosition(alpha);
        if (inCutscene) {
            const auto& cs = m_pieGameplay.GetActiveCutscene();
            glm::vec3 dir = cs.camLookAt - cs.camPos;
            const float len = glm::length(dir);
            dir = (len > 1e-4f) ? (dir / len) : glm::vec3{0.0f, 0.0f, -1.0f};
            m_pieCamera.SetPosition(cs.camPos);
            m_pieCamera.SetYawPitch(std::atan2(dir.x, -dir.z), std::asin(std::clamp(dir.y, -0.999f, 0.999f)));
            m_pieCamera.SetRecoilOffset({0.0f, 0.0f});
            m_pieCamera.SetRollOffset(0.0f);
            m_pieCamera.SetPerspective(cs.camFovDeg, aspect, 0.08f, 250.0f);
            eyePos = cs.camPos;
        } else {
            const glm::vec3 bob = m_viewmodel.GetCameraBobOffset();
            eyePos = m_piePlayer.GetInterpolatedEyePosition(alpha)
                + m_pieCamera.GetRight() * bob.x
                + glm::vec3{0.0f, bob.y, 0.0f};
            m_pieCamera.SetPosition(eyePos);
            m_pieCamera.SetRecoilOffset(m_pieWeapons.GetRecoilRadians() + m_screenEffects.GetShakeYawPitchRad());
            m_pieCamera.SetRollOffset(m_screenEffects.GetShakeRollRad());
            m_pieCamera.SetPerspective(m_pieWeapons.GetCurrentFov(75.0f) + m_screenEffects.GetFovKickDeg(), aspect, 0.08f, 250.0f);
        }

        m_scene.SubmitDraws(m_renderer, m_level, &m_pieWeapons.GetBallistics(), false, 0, &m_materials);
        m_models.SubmitDraws(m_renderer, m_level, false, 0, -1, &m_materials, m_pieCamera.GetPosition(), true, false, &m_scene.GetLightmapTexture(), &m_scene.GetLightmapPages());
        m_pieGameplay.SubmitDraws(m_renderer);
        m_pieCombat.SubmitDraws(m_renderer, &m_level.lightProbes);
        if (m_showCoverDebug) {
            m_pieCombat.SubmitCoverDebug(m_renderer);
        }
        m_pieGrenades.SubmitDraws(m_renderer);
        m_vfx.SubmitDraws(m_renderer);
        if (!inCutscene) {
            fps::renderer::AmbientCubeProbe vmProbe{};
            if (m_level.lightProbes.IsValid()) {
                const auto lp = m_level.lightProbes.SampleTrilinear(eyePos);
                for (int f = 0; f < 6; ++f) vmProbe.faces[f] = lp.faces[f];
                vmProbe.skyVisibility = lp.skyVisibility;
                vmProbe.valid = true;
            }
            m_renderer.SetViewmodelProbe(vmProbe);
            m_viewmodel.SubmitDraws(m_renderer, m_pieWeapons, &m_models, &m_materials);
        }
        m_renderer.Flush(m_pieCamera, 60.0f);

        if (inCutscene) {
            const auto& cs = m_pieGameplay.GetActiveCutscene();
            const float prog = (cs.totalDurationSec > 0.01f) ? (cs.elapsedSec / cs.totalDurationSec) : 1.0f;
            m_uiRenderer.RenderCutsceneOverlay(m_viewportWidth, m_viewportHeight, cs.letterbox, cs.speaker.c_str(), cs.subtitle.c_str(), cs.skippable, prog);
        } else {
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
        uiCtx.playerArmor = m_pieCombat.GetPlayerHealth().armor;
        uiCtx.playerMaxArmor = m_pieCombat.GetPlayerHealth().maxArmor;
        uiCtx.kills = m_pieKills;
        uiCtx.grenades = m_pieGrenades.GetGrenadeCount();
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

        // Directional damage indicator, incoming enemy grenade warning & kill feed in PIE
        {
            fps::ui::CombatHudFeedback cfb{};
            auto computeRelAngle = [&](const glm::vec3& worldTarget) -> float {
                const glm::vec3 toSrc = worldTarget - m_pieCamera.GetPosition();
                const glm::vec2 toXZ{toSrc.x, toSrc.z};
                const glm::vec3 camFwd = m_pieCamera.GetForward();
                const glm::vec3 camRight = m_pieCamera.GetRight();
                const glm::vec2 fwdXZ{camFwd.x, camFwd.z};
                const glm::vec2 rightXZ{camRight.x, camRight.z};
                return std::atan2(glm::dot(toXZ, rightXZ), glm::dot(toXZ, fwdXZ));
            };
            if (m_pieCombat.HasRecentDamageSource()) {
                cfb.damageAlpha = m_pieCombat.GetPlayerDamageFlash();
                cfb.damageAngleRad = computeRelAngle(m_pieCombat.GetLastDamageSourcePos());
            }
            glm::vec3 nearGrenPos{0.0f};
            if (m_pieGrenades.FindNearestEnemyGrenade(m_pieCamera.GetPosition(), 8.5f, nearGrenPos)) {
                cfb.incomingGrenade = true;
                cfb.incomingGrenadeAngleRad = computeRelAngle(nearGrenPos);
                cfb.grenadePulsePhase = m_pieHudPulse;
            }
            if (m_pieWeapons.HasActiveWeapon() && m_pieWeapons.GetActiveWeapon().config.handling.adsFov <= 38.0f) {
                m_uiRenderer.RenderScopeOverlay(m_viewportWidth, m_viewportHeight, m_pieWeapons.GetAdsAlpha());
            }
            const float pieHpFrac = m_pieCombat.GetPlayerHealth().GetFraction();
            cfb.lowHealthAlpha = (pieHpFrac < 0.35f) ? std::clamp((0.35f - pieHpFrac) / 0.35f, 0.0f, 1.0f) : 0.0f;
            cfb.lowHealthPulsePhase = m_pieHudPulse;
            cfb.killFeed = m_pieKillFeed.empty() ? nullptr : m_pieKillFeed.data();
            cfb.killFeedCount = static_cast<int>(m_pieKillFeed.size());
            m_uiRenderer.RenderCombatFeedback(m_viewportWidth, m_viewportHeight, cfb);

            // Render Action List Waypoints, Objective Text, Danger / Complete Banners & Interaction Prompt in PIE
            {
                fps::ui::WaypointMarker wps[12];
                int wpCount = 0;
                for (const auto& le : m_pieGameplay.GetLevelEnds()) {
                    if (wpCount >= 12) break;
                    wps[wpCount] = {le.center + glm::vec3{0.0f, 1.8f, 0.0f}, le.unlocked ? "EXTRACT" : "LOCKED", static_cast<uint8_t>(le.unlocked ? 0 : 1), le.unlocked};
                    ++wpCount;
                }
                for (const auto& oz : m_pieGameplay.GetObjectives()) {
                    if (wpCount >= 12) break;
                    wps[wpCount] = {oz.center + glm::vec3{0.0f, 2.2f, 0.0f}, oz.label.c_str(), 1, oz.contested};
                    ++wpCount;
                }
                for (const auto& sm : m_pieGameplay.GetScriptedMarkers()) {
                    if (wpCount >= 12) break;
                    wps[wpCount] = {sm.worldPos + glm::vec3{0.0f, 1.8f, 0.0f}, sm.label.c_str(), sm.kind, true};
                    ++wpCount;
                }
                if (wpCount > 0) {
                    const glm::mat4 vp = m_pieCamera.GetProjectionMatrix() * m_pieCamera.GetViewMatrix();
                    m_uiRenderer.RenderWaypoints(m_viewportWidth, m_viewportHeight, vp, m_pieCamera.GetPosition(), wps, wpCount, m_pieHudPulse);
                }

                const auto& scriptedObj = m_pieGameplay.GetScriptedObjectiveText();
                if (scriptedObj.active && !scriptedObj.title.empty()) {
                    fps::ui::MissionTrackerState mt{};
                    mt.objectiveTitle = scriptedObj.title.c_str();
                    mt.objectiveDetail = scriptedObj.detail.c_str();
                    mt.isExtractionReady = scriptedObj.completed;
                    m_uiRenderer.RenderMissionTracker(m_viewportWidth, m_viewportHeight, mt);
                }

                const auto& bn = m_pieGameplay.GetScriptedBanner();
                if (bn.active && !bn.message.empty()) {
                    const float fadeIn = std::clamp((bn.duration - bn.timer) / 0.2f, 0.0f, 1.0f);
                    const float fadeOut = std::clamp(bn.timer / 0.45f, 0.0f, 1.0f);
                    m_uiRenderer.RenderAlertBanner(m_viewportWidth, m_viewportHeight, bn.message.c_str(), std::min(fadeIn, fadeOut), bn.isCompletion);
                }

                const auto& ip = m_pieGameplay.GetActiveInteraction();
                m_input.SetTouchInteractAvailable(ip.active && !ip.prompt.empty());
                if (ip.active && !ip.prompt.empty()) {
                    m_uiRenderer.RenderInteractionPrompt(m_viewportWidth, m_viewportHeight, "E", ip.prompt.c_str(), m_input.GetTouchHud().visible);
                }
                const auto& rc = m_pieGameplay.GetRadioComms();
                if (rc.active && !rc.message.empty()) {
                    const float fadeIn = std::clamp((rc.duration - rc.timer) / 0.2f, 0.0f, 1.0f);
                    const float fadeOut = std::clamp(rc.timer / 0.45f, 0.0f, 1.0f);
                    m_uiRenderer.RenderRadioComms(m_viewportWidth, m_viewportHeight, rc.speaker.c_str(), rc.message.c_str(), std::min(fadeIn, fadeOut));
                }
                const auto& ct = m_pieGameplay.GetCheckpointToast();
                if (ct.active && !ct.label.empty()) {
                    const float fadeIn = std::clamp((ct.duration - ct.timer) / 0.2f, 0.0f, 1.0f);
                    const float fadeOut = std::clamp(ct.timer / 0.5f, 0.0f, 1.0f);
                    m_uiRenderer.RenderCheckpointToast(m_viewportWidth, m_viewportHeight, ct.label.c_str(), std::min(fadeIn, fadeOut));
                }
            }
        }
        }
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
            ps.sceneName = !m_level.name.empty() ? m_level.name.c_str() : "UNTITLED";
            m_uiRenderer.RenderProfilerOverlay(m_viewportWidth, m_viewportHeight, ps);
        }
        m_uiRenderer.RenderScreenFade(m_viewportWidth, m_viewportHeight, m_screenEffects.GetFadeOverlayColor());
    } else {
        m_editorCamera.SetPerspective(70.0f, aspect, 0.1f, 300.0f);
        m_scene.SubmitDraws(m_renderer, m_level, nullptr, true, m_selectedEntityId, &m_materials);
        m_models.SubmitDraws(m_renderer, m_level, false, 0, -1, &m_materials, m_editorCamera.GetPosition(), m_enableLodPreview, m_showColliders, &m_scene.GetLightmapTexture(), &m_scene.GetLightmapPages());
        if (m_showLightProbes && m_level.lightProbes.IsValid()) {
            const auto& g = m_level.lightProbes;
            const glm::vec3 span = glm::max(g.boundsMax - g.boundsMin, glm::vec3{0.001f});
            const int step = (g.probes.size() > 1500) ? 2 : 1;
            for (int y = 0; y < g.countY; y += 1) {
                const float fy = (g.countY > 1) ? (static_cast<float>(y) / static_cast<float>(g.countY - 1)) : 0.5f;
                for (int z = 0; z < g.countZ; z += step) {
                    const float fz = (g.countZ > 1) ? (static_cast<float>(z) / static_cast<float>(g.countZ - 1)) : 0.5f;
                    for (int x = 0; x < g.countX; x += step) {
                        const float fx = (g.countX > 1) ? (static_cast<float>(x) / static_cast<float>(g.countX - 1)) : 0.5f;
                        const glm::vec3 pPos = g.boundsMin + glm::vec3{fx, fy, fz} * span;
                        const size_t idx = static_cast<size_t>(x) +
                            static_cast<size_t>(g.countX) * (static_cast<size_t>(z) + static_cast<size_t>(g.countZ) * static_cast<size_t>(y));
                        const auto& pr = g.probes[idx];
                        glm::vec3 avg(0.0f);
                        for (int f = 0; f < 6; ++f) avg += pr.faces[f];
                        avg /= 6.0f;
                        glm::mat4 pm = glm::scale(glm::translate(glm::mat4(1.0f), pPos), glm::vec3{0.14f});
                        m_renderer.Submit({
                            .mesh = &m_matPreviewSphere,
                            .texture = &m_matPreviewWhiteTex,
                            .model = pm,
                            .tint = glm::vec4(glm::clamp(avg * 1.4f, glm::vec3(0.05f), glm::vec3(1.0f)), 1.0f),
                            .boundingRadius = 0.25f,
                            .castShadow = false
                        });
                    }
                }
            }
        }
        m_renderer.Flush(m_editorCamera, 60.0f);
        if (m_showNavOverlay && m_navMesh.HasDebugOverlay()) {
            RenderNavMeshOverlay();
        }
        RenderTriggerVolumesOverlay();
        RenderSelectionMeshOutline();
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
    const bool prevSky = m_renderer.IsSkyboxEnabled();
    m_renderer.SetShadowsEnabled(false);
    m_renderer.SetSkyboxEnabled(false);

    // 3-point studio lighting so character & weapon read clearly regardless of level lighting
    {
        fps::renderer::SceneLight key{};
        key.position = {2.2f, 2.8f, 2.6f};
        key.color = {1.0f, 0.97f, 0.92f};
        key.intensity = 3.2f;
        key.range = 14.0f;
        m_renderer.SubmitLight(key);

        fps::renderer::SceneLight fill{};
        fill.position = {-2.4f, 1.8f, 2.0f};
        fill.color = {0.78f, 0.86f, 1.0f};
        fill.intensity = 1.8f;
        fill.range = 14.0f;
        m_renderer.SubmitLight(fill);

        fps::renderer::SceneLight rim{};
        rim.position = {-1.2f, 2.4f, -2.6f};
        rim.color = {0.70f, 0.85f, 1.0f};
        rim.intensity = 2.2f;
        rim.range = 14.0f;
        m_renderer.SubmitLight(rim);
    }

    // Neutral studio ambient probe so PBR/MobileDiffuse materials are never pitch-black in preview
    fps::renderer::AmbientCubeProbe studioProbe{};
    studioProbe.valid = true;
    studioProbe.faces[0] = {0.58f, 0.58f, 0.62f}; // +X
    studioProbe.faces[1] = {0.48f, 0.50f, 0.56f}; // -X
    studioProbe.faces[2] = {0.72f, 0.74f, 0.78f}; // +Y (sky)
    studioProbe.faces[3] = {0.32f, 0.32f, 0.35f}; // -Y (ground bounce)
    studioProbe.faces[4] = {0.62f, 0.60f, 0.60f}; // +Z (front)
    studioProbe.faces[5] = {0.46f, 0.48f, 0.54f}; // -Z (back)
    studioProbe.skyVisibility = 1.0f;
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
    m_renderer.SetSkyboxEnabled(prevSky);

    fps::renderer::Framebuffer::Unbind();
}

void EditorApp::RenderWeaponPreview(float dt) {
    if (m_level.weapons.empty()) return;
    m_selectedWeaponIndex = std::clamp(m_selectedWeaponIndex, 0, static_cast<int>(m_level.weapons.size()) - 1);
    const auto& w = m_level.weapons[m_selectedWeaponIndex];

    const int wPx = std::max(m_weaponPreviewWidth, 128);
    const int hPx = std::max(m_weaponPreviewHeight, 128);
    if (!m_weaponPreviewFbo.Resize(wPx, hPx)) return;

    // Advance test-fire preview VFX timers
    if (m_weaponPreviewFlashTimer > 0.0f) {
        m_weaponPreviewFlashTimer = std::max(0.0f, m_weaponPreviewFlashTimer - dt);
    }
    if (m_weaponPreviewShellTimer > 0.0f) {
        m_weaponPreviewShellTimer = std::max(0.0f, m_weaponPreviewShellTimer - dt);
        m_weaponPreviewShellVel.y -= 9.81f * dt;
        m_weaponPreviewShellPos += m_weaponPreviewShellVel * dt;
    }

    m_weaponPreviewFbo.Bind();
    m_renderer.SetViewport(wPx, hPx);
    m_renderer.BeginFrame();

    const float aspect = static_cast<float>(wPx) / static_cast<float>(hPx);
    glm::mat4 weaponRoot(1.0f);

    if (m_weaponPreviewCamMode == 1 || m_weaponPreviewCamMode == 2) {
        // First-Person camera preview (Hip or ADS)
        m_weaponPreviewCamera.SetPosition({0.0f, 0.0f, 0.0f});
        m_weaponPreviewCamera.SetYawPitch(0.0f, 0.0f);
        const float fov = (m_weaponPreviewCamMode == 2) ? w.handling.adsFov : 75.0f;
        m_weaponPreviewCamera.SetPerspective(fov, aspect, 0.01f, 50.0f);
        const glm::vec3 off = (m_weaponPreviewCamMode == 2) ? w.viewmodel.adsOffset : w.handling.viewmodelOffset;
        weaponRoot = glm::translate(glm::mat4(1.0f), off);
    } else {
        // 3D Orbit camera around weapon
        const float cp = std::cos(m_weaponPreviewPitch);
        const glm::vec3 camPos{
            m_weaponPreviewTarget.x + std::sin(m_weaponPreviewYaw) * cp * m_weaponPreviewDist,
            m_weaponPreviewTarget.y + std::sin(m_weaponPreviewPitch) * m_weaponPreviewDist,
            m_weaponPreviewTarget.z + std::cos(m_weaponPreviewYaw) * cp * m_weaponPreviewDist
        };
        m_weaponPreviewCamera.SetPosition(camPos);
        const glm::vec3 toTarget = glm::normalize(m_weaponPreviewTarget - camPos);
        const float yaw = std::atan2(toTarget.x, -toTarget.z);
        const float pitch = std::asin(std::clamp(toTarget.y, -0.99f, 0.99f));
        m_weaponPreviewCamera.SetYawPitch(yaw, pitch);
        m_weaponPreviewCamera.SetPerspective(45.0f, aspect, 0.01f, 50.0f);
    }

    // Studio key + fill lights so PBR textures/metallics read clearly in preview
    {
        fps::renderer::SceneLight key{};
        key.position = {1.2f, 1.4f, 1.2f};
        key.color = {1.0f, 0.97f, 0.92f};
        key.intensity = 2.6f;
        key.range = 8.0f;
        m_renderer.SubmitLight(key);

        fps::renderer::SceneLight rim{};
        rim.position = {-1.4f, 0.7f, -1.2f};
        rim.color = {0.65f, 0.80f, 1.0f};
        rim.intensity = 1.8f;
        rim.range = 8.0f;
        m_renderer.SubmitLight(rim);
    }

    const bool prevShadows = m_renderer.IsShadowsEnabled();
    const bool prevSky = m_renderer.IsSkyboxEnabled();
    m_renderer.SetShadowsEnabled(false);
    m_renderer.SetSkyboxEnabled(false);

    // 3-point studio lighting so character & weapon read clearly regardless of level lighting
    {
        fps::renderer::SceneLight key{};
        key.position = {2.2f, 2.8f, 2.6f};
        key.color = {1.0f, 0.97f, 0.92f};
        key.intensity = 3.2f;
        key.range = 14.0f;
        m_renderer.SubmitLight(key);

        fps::renderer::SceneLight fill{};
        fill.position = {-2.4f, 1.8f, 2.0f};
        fill.color = {0.78f, 0.86f, 1.0f};
        fill.intensity = 1.8f;
        fill.range = 14.0f;
        m_renderer.SubmitLight(fill);

        fps::renderer::SceneLight rim{};
        rim.position = {-1.2f, 2.4f, -2.6f};
        rim.color = {0.70f, 0.85f, 1.0f};
        rim.intensity = 2.2f;
        rim.range = 14.0f;
        m_renderer.SubmitLight(rim);
    }

    // Neutral studio ambient probe so PBR/MobileDiffuse materials are never pitch-black in preview
    fps::renderer::AmbientCubeProbe studioProbe{};
    studioProbe.valid = true;
    studioProbe.faces[0] = {0.58f, 0.58f, 0.62f}; // +X
    studioProbe.faces[1] = {0.48f, 0.50f, 0.56f}; // -X
    studioProbe.faces[2] = {0.72f, 0.74f, 0.78f}; // +Y (sky)
    studioProbe.faces[3] = {0.32f, 0.32f, 0.35f}; // -Y (ground bounce)
    studioProbe.faces[4] = {0.62f, 0.60f, 0.60f}; // +Z (front)
    studioProbe.faces[5] = {0.46f, 0.48f, 0.54f}; // -Z (back)
    studioProbe.skyVisibility = 1.0f;

    // Update Weapon & Hands preview skeletal animators
    const glm::mat4* previewWeaponBones = nullptr;
    int previewWeaponBoneCount = 0;
    if (!w.viewmodel.modelPath.empty()) {
        if (const auto* mdl = m_models.GetOrLoad(w.viewmodel.modelPath, w.viewmodel.textureDir); mdl && mdl->HasSkinning()) {
            const std::string key = w.id + "|" + w.viewmodel.modelPath + "|" + w.viewmodel.textureDir;
            const auto& clips = mdl->GetSkeleton().clips;
            if (m_weaponPreviewBoundKey != key) {
                m_weaponPreviewBoundKey = key;
                m_weaponPreviewAnimator.SetSkeleton(&mdl->GetSkeleton());
                const int defClip = (w.viewmodel.idleClipIndex >= 0 && w.viewmodel.idleClipIndex < static_cast<int>(clips.size()))
                    ? w.viewmodel.idleClipIndex : 0;
                m_weaponAnimClipIndex = defClip;
                if (!clips.empty()) {
                    m_weaponPreviewAnimator.PlayRange(defClip, w.viewmodel.idleRange.x, w.viewmodel.idleRange.y, m_weaponAnimLoop);
                }
            }
            m_weaponPreviewAnimator.SetPlaying(m_weaponAnimPlaying);
            m_weaponPreviewAnimator.SetSpeed(std::max(m_weaponAnimPreviewSpeed * w.viewmodel.animSpeed, 0.05f));
            m_weaponPreviewAnimator.Update(dt);
            if (m_weaponPreviewAnimator.GetBoneCount() > 0) {
                previewWeaponBones = m_weaponPreviewAnimator.GetFinalBoneMatrices().data();
                previewWeaponBoneCount = m_weaponPreviewAnimator.GetBoneCount();
            }
        }
    }

    const glm::mat4* previewHandsBones = nullptr;
    int previewHandsBoneCount = 0;
    if (m_weaponShowHandsInPreview && !w.viewmodel.handsModelPath.empty()) {
        if (const auto* hMdl = m_models.GetOrLoad(w.viewmodel.handsModelPath, w.viewmodel.handsTextureDir); hMdl && hMdl->HasSkinning()) {
            const std::string hKey = w.id + "|" + w.viewmodel.handsModelPath + "|" + w.viewmodel.handsTextureDir;
            const auto& hClips = hMdl->GetSkeleton().clips;
            if (m_weaponPreviewHandsBoundKey != hKey) {
                m_weaponPreviewHandsBoundKey = hKey;
                m_weaponPreviewHandsAnimator.SetSkeleton(&hMdl->GetSkeleton());
                m_weaponAnimHandsClipIndex = 0;
                if (!hClips.empty()) {
                    m_weaponPreviewHandsAnimator.Play(0, m_weaponAnimLoop);
                }
            }
            m_weaponPreviewHandsAnimator.SetPlaying(m_weaponAnimPlaying);
            m_weaponPreviewHandsAnimator.SetSpeed(std::max(m_weaponAnimPreviewSpeed * w.viewmodel.animSpeed, 0.05f));
            m_weaponPreviewHandsAnimator.Update(dt);
            if (m_weaponPreviewHandsAnimator.GetBoneCount() > 0) {
                previewHandsBones = m_weaponPreviewHandsAnimator.GetFinalBoneMatrices().data();
                previewHandsBoneCount = m_weaponPreviewHandsAnimator.GetBoneCount();
            }
        }
    }

    // Render weapon (+ optional hands + custom child sockets) using the exact same runtime Viewmodel path
    if (m_weaponShowHandsInPreview) {
        m_viewmodel.SubmitConfigDraws(m_renderer, w, weaponRoot, &m_models, &m_materials, false, false,
                                      previewWeaponBones, previewWeaponBoneCount,
                                      previewHandsBones, previewHandsBoneCount);
    } else {
        auto copyCfg = w;
        copyCfg.viewmodel.handsModelPath.clear();
        m_viewmodel.SubmitConfigDraws(m_renderer, copyCfg, weaponRoot, &m_models, &m_materials, false, false,
                                      previewWeaponBones, previewWeaponBoneCount, nullptr, 0);
    }

    auto submitMarker = [&](const glm::vec3& localPos, const glm::vec3& size, const glm::vec4& color) {
        glm::mat4 m = glm::translate(weaponRoot, localPos);
        m = glm::scale(m, size);
        m_renderer.Submit({
            .mesh = &m_matPreviewCube,
            .texture = &m_matPreviewWhiteTex,
            .model = m,
            .tint = color,
            .boundingRadius = 1.0f
        });
    };

    auto submitRayBar = [&](const glm::vec3& localStart, const glm::vec3& localDir, float length, float thickness, const glm::vec4& color) {
        const float dLen = glm::length(localDir);
        if (dLen < 1e-4f) return;
        const glm::vec3 fwd = localDir / dLen;
        const glm::vec3 refUp = (std::abs(fwd.y) > 0.95f) ? glm::vec3{1.0f, 0.0f, 0.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
        const glm::vec3 right = glm::normalize(glm::cross(refUp, fwd));
        const glm::vec3 up = glm::cross(fwd, right);

        glm::mat4 localM(1.0f);
        localM[0] = glm::vec4(right * thickness, 0.0f);
        localM[1] = glm::vec4(up * thickness, 0.0f);
        localM[2] = glm::vec4(fwd * length, 0.0f);
        localM[3] = glm::vec4(localStart + fwd * (length * 0.5f), 1.0f);
        m_renderer.Submit({
            .mesh = &m_matPreviewCube,
            .texture = &m_matPreviewWhiteTex,
            .model = weaponRoot * localM,
            .tint = color,
            .boundingRadius = 1.0f
        });
    };

    if (m_weaponShowMarkers) {
        const auto& vm = w.viewmodel;
        // Subtle origin axes when in Orbit mode
        if (m_weaponPreviewCamMode == 0) {
            submitRayBar({0, 0, 0}, {1, 0, 0}, 0.12f, 0.004f, {0.95f, 0.25f, 0.25f, 0.7f});
            submitRayBar({0, 0, 0}, {0, 1, 0}, 0.12f, 0.004f, {0.25f, 0.95f, 0.35f, 0.7f});
            submitRayBar({0, 0, 0}, {0, 0, -1}, 0.18f, 0.004f, {0.30f, 0.55f, 1.0f, 0.7f});
        }

        // Bullet Spawn / Muzzle Point (Orange-Yellow + forward barrel ray)
        const bool selMuzzle = (m_weaponEditSelection == 2);
        submitMarker(vm.bulletSpawnOffset, glm::vec3{selMuzzle ? 0.026f : 0.018f}, {1.0f, 0.65f, 0.10f, 1.0f});
        submitRayBar(vm.bulletSpawnOffset, {0.0f, 0.0f, -1.0f}, 0.28f, 0.005f, {1.0f, 0.80f, 0.20f, 0.9f});

        // Shell Eject Point (Cyan + ejection direction ray)
        const bool selShell = (m_weaponEditSelection == 3);
        submitMarker(vm.shellEjectOffset, glm::vec3{selShell ? 0.026f : 0.018f}, {0.15f, 0.90f, 1.0f, 1.0f});
        submitRayBar(vm.shellEjectOffset, vm.shellEjectDir, 0.20f, 0.005f, {0.20f, 0.95f, 1.0f, 0.9f});

        // ADS Sight Point (Lime Green)
        const bool selSight = (m_weaponEditSelection == 4);
        submitMarker(vm.scopeAimOffset, glm::vec3{selSight ? 0.022f : 0.015f}, {0.30f, 1.0f, 0.35f, 1.0f});

        // Hands Attachment Pivot (Magenta)
        if (!vm.handsModelPath.empty()) {
            const bool selHands = (m_weaponEditSelection == 1);
            submitMarker(vm.handsOffset, glm::vec3{selHands ? 0.024f : 0.015f}, {0.95f, 0.30f, 0.95f, 1.0f});
        }

        // Custom Child Sockets (Sky Blue)
        for (size_t si = 0; si < vm.childSockets.size(); ++si) {
            const auto& sock = vm.childSockets[si];
            if (!sock.visible) continue;
            const bool selSock = (m_weaponEditSelection == 5 + static_cast<int>(si));
            submitMarker(sock.position, glm::vec3{selSock ? 0.024f : 0.015f}, {0.45f, 0.72f, 1.0f, 1.0f});
        }
    }

    // Test Fire Preview VFX: Muzzle Flash + Ejected Brass Shell Casing
    if (m_weaponPreviewFlashTimer > 0.0f) {
        const float fScale = 0.045f + 0.04f * (m_weaponPreviewFlashTimer / 0.08f);
        submitMarker(w.viewmodel.bulletSpawnOffset, glm::vec3{fScale}, {1.0f, 0.92f, 0.38f, 1.0f});
    }
    if (m_weaponPreviewShellTimer > 0.0f) {
        glm::mat4 sm = glm::translate(weaponRoot, m_weaponPreviewShellPos);
        sm = glm::rotate(sm, m_weaponPreviewShellTimer * 18.0f, {1.0f, 0.7f, 0.3f});
        sm = glm::scale(sm, {0.010f, 0.010f, 0.024f});
        m_renderer.Submit({
            .mesh = &m_matPreviewCube,
            .texture = &m_matPreviewWhiteTex,
            .model = sm,
            .tint = {0.95f, 0.78f, 0.25f, 1.0f},
            .boundingRadius = 0.5f
        });
    }

    m_renderer.Flush(m_weaponPreviewCamera, 60.0f);
    m_renderer.SetShadowsEnabled(prevShadows);
    m_renderer.SetSkyboxEnabled(prevSky);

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

        if (m_projectOpen && ImGui::BeginMenu("Edit")) {
            const std::string undoLabel = m_undoStack.empty()
                ? std::string("Undo")
                : ("Undo: " + m_undoStack.back().label);
            const std::string redoLabel = m_redoStack.empty()
                ? std::string("Redo")
                : ("Redo: " + m_redoStack.back().label);
            if (ImGui::MenuItem(undoLabel.c_str(), "Ctrl+Z", false, !m_undoStack.empty())) {
                Undo();
            }
            if (ImGui::MenuItem(redoLabel.c_str(), "Ctrl+Y", false, !m_redoStack.empty())) {
                Redo();
            }
            ImGui::EndMenu();
        }

        if (m_projectOpen && ImGui::BeginMenu("Scene")) {
            if (ImGui::MenuItem("Reset to Empty Scene")) {
                if (m_inPie) ExitPie();
                PushUndoEntry(CaptureEntityListUndo("Reset Scene to Empty"));
                m_level.entities.clear();
                m_navMesh.Destroy();
                m_selectedEntityId = 0;
                m_selectedModelNodeIndex = -1;
                SetStatus("Reset scene to Empty.");
            }
            if (ImGui::MenuItem("Reset to Minimal Arena")) {
                if (m_inPie) ExitPie();
                PushUndoEntry(CaptureEntityListUndo("Reset to Minimal Arena"));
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
                PushUndoEntry(CaptureEntityListUndo("Reset to Firing Range"));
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

        // Window management menu: core workspace panels & layout presets
        if (m_projectOpen && ImGui::BeginMenu("Window")) {
            ImGui::MenuItem("3D Viewport",               nullptr, &m_showViewport);
            ImGui::MenuItem("Project & Scenes",          nullptr, &m_showProjectScenes);
            ImGui::MenuItem("Scene Hierarchy",           nullptr, &m_showHierarchy);
            ImGui::MenuItem("Entity Inspector",          nullptr, &m_showInspector);
            ImGui::MenuItem("Asset Browser",             nullptr, &m_showAssetBrowser);
            ImGui::Separator();
            if (ImGui::MenuItem("Core Workspace Layout")) {
                m_showViewport = m_showProjectScenes = m_showHierarchy = m_showInspector = m_showAssetBrowser = true;
                m_showWeaponTuner = m_showWeaponVisualEditor = m_showEnemyEditor = m_showAnimRetarget =
                    m_showMaterialEditor = m_showUILayoutEditor = m_showNavigation = m_showEnvironment =
                    m_showActionLists = m_showCutscenes = m_showCampaignData = m_showPacker = false;
            }
            if (ImGui::MenuItem("Show All Windows")) {
                m_showViewport = m_showProjectScenes = m_showHierarchy = m_showInspector = m_showAssetBrowser = true;
                m_showWeaponTuner = m_showWeaponVisualEditor = m_showEnemyEditor = m_showAnimRetarget =
                    m_showMaterialEditor = m_showUILayoutEditor = m_showNavigation = m_showEnvironment =
                    m_showActionLists = m_showCutscenes = m_showCampaignData = m_showPacker = true;
            }
            ImGui::EndMenu();
        }

        // Dedicated Tools menu: specialized art, combat, campaign & build editors
        if (m_projectOpen && ImGui::BeginMenu("Tools")) {
            ImGui::TextDisabled("Art, Lighting & UI");
            ImGui::MenuItem("Material & Texture Editor",   nullptr, &m_showMaterialEditor);
            ImGui::MenuItem("Environment & Skybox",        nullptr, &m_showEnvironment);
            ImGui::MenuItem("UI Layout Editor",            nullptr, &m_showUILayoutEditor);
            ImGui::MenuItem("Animation & Retargeting",     nullptr, &m_showAnimRetarget);
            ImGui::Separator();
            ImGui::TextDisabled("Weapons & Characters");
            ImGui::MenuItem("Live Weapon Tuner",           nullptr, &m_showWeaponTuner);
            ImGui::MenuItem("Weapon Visual Editor (3D)",   nullptr, &m_showWeaponVisualEditor);
            ImGui::MenuItem("Enemy Character Editor (3D)", nullptr, &m_showEnemyEditor);
            ImGui::Separator();
            ImGui::TextDisabled("Campaign & Gameplay");
            ImGui::MenuItem("Navigation (NavMesh)",        nullptr, &m_showNavigation);
            ImGui::MenuItem("Action Lists (Sequencer)",    nullptr, &m_showActionLists);
            ImGui::MenuItem("Cutscenes (Cinematic)",       nullptr, &m_showCutscenes);
            ImGui::MenuItem("Campaign Data Manager",       nullptr, &m_showCampaignData);
            ImGui::Separator();
            ImGui::TextDisabled("Build & Export");
            ImGui::MenuItem("Asset & Level Packer",        nullptr, &m_showPacker);
            ImGui::EndMenu();
        }

        if (m_projectOpen) {
            ImGui::Separator();
            if (!m_inPie) {
                if (ImGui::Button("  Play (PIE)  ")) EnterPie();
                if (!m_campaignData.missions.empty() && ImGui::BeginMenu("Play Mission")) {
                    for (int mi = 0; mi < static_cast<int>(m_campaignData.missions.size()); ++mi) {
                        const auto& md = m_campaignData.missions[static_cast<size_t>(mi)];
                        char mlbl[160];
                        std::snprintf(mlbl, sizeof(mlbl), "%02d. %s [%s]##pm%d",
                                      mi + 1, md.name.c_str(),
                                      md.linkedSceneName.empty() ? "Scene" : md.linkedSceneName.c_str(), mi);
                        if (ImGui::MenuItem(mlbl)) {
                            EnterPieForMission(mi);
                        }
                    }
                    ImGui::EndMenu();
                }
            } else {
                if (ImGui::Button("  Stop PIE  ")) ExitPie();
                ImGui::SameLine();
                if (!m_activePieMissionName.empty()) {
                    ImGui::TextColored(ImVec4(0.3f, 0.95f, 0.5f, 1.0f),
                                       "[PIE: %s - %s]", m_activePieMissionName.c_str(),
                                       m_window.IsRelativeMouseMode() ? "ESC for cursor" : "CURSOR PAUSED");
                } else {
                    ImGui::TextColored(ImVec4(0.3f, 0.95f, 0.5f, 1.0f),
                                       m_window.IsRelativeMouseMode() ? "[PIE ACTIVE - ESC for cursor]" : "[PIE PAUSED CURSOR]");
                }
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
    ImGui::Text("Active Scene Game Mode:");
    {
        const char* modeNames[] = {"FiringRange", "CoopWaves", "TeamDeathmatch", "FreeForAll", "Domination", "Campaign"};
        int modeIdx = static_cast<int>(m_level.gameMode.type);
        if (ImGui::Combo("Mode", &modeIdx, modeNames, 6)) {
            m_level.gameMode.type = static_cast<fps::gameplay::GameModeType>(modeIdx);
        }
        if (m_level.gameMode.type == fps::gameplay::GameModeType::CoopWaves) {
            ImGui::DragInt("Total Waves", &m_level.gameMode.totalWaves, 1, 1, 50);
            ImGui::DragFloat("Intermission (s)", &m_level.gameMode.intermissionSec, 0.1f, 1.0f, 30.0f, "%.1f");
        } else {
            ImGui::DragInt("Score Limit", &m_level.gameMode.scoreLimit, 1, 1, 200);
            ImGui::DragFloat("Time Limit (s, 0=Inf)", &m_level.gameMode.timeLimitSec, 5.0f, 0.0f, 3600.0f, "%.0f");
        }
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

    const SDL_Keymod vpMods = SDL_GetModState();
    const bool ctrlHeld = (vpMods & SDL_KMOD_CTRL) != 0;
    const bool altHeld = (vpMods & SDL_KMOD_ALT) != 0;
    const bool effectiveSnap = ctrlHeld ? !m_useSnap : m_useSnap;

    if (!m_inPie) {
        ImGui::SetCursorPos(ImVec2(8, 28));
        if (ImGui::RadioButton("Move (W)", m_gizmoOp == ImGuizmo::TRANSLATE)) m_gizmoOp = ImGuizmo::TRANSLATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Rot (E)", m_gizmoOp == ImGuizmo::ROTATE)) m_gizmoOp = ImGuizmo::ROTATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Scale (R)", m_gizmoOp == ImGuizmo::SCALE)) m_gizmoOp = ImGuizmo::SCALE;
        ImGui::SameLine();
        ImGui::Checkbox("Snap", &m_useSnap);
        if (ctrlHeld) {
            ImGui::SameLine();
            ImGui::TextColored(effectiveSnap ? ImVec4(0.35f, 0.95f, 0.55f, 1.0f) : ImVec4(1.0f, 0.65f, 0.35f, 1.0f),
                               effectiveSnap ? "[Ctrl:ON]" : "[Ctrl:OFF]");
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(48.0f);
        ImGui::DragFloat("##snapM", &m_translateSnap, 0.05f, 0.05f, 50.0f, "%.2f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Move Snap (m) - Hold Ctrl to toggle snap");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(48.0f);
        ImGui::DragFloat("##snapR", &m_rotateSnap, 1.0f, 0.5f, 90.0f, "%.0fd");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rotation Snap (deg) - Hold Ctrl to toggle snap");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(46.0f);
        ImGui::DragFloat("##snapS", &m_scaleSnap, 0.05f, 0.01f, 5.0f, "%.2f");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Scale Snap - Hold Ctrl to toggle snap");
        ImGui::SameLine();
        ImGui::Checkbox("LODs", &m_enableLodPreview);
        ImGui::SameLine();
        ImGui::Checkbox("Colliders", &m_showColliders);
        ImGui::SameLine();
        ImGui::Checkbox("NavMesh", &m_showNavOverlay);
        ImGui::SameLine();
        ImGui::Checkbox("Cover (F7)", &m_showCoverDebug);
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
        if (m_showColliders) {
            DrawViewportColliderWireframes(imgPos, imgSize);
        }
        // Always draw crisp wireframe edges for TriggerVolumes & Objective Zones in editor
        {
            ImDrawList* tdl = ImGui::GetWindowDrawList();
            tdl->PushClipRect(imgPos, ImVec2(imgPos.x + imgSize.x, imgPos.y + imgSize.y), true);
            const glm::mat4 vp = m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix();
            static constexpr glm::vec3 unitCorners[8] = {
                {-0.5f, -0.5f, -0.5f}, { 0.5f, -0.5f, -0.5f}, { 0.5f,  0.5f, -0.5f}, {-0.5f,  0.5f, -0.5f},
                {-0.5f, -0.5f,  0.5f}, { 0.5f, -0.5f,  0.5f}, { 0.5f,  0.5f,  0.5f}, {-0.5f,  0.5f,  0.5f}
            };
            static constexpr int edges[12][2] = {
                {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
            };
            auto projPt = [&](const glm::vec3& wp, ImVec2& out) -> bool {
                const glm::vec4 clip = vp * glm::vec4(wp, 1.0f);
                if (clip.w <= 0.05f) return false;
                const glm::vec3 ndc = glm::vec3(clip) / clip.w;
                out.x = imgPos.x + (ndc.x * 0.5f + 0.5f) * imgSize.x;
                out.y = imgPos.y + (0.5f - ndc.y * 0.5f) * imgSize.y;
                return true;
            };
            for (const auto& ent : m_level.entities) {
                if (!m_level.IsEntityEffectivelyEnabled(ent)) continue;
                const bool sel = IsEntitySelected(ent.id);

                if (ent.type == fps::scene::EntityType::TriggerVolume) {
                    const glm::mat4 wm = m_level.ComputeEntityWorldMatrix(ent);
                    const ImU32 col = sel
                        ? IM_COL32(255, 220, 75, 240)
                        : (ent.isObjectiveZone ? IM_COL32(70, 190, 255, 210) : IM_COL32(205, 110, 255, 210));
                    const float thick = sel ? 2.2f : 1.5f;
                    glm::vec3 worldC[8];
                    for (int i = 0; i < 8; ++i) worldC[i] = glm::vec3(wm * glm::vec4(unitCorners[i], 1.0f));
                    for (const auto& ed : edges) {
                        ImVec2 a, b;
                        if (projPt(worldC[ed[0]], a) && projPt(worldC[ed[1]], b)) {
                            tdl->AddLine(a, b, col, thick);
                        }
                    }
                } else if (ent.type == fps::scene::EntityType::Light) {
                    const glm::mat4 wm = m_level.ComputeEntityWorldMatrix(ent);
                    const glm::vec3 pos = glm::vec3(wm[3]);
                    const glm::vec3 right = glm::length(glm::vec3(wm[0])) > 1e-4f ? glm::normalize(glm::vec3(wm[0])) : glm::vec3{1, 0, 0};
                    const glm::vec3 up    = glm::length(glm::vec3(wm[1])) > 1e-4f ? glm::normalize(glm::vec3(wm[1])) : glm::vec3{0, 1, 0};
                    const glm::vec3 fwd   = glm::length(glm::vec3(wm[2])) > 1e-4f ? -glm::normalize(glm::vec3(wm[2])) : glm::vec3{0, 0, -1};

                    const int cr = std::clamp(static_cast<int>(ent.lightColor.r * 255.0f), 0, 255);
                    const int cg = std::clamp(static_cast<int>(ent.lightColor.g * 255.0f), 0, 255);
                    const int cb = std::clamp(static_cast<int>(ent.lightColor.b * 255.0f), 0, 255);
                    const ImU32 col = sel ? IM_COL32(255, 240, 120, 255) : IM_COL32(cr, cg, cb, 235);
                    const ImU32 rangeCol = sel ? IM_COL32(cr, cg, cb, 145) : IM_COL32(cr, cg, cb, 80);
                    const float thick = sel ? 2.2f : 1.6f;

                    auto drawCircle3D = [&](const glm::vec3& c, const glm::vec3& axA, const glm::vec3& axB, float rad, ImU32 cc, float th, int segs = 24) {
                        ImVec2 prev;
                        bool hasPrev = false;
                        for (int s = 0; s <= segs; ++s) {
                            const float ang = (6.2831853f * static_cast<float>(s)) / static_cast<float>(segs);
                            const glm::vec3 wp = c + (axA * std::cos(ang) + axB * std::sin(ang)) * rad;
                            ImVec2 sp;
                            if (projPt(wp, sp)) {
                                if (hasPrev) tdl->AddLine(prev, sp, cc, th);
                                prev = sp;
                                hasPrev = true;
                            } else {
                                hasPrev = false;
                            }
                        }
                    };
                    auto drawSeg = [&](const glm::vec3& p0, const glm::vec3& p1, ImU32 cc, float th) {
                        ImVec2 a, b;
                        if (projPt(p0, a) && projPt(p1, b)) tdl->AddLine(a, b, cc, th);
                    };

                    // Always-visible compact billboard icon in viewport
                    ImVec2 iconCenter;
                    if (projPt(pos, iconCenter)) {
                        const float iconR = sel ? 13.0f : 11.0f;
                        const ImU32 badgeBg = sel ? IM_COL32(36, 32, 16, 225) : IM_COL32(16, 20, 28, 215);
                        const ImU32 bulbCol = IM_COL32(cr, cg, cb, 255);
                        tdl->AddCircleFilled(iconCenter, iconR, badgeBg, 20);
                        tdl->AddCircle(iconCenter, iconR, col, 20, sel ? 2.2f : 1.5f);
                        if (ent.lightKind == fps::scene::LightKind::Spot) {
                            // Stylized miniature spotlight cone icon inside badge
                            ImVec2 pTip(iconCenter.x, iconCenter.y - 5.5f);
                            ImVec2 pL(iconCenter.x - 5.5f, iconCenter.y + 4.5f);
                            ImVec2 pR(iconCenter.x + 5.5f, iconCenter.y + 4.5f);
                            tdl->AddTriangleFilled(pTip, pL, pR, bulbCol);
                        } else {
                            // Stylized lightbulb / sun icon inside badge
                            tdl->AddCircleFilled(ImVec2(iconCenter.x, iconCenter.y - 1.0f), 4.2f, bulbCol, 12);
                            tdl->AddRectFilled(ImVec2(iconCenter.x - 2.4f, iconCenter.y + 3.2f),
                                               ImVec2(iconCenter.x + 2.4f, iconCenter.y + 5.8f),
                                               IM_COL32(220, 225, 232, 240));
                            for (int k = 0; k < 6; ++k) {
                                const float ang = k * 1.0471975f;
                                tdl->AddLine(
                                    ImVec2(iconCenter.x + std::cos(ang) * 5.6f, iconCenter.y - 1.0f + std::sin(ang) * 5.6f),
                                    ImVec2(iconCenter.x + std::cos(ang) * 8.0f, iconCenter.y - 1.0f + std::sin(ang) * 8.0f),
                                    bulbCol, 1.3f);
                            }
                        }
                    }

                    // 3D wireframe gizmos ONLY when selected
                    if (sel) {
                        if (ent.lightKind == fps::scene::LightKind::Spot) {
                            // Spot light: wireframe cone pointing along -Z
                            const float outerRad = glm::radians(std::clamp(ent.lightSpotOuterDeg, 5.0f, 85.0f));
                            const float coneLen = std::min(ent.lightRange, 25.0f);
                            const float coneR = coneLen * std::tan(outerRad);
                            const glm::vec3 baseC = pos + fwd * coneLen;
                            drawCircle3D(baseC, right, up, coneR, col, thick, 24);
                            for (int k = 0; k < 4; ++k) {
                                const float ang = 1.5707963f * static_cast<float>(k);
                                const glm::vec3 rim = baseC + (right * std::cos(ang) + up * std::sin(ang)) * coneR;
                                drawSeg(pos, rim, col, thick);
                            }
                            drawSeg(pos, pos + fwd * (coneLen * 0.45f), IM_COL32(255, 255, 255, 200), 1.4f);
                        } else {
                            // Point light: 3-axis wireframe bulb + 6 rays + 3 orthogonal range circles
                            const float br = 0.42f;
                            drawCircle3D(pos, {1, 0, 0}, {0, 0, 1}, br, col, thick, 16);
                            drawCircle3D(pos, {1, 0, 0}, {0, 1, 0}, br, col, thick, 16);
                            drawCircle3D(pos, {0, 0, 1}, {0, 1, 0}, br, col, thick, 16);
                            const float rayOut = br * 1.9f;
                            const float rayIn  = br * 1.15f;
                            static constexpr glm::vec3 kAxes[6] = {
                                {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}
                            };
                            for (const auto& ax : kAxes) {
                                drawSeg(pos + ax * rayIn, pos + ax * rayOut, col, 1.6f);
                            }
                            if (ent.lightRange > 0.1f) {
                                drawCircle3D(pos, {1, 0, 0}, {0, 0, 1}, ent.lightRange, rangeCol, 1.2f, 36);
                                drawCircle3D(pos, {1, 0, 0}, {0, 1, 0}, ent.lightRange, rangeCol, 1.2f, 36);
                                drawCircle3D(pos, {0, 0, 1}, {0, 1, 0}, ent.lightRange, rangeCol, 1.2f, 36);
                            }
                        }

                        // Bake-mode badge when selected
                        ImVec2 lblPos;
                        if (projPt(pos + glm::vec3{0.0f, 0.72f, 0.0f}, lblPos)) {
                            const char* modeTag = "R";
                            if (ent.lightMode == fps::scene::LightBakeMode::BakedOnly) modeTag = "B";
                            else if (ent.lightMode == fps::scene::LightBakeMode::Mixed) modeTag = "M";
                            else if (ent.lightMode == fps::scene::LightBakeMode::Vertex) modeTag = "V";
                            char tag[32];
                            std::snprintf(tag, sizeof(tag), "%s:%s", ent.lightKind == fps::scene::LightKind::Spot ? "SPOT" : "PT", modeTag);
                            tdl->AddText(ImVec2(lblPos.x + 1, lblPos.y + 1), IM_COL32(0, 0, 0, 210), tag);
                            tdl->AddText(lblPos, col, tag);
                        }
                    }
                } else if (ent.type == fps::scene::EntityType::CoverNode) {
                    const glm::mat4 wm = m_level.ComputeEntityWorldMatrix(ent);
                    const glm::vec3 pos = glm::vec3(wm[3]);
                    const glm::vec3 right = glm::length(glm::vec3(wm[0])) > 1e-4f ? glm::normalize(glm::vec3(wm[0])) : glm::vec3{1, 0, 0};
                    const glm::vec3 up    = glm::vec3{0, 1, 0};
                    const glm::vec3 fwd   = glm::length(glm::vec3(wm[2])) > 1e-4f ? -glm::normalize(glm::vec3(wm[2])) : glm::vec3{0, 0, -1};

                    const ImU32 col = sel ? IM_COL32(255, 220, 75, 255) : IM_COL32(45, 225, 200, 235);
                    const float thick = sel ? 2.4f : 1.7f;
                    auto drawSeg = [&](const glm::vec3& p0, const glm::vec3& p1, ImU32 cc, float th) {
                        ImVec2 a, b;
                        if (projPt(p0, a) && projPt(p1, b)) tdl->AddLine(a, b, cc, th);
                    };

                    // Always-visible compact shield badge icon in viewport
                    ImVec2 iconCenter;
                    if (projPt(pos, iconCenter)) {
                        const float iconR = sel ? 13.0f : 11.0f;
                        const ImU32 badgeBg = sel ? IM_COL32(36, 32, 16, 225) : IM_COL32(12, 28, 28, 215);
                        tdl->AddCircleFilled(iconCenter, iconR, badgeBg, 20);
                        tdl->AddCircle(iconCenter, iconR, col, 20, sel ? 2.2f : 1.5f);
                        // Miniature tactical shield glyph inside badge
                        ImVec2 sTop(iconCenter.x, iconCenter.y - 6.0f);
                        ImVec2 sL(iconCenter.x - 5.2f, iconCenter.y - 3.0f);
                        ImVec2 sR(iconCenter.x + 5.2f, iconCenter.y - 3.0f);
                        ImVec2 sBL(iconCenter.x - 4.0f, iconCenter.y + 3.0f);
                        ImVec2 sBR(iconCenter.x + 4.0f, iconCenter.y + 3.0f);
                        ImVec2 sTip(iconCenter.x, iconCenter.y + 6.5f);
                        ImVec2 pts[6] = {sTop, sR, sBR, sTip, sBL, sL};
                        tdl->AddConvexPolyFilled(pts, 6, sel ? IM_COL32(255, 220, 75, 240) : IM_COL32(45, 225, 200, 235));
                    }

                    // 3D tactical shield wireframe gizmo + forward arrow ONLY when selected
                    if (sel) {
                        const float hw = 0.42f;
                        const float hBase = -0.35f;
                        const float hMid  =  0.35f;
                        const float hTop  =  0.62f;
                        const glm::vec3 bl = pos - right * hw + up * hBase;
                        const glm::vec3 br = pos + right * hw + up * hBase;
                        const glm::vec3 ml = pos - right * hw + up * hMid;
                        const glm::vec3 mr = pos + right * hw + up * hMid;
                        const glm::vec3 tip = pos + up * hTop;
                        drawSeg(bl, br, col, thick);
                        drawSeg(bl, ml, col, thick);
                        drawSeg(br, mr, col, thick);
                        drawSeg(ml, tip, col, thick);
                        drawSeg(mr, tip, col, thick);
                        drawSeg(pos + up * hBase, tip, col, 1.2f);
                        // Ground footprint + forward cover arrow
                        drawSeg(pos - right * 0.55f + up * hBase, pos + right * 0.55f + up * hBase, col, thick);
                        const glm::vec3 arrEnd = pos + up * (hBase + 0.25f) + fwd * 0.72f;
                        drawSeg(pos + up * (hBase + 0.25f), arrEnd, col, thick);
                        drawSeg(arrEnd, arrEnd - fwd * 0.20f + right * 0.14f, col, thick);
                        drawSeg(arrEnd, arrEnd - fwd * 0.20f - right * 0.14f, col, thick);

                        ImVec2 lblPos;
                        if (projPt(tip + up * 0.20f, lblPos)) {
                            tdl->AddText(ImVec2(lblPos.x + 1, lblPos.y + 1), IM_COL32(0, 0, 0, 210), "COVER");
                            tdl->AddText(lblPos, col, "COVER");
                        }
                    }
                }
            }
            tdl->PopClipRect();
        }
        if (m_navSettings.useBounds && (m_showNavOverlay || m_showNavigation)) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(imgPos, ImVec2(imgPos.x + imgSize.x, imgPos.y + imgSize.y), true);
            const glm::mat4 vp = m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix();
            const glm::vec3 c = m_navSettings.boundsCenter;
            const glm::vec3 h = glm::max(m_navSettings.boundsSize * 0.5f, glm::vec3{0.5f});
            const glm::vec3 corners[8] = {
                c + glm::vec3{-h.x, -h.y, -h.z}, c + glm::vec3{h.x, -h.y, -h.z},
                c + glm::vec3{ h.x,  h.y, -h.z}, c + glm::vec3{-h.x, h.y, -h.z},
                c + glm::vec3{-h.x, -h.y,  h.z}, c + glm::vec3{h.x, -h.y,  h.z},
                c + glm::vec3{ h.x,  h.y,  h.z}, c + glm::vec3{-h.x, h.y,  h.z}
            };
            static constexpr int edges[12][2] = {
                {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
            };
            auto projPt = [&](const glm::vec3& wp, ImVec2& out) -> bool {
                const glm::vec4 clip = vp * glm::vec4(wp, 1.0f);
                if (clip.w <= 0.05f) return false;
                const glm::vec3 ndc = glm::vec3(clip) / clip.w;
                out.x = imgPos.x + (ndc.x * 0.5f + 0.5f) * imgSize.x;
                out.y = imgPos.y + (0.5f - ndc.y * 0.5f) * imgSize.y;
                return true;
            };
            for (const auto& ed : edges) {
                ImVec2 a, b;
                if (projPt(corners[ed[0]], a) && projPt(corners[ed[1]], b)) {
                    dl->AddLine(a, b, IM_COL32(60, 235, 255, 220), 2.0f);
                }
            }
            dl->PopClipRect();
        }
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

            const bool wasUsing = m_gizmoWasUsing;
            UndoSnapshot preGizmoSnap{};
            if (!wasUsing) {
                const char* opLabel = (m_gizmoOp == ImGuizmo::ROTATE) ? "Rotate Entity"
                    : (m_gizmoOp == ImGuizmo::SCALE) ? "Scale Entity" : "Move Entity";
                preGizmoSnap = CaptureSingleEntityUndo(*entity, opLabel);
            }

            const bool manipulated = ImGuizmo::Manipulate(
                glm::value_ptr(view), glm::value_ptr(proj), m_gizmoOp, ImGuizmo::WORLD,
                glm::value_ptr(model), nullptr, effectiveSnap ? snapValues : nullptr);
            if (manipulated) {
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

            const bool nowUsing = ImGuizmo::IsUsing();
            if (!wasUsing && nowUsing) {
                m_gizmoStartSnap = std::move(preGizmoSnap);
                m_hasGizmoStartSnap = true;
            } else if (wasUsing && !nowUsing && m_hasGizmoStartSnap) {
                const bool changed = (glm::length(entity->position - m_gizmoStartSnap.singleEntity.position) > 1e-4f ||
                                      glm::length(entity->rotationDeg - m_gizmoStartSnap.singleEntity.rotationDeg) > 1e-3f ||
                                      glm::length(entity->scale - m_gizmoStartSnap.singleEntity.scale) > 1e-4f);
                if (changed) {
                    PushUndoEntry(std::move(m_gizmoStartSnap));
                }
                m_hasGizmoStartSnap = false;
            }
            m_gizmoWasUsing = nowUsing;
        } else {
            m_gizmoWasUsing = false;
            m_hasGizmoStartSnap = false;
        }

        // Direct 3D Viewport Left-Click Selection (when not interacting with ImGuizmo or camera nav)
        if (m_viewportHovered && !m_flyCamActive && m_viewportNavMode == ViewportNavMode::None && !altHeld &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            !ImGuizmo::IsOver() && !ImGuizmo::IsUsing()) {
            PickEntityInViewport(imgPos, imgSize);
        }

        // Quick Right-Click in 3D Viewport opens the Editor Context Menu (holding/dragging RMB still flies camera!)
        if (m_viewportHovered && !m_inPie && !altHeld &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
            ImGui::GetMouseDragDelta(ImGuiMouseButton_Right).x * ImGui::GetMouseDragDelta(ImGuiMouseButton_Right).x +
            ImGui::GetMouseDragDelta(ImGuiMouseButton_Right).y * ImGui::GetMouseDragDelta(ImGuiMouseButton_Right).y < 16.0f) {
            ImGui::OpenPopup("ViewportContextMenu");
        }
        if (ImGui::BeginPopup("ViewportContextMenu")) {
            DrawEntityContextMenu(m_selectedEntityId != 0);
            ImGui::EndPopup();
        }
    }

    ImGui::End();
    ImGui::PopStyleVar();
}

void EditorApp::DrawEntityContextMenu(bool allowEntityActions) {
    if (allowEntityActions && m_selectedEntityId != 0) {
        if (ImGui::MenuItem("Focus Camera", "F")) {
            FocusSelectedEntity();
        }
        if (ImGui::MenuItem("Snap to Ground", "End")) {
            SnapSelectedEntitiesToGround();
        }
        if (ImGui::MenuItem("Duplicate (+Children)", "Ctrl+D")) {
            PushUndoEntry(CaptureEntityListUndo("Duplicate Entity"));
            std::vector<uint32_t> roots = m_selectedEntityIds.empty()
                ? std::vector<uint32_t>{m_selectedEntityId} : m_selectedEntityIds;
            std::vector<uint32_t> newIds;
            for (uint32_t rid : roots) {
                bool hasSelAncestor = false;
                if (const auto* ent = m_level.FindEntityById(rid)) {
                    uint32_t cur = ent->parentId;
                    for (int g = 0; cur != 0 && g < 32; ++g) {
                        if (IsEntitySelected(cur)) { hasSelAncestor = true; break; }
                        const auto* p = m_level.FindEntityById(cur);
                        cur = p ? p->parentId : 0;
                    }
                }
                if (!hasSelAncestor) {
                    const uint32_t cid = DuplicateEntityRecursive(rid, {1.5f, 0.0f, 0.0f});
                    if (cid != 0) newIds.push_back(cid);
                }
            }
            if (!newIds.empty()) {
                m_selectedEntityIds = newIds;
                m_selectedEntityId = newIds.back();
                m_scrollHierarchyToSelected = true;
            }
        }
        if (ImGui::MenuItem("Delete (+Children)", "Del")) {
            std::vector<uint32_t> toDelete = m_selectedEntityIds.empty()
                ? std::vector<uint32_t>{m_selectedEntityId} : m_selectedEntityIds;
            for (uint32_t did : toDelete) {
                if (m_level.FindEntityById(did)) {
                    DeleteEntityRecursive(did);
                }
            }
        }
        if (auto* sel = FindSelectedEntity()) {
            if (ImGui::MenuItem(sel->enabled ? "Disable Entity" : "Enable Entity")) {
                const auto preEn = CaptureSingleEntityUndo(*sel, "Toggle Entity Enabled");
                sel->enabled = !sel->enabled;
                PushUndoEntry(preEn);
            }
            if (sel->parentId != 0 && ImGui::MenuItem("Select Parent", "Up")) {
                SelectEntity(sel->parentId, true);
            }
        }
        ImGui::Separator();
    }

    auto spawnBasic = [&](fps::scene::EntityType type, const char* baseName, glm::vec3 scale, glm::vec4 tint) {
        PushUndoEntry(CaptureEntityListUndo(("Spawn " + std::string(baseName)).c_str()));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = std::string(baseName) + "_" + std::to_string(e.id);
        e.type = type;
        e.scale = scale;
        e.position = ComputeSpawnPositionOnSurface(type, scale);
        e.tint = tint;
        e.textureIndex = (type == fps::scene::EntityType::StaticMesh) ? 2 : 0;
        SelectEntity(e.id, true);
        m_level.entities.push_back(std::move(e));
    };

    if (ImGui::BeginMenu("Create Object")) {
        if (ImGui::MenuItem("Empty Group"))  spawnBasic(fps::scene::EntityType::Empty, "Empty", {1.0f, 1.0f, 1.0f}, {1, 1, 1, 1});
        if (ImGui::MenuItem("Static Box"))   spawnBasic(fps::scene::EntityType::StaticMesh, "Block", {2.0f, 1.5f, 2.0f}, {1, 1, 1, 1});
        ImGui::Separator();
        if (ImGui::MenuItem("Player Spawn")) spawnBasic(fps::scene::EntityType::PlayerSpawn, "PlayerSpawn", {0.8f, 1.8f, 0.8f}, {0.2f, 0.9f, 0.4f, 1.0f});
        if (ImGui::MenuItem("Enemy Spawn (Hostile)")) spawnBasic(fps::scene::EntityType::EnemySpawn, "EnemySpawn", {0.8f, 1.8f, 0.8f}, {0.9f, 0.25f, 0.25f, 1.0f});
        if (ImGui::MenuItem("Ally Spawn (Friendly)")) {
            PushUndoEntry(CaptureEntityListUndo("Spawn Ally"));
            fps::scene::LevelEntity e;
            e.id = m_level.AllocateEntityId();
            e.name = "AllySpawn_" + std::to_string(e.id);
            e.type = fps::scene::EntityType::EnemySpawn;
            e.agentTeam = fps::scene::AgentTeam::Friendly;
            e.scale = {0.8f, 1.8f, 0.8f};
            e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
            e.tint = {0.20f, 0.56f, 1.0f, 1.0f};
            SelectEntity(e.id, true);
            m_level.entities.push_back(std::move(e));
        }
        if (ImGui::MenuItem("Cover Node")) spawnBasic(fps::scene::EntityType::CoverNode, "CoverNode", {0.6f, 1.0f, 0.6f}, {0.2f, 0.7f, 0.95f, 1.0f});
        if (ImGui::MenuItem("Enemy Wave Manager")) {
            PushUndoEntry(CaptureEntityListUndo("Spawn Wave Manager"));
            fps::scene::LevelEntity e;
            e.id = m_level.AllocateEntityId();
            e.name = "WaveManager_" + std::to_string(e.id);
            e.type = fps::scene::EntityType::WaveManager;
            e.waveAutoStart = false;
            e.waveAutoAdvance = true;
            fps::scene::EnemyWaveDef w1;
            w1.name = "Wave 1";
            w1.totalEnemyCount = 5;
            w1.maxConcurrent = 3;
            e.waves.push_back(std::move(w1));
            e.scale = {1.0f, 1.0f, 1.0f};
            e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
            e.tint = {0.96f, 0.36f, 0.22f, 0.9f};
            SelectEntity(e.id, true);
            m_level.entities.push_back(std::move(e));
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Trigger Volume")) spawnBasic(fps::scene::EntityType::TriggerVolume, "Trigger", {3.0f, 2.5f, 3.0f}, {0.75f, 0.35f, 0.95f, 0.5f});
        if (ImGui::MenuItem("Objective Zone (Domination)")) {
            PushUndoEntry(CaptureEntityListUndo("Spawn Objective Zone"));
            fps::scene::LevelEntity e;
            e.id = m_level.AllocateEntityId();
            e.name = "ObjectiveZone_" + std::to_string(e.id);
            e.type = fps::scene::EntityType::TriggerVolume;
            e.isObjectiveZone = true;
            e.objectiveLabel = "A";
            e.scale = {5.0f, 2.5f, 5.0f};
            e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
            e.tint = {0.22f, 0.65f, 0.98f, 0.55f};
            SelectEntity(e.id, true);
            m_level.entities.push_back(std::move(e));
        }
        if (ImGui::MenuItem("Interaction Point [E]")) {
            PushUndoEntry(CaptureEntityListUndo("Spawn Interaction Point"));
            fps::scene::LevelEntity e;
            e.id = m_level.AllocateEntityId();
            e.name = "Interact_" + std::to_string(e.id);
            e.type = fps::scene::EntityType::InteractionPoint;
            e.interactPrompt = "Interact";
            e.interactRadius = 2.8f;
            e.interactMaxAngleDeg = 60.0f;
            e.interactOnce = true;
            e.scale = {0.8f, 1.4f, 0.8f};
            e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
            e.tint = {0.20f, 0.92f, 1.0f, 0.9f};
            SelectEntity(e.id, true);
            m_level.entities.push_back(std::move(e));
        }
        if (ImGui::MenuItem("Level End / Extraction")) spawnBasic(fps::scene::EntityType::LevelEnd, "LevelEnd", {2.6f, 2.5f, 2.6f}, {0.16f, 0.96f, 0.44f, 0.75f});
        if (ImGui::MenuItem("Explosive Barrel")) spawnBasic(fps::scene::EntityType::ExplosiveBarrel, "ExplosiveBarrel", {0.7f, 1.1f, 0.7f}, {0.95f, 0.22f, 0.16f, 1.0f});
        ImGui::Separator();

        auto spawnPk = [&](const char* baseName, fps::scene::PickupType pk, glm::vec4 tint) {
            PushUndoEntry(CaptureEntityListUndo(("Spawn " + std::string(baseName)).c_str()));
            fps::scene::LevelEntity e;
            e.id = m_level.AllocateEntityId();
            e.name = std::string(baseName) + "_" + std::to_string(e.id);
            e.type = fps::scene::EntityType::AmmoPickup;
            e.pickupKind = pk;
            e.scale = {0.7f, 0.5f, 0.7f};
            e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
            e.tint = tint;
            SelectEntity(e.id, true);
            m_level.entities.push_back(std::move(e));
        };
        if (ImGui::BeginMenu("Pickups")) {
            if (ImGui::MenuItem("Supply Crate (All)")) spawnPk("SupplyCrate", fps::scene::PickupType::Supply,      {0.95f, 0.85f, 0.20f, 1.0f});
            if (ImGui::MenuItem("Medkit (+40 HP)"))    spawnPk("Medkit",      fps::scene::PickupType::Medkit,      {0.22f, 0.95f, 0.42f, 1.0f});
            if (ImGui::MenuItem("Armor Plate (+35)"))  spawnPk("ArmorPlate",  fps::scene::PickupType::ArmorPlate,  {0.24f, 0.82f, 1.00f, 1.0f});
            if (ImGui::MenuItem("Ammo Box"))           spawnPk("AmmoBox",     fps::scene::PickupType::AmmoBox,     {1.00f, 0.86f, 0.25f, 1.0f});
            if (ImGui::MenuItem("Grenade Pack (+1)"))  spawnPk("GrenadePack", fps::scene::PickupType::GrenadePack, {0.62f, 0.82f, 0.30f, 1.0f});
            ImGui::EndMenu();
        }

        auto spawnLt = [&](const char* baseName, fps::scene::LightKind kind, const glm::vec3& col,
                           float intensity, float range, float flickerAmp, const glm::vec3& rotDeg = {0.0f, 0.0f, 0.0f}) {
            PushUndoEntry(CaptureEntityListUndo(("Spawn " + std::string(baseName)).c_str()));
            fps::scene::LevelEntity e;
            e.id = m_level.AllocateEntityId();
            e.name = std::string(baseName) + "_" + std::to_string(e.id);
            e.type = fps::scene::EntityType::Light;
            e.scale = {0.35f, 0.35f, 0.35f};
            e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
            e.rotationDeg = rotDeg;
            e.tint = {col.r, col.g, col.b, 1.0f};
            e.lightKind = kind;
            e.lightMode = fps::scene::LightBakeMode::RealtimePixel;
            e.lightColor = col;
            e.lightIntensity = intensity;
            e.lightRange = range;
            e.lightFlickerAmplitude = flickerAmp;
            SelectEntity(e.id, true);
            m_level.entities.push_back(std::move(e));
        };
        if (ImGui::BeginMenu("Lights")) {
            if (ImGui::MenuItem("Point Lamp"))      spawnLt("LampLight", fps::scene::LightKind::Point, {1.0f, 0.88f, 0.68f}, 3.5f, 16.0f, 0.0f);
            if (ImGui::MenuItem("Flickering Fire")) spawnLt("FireLight", fps::scene::LightKind::Point, {1.0f, 0.48f, 0.14f}, 4.2f, 12.0f, 0.32f);
            if (ImGui::MenuItem("Spot Light"))      spawnLt("SpotLight", fps::scene::LightKind::Spot,  {1.0f, 0.94f, 0.82f}, 5.0f, 22.0f, 0.0f, {-90.0f, 0.0f, 0.0f});
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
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
        PushUndoEntry(CaptureEntityListUndo(("Spawn " + std::string(baseName)).c_str()));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = std::string(baseName) + "_" + std::to_string(e.id);
        e.type = type;
        e.scale = scale;
        e.position = ComputeSpawnPositionOnSurface(type, scale);
        e.tint = tint;
        e.textureIndex = (type == fps::scene::EntityType::StaticMesh) ? 2 : 0;
        SelectEntity(e.id, true);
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
    if (ImGui::Button("+ Ally")) {
        PushUndoEntry(CaptureEntityListUndo("Spawn Ally"));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = "AllySpawn_" + std::to_string(e.id);
        e.type = fps::scene::EntityType::EnemySpawn;
        e.agentTeam = fps::scene::AgentTeam::Friendly;
        e.scale = {0.8f, 1.8f, 0.8f};
        e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
        e.tint = {0.20f, 0.56f, 1.0f, 1.0f};
        SelectEntity(e.id, true);
        m_level.entities.push_back(std::move(e));
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Trigger")) spawnEntity(fps::scene::EntityType::TriggerVolume, "Trigger", {3.0f, 2.5f, 3.0f}, {0.75f, 0.35f, 0.95f, 0.5f});
    ImGui::SameLine();
    if (ImGui::Button("+ Zone")) {
        PushUndoEntry(CaptureEntityListUndo("Spawn Objective Zone"));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = "ObjectiveZone_" + std::to_string(e.id);
        e.type = fps::scene::EntityType::TriggerVolume;
        e.isObjectiveZone = true;
        e.objectiveLabel = "A";
        e.scale = {5.0f, 2.5f, 5.0f};
        e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
        e.tint = {0.22f, 0.65f, 0.98f, 0.55f};
        SelectEntity(e.id, true);
        m_level.entities.push_back(std::move(e));
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Interact")) {
        PushUndoEntry(CaptureEntityListUndo("Spawn Interaction Point"));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = "Interact_" + std::to_string(e.id);
        e.type = fps::scene::EntityType::InteractionPoint;
        e.interactPrompt = "Interact";
        e.interactRadius = 2.8f;
        e.interactMaxAngleDeg = 60.0f;
        e.interactOnce = true;
        e.scale = {0.8f, 1.4f, 0.8f};
        e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
        e.tint = {0.20f, 0.92f, 1.0f, 0.9f};
        SelectEntity(e.id, true);
        m_level.entities.push_back(std::move(e));
    }
    ImGui::SameLine();
    if (ImGui::Button("+ WaveMgr")) {
        PushUndoEntry(CaptureEntityListUndo("Spawn Wave Manager"));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = "WaveManager_" + std::to_string(e.id);
        e.type = fps::scene::EntityType::WaveManager;
        e.waveAutoStart = false;
        e.waveAutoAdvance = true;
        fps::scene::EnemyWaveDef w1;
        w1.name = "Wave 1";
        w1.totalEnemyCount = 5;
        w1.maxConcurrent = 3;
        e.waves.push_back(std::move(w1));
        e.scale = {1.0f, 1.0f, 1.0f};
        e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
        e.tint = {0.96f, 0.36f, 0.22f, 0.9f};
        SelectEntity(e.id, true);
        m_level.entities.push_back(std::move(e));
    }

    auto spawnPickup = [&](const char* baseName, fps::scene::PickupType pk, glm::vec4 tint) {
        PushUndoEntry(CaptureEntityListUndo(("Spawn " + std::string(baseName)).c_str()));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = std::string(baseName) + "_" + std::to_string(e.id);
        e.type = fps::scene::EntityType::AmmoPickup;
        e.pickupKind = pk;
        e.scale = {0.7f, 0.5f, 0.7f};
        e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
        e.tint = tint;
        SelectEntity(e.id, true);
        m_level.entities.push_back(std::move(e));
    };

    if (ImGui::Button("+ Supply"))   spawnPickup("SupplyCrate", fps::scene::PickupType::Supply,      {0.95f, 0.85f, 0.20f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ Medkit"))   spawnPickup("Medkit",      fps::scene::PickupType::Medkit,      {0.22f, 0.95f, 0.42f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ Armor"))    spawnPickup("ArmorPlate",  fps::scene::PickupType::ArmorPlate,  {0.24f, 0.82f, 1.00f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ Ammo"))     spawnPickup("AmmoBox",     fps::scene::PickupType::AmmoBox,     {1.00f, 0.86f, 0.25f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ Grenade"))  spawnPickup("GrenadePack", fps::scene::PickupType::GrenadePack, {0.62f, 0.82f, 0.30f, 1.0f});

    if (ImGui::Button("+ Barrel"))   spawnEntity(fps::scene::EntityType::ExplosiveBarrel, "ExplosiveBarrel", {0.7f, 1.1f, 0.7f}, {0.95f, 0.22f, 0.16f, 1.0f});
    ImGui::SameLine();
    if (ImGui::Button("+ LevelEnd")) spawnEntity(fps::scene::EntityType::LevelEnd, "LevelEnd", {2.6f, 2.5f, 2.6f}, {0.16f, 0.96f, 0.44f, 0.75f});

    auto spawnLight = [&](const char* baseName, fps::scene::LightKind kind, fps::scene::LightBakeMode mode,
                          const glm::vec3& col, float intensity, float range, float flickerAmp, float flickerSpd,
                          const glm::vec3& rotDeg = {0.0f, 0.0f, 0.0f}) {
        PushUndoEntry(CaptureEntityListUndo(("Spawn " + std::string(baseName)).c_str()));
        fps::scene::LevelEntity e;
        e.id = m_level.AllocateEntityId();
        e.name = std::string(baseName) + "_" + std::to_string(e.id);
        e.type = fps::scene::EntityType::Light;
        e.scale = {0.35f, 0.35f, 0.35f};
        e.position = ComputeSpawnPositionOnSurface(e.type, e.scale);
        e.rotationDeg = rotDeg;
        e.tint = {col.r, col.g, col.b, 1.0f};
        e.lightKind = kind;
        e.lightMode = mode;
        e.lightColor = col;
        e.lightIntensity = intensity;
        e.lightRange = range;
        e.lightFlickerAmplitude = flickerAmp;
        e.lightFlickerSpeed = flickerSpd;
        m_selectedEntityId = e.id;
        m_level.entities.push_back(std::move(e));
    };

    if (ImGui::Button("+ Lamp")) {
        spawnLight("LampLight", fps::scene::LightKind::Point, fps::scene::LightBakeMode::RealtimePixel,
                   {1.0f, 0.88f, 0.68f}, 3.5f, 16.0f, 0.0f, 8.0f);
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Fire")) {
        spawnLight("FireLight", fps::scene::LightKind::Point, fps::scene::LightBakeMode::RealtimePixel,
                   {1.0f, 0.48f, 0.14f}, 4.2f, 12.0f, 0.32f, 7.5f);
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Spot")) {
        spawnLight("SpotLight", fps::scene::LightKind::Spot, fps::scene::LightBakeMode::RealtimePixel,
                   {1.0f, 0.94f, 0.82f}, 5.0f, 22.0f, 0.0f, 8.0f, {-90.0f, 0.0f, 0.0f});
    }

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
            SaveActiveScene();
            PushUndoEntry(CaptureEntityListUndo("Import Blender Scene"));
            const std::string& mp = m_discoveredModels[m_blenderImportModelIndex];
            FPS_LOG_INFO("[BlenderImport] Importing '%s'...", mp.c_str());
            fps::core::FlushLogFile();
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
        ImGui::TextDisabled("Naming: COL_/UCX_/*_COL/*_UCX (Mesh Col), UBX_/*_UBX (Box Col), TRG_<Scene>, SPAWN_PLAYER/ENEMY, COVER_, PICKUP_AMMO, _LOD0/1/2");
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
            const auto preToggle = CaptureSingleEntityUndo(e, "Toggle Entity Enabled");
            if (ImGui::Checkbox("##en", &e.enabled)) {
                PushUndoEntry(preToggle);
            }
            ImGui::SameLine();

            const bool selected = IsEntitySelected(e.id);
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
                if (ImGui::GetIO().KeyCtrl) {
                    ToggleSelection(e.id, false);
                } else if (m_selectedEntityId != e.id || m_selectedEntityIds.size() > 1) {
                    SelectEntity(e.id, false);
                }
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                if (!IsEntitySelected(e.id)) {
                    SelectEntity(e.id, false);
                }
                ImGui::OpenPopup("HierarchyEntityCtx");
            }
            if (ImGui::BeginPopup("HierarchyEntityCtx")) {
                DrawEntityContextMenu(true);
                ImGui::EndPopup();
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

    if (ImGui::BeginPopupContextWindow("HierarchyEmptyCtx", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        DrawEntityContextMenu(false);
        ImGui::EndPopup();
    }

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

    auto trackEntEdit = [&](const char* label) {
        if (ImGui::IsItemActivated()) {
            BeginSingleEntityUndo(*e, label);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            CommitPendingUndo();
        } else if (ImGui::IsItemDeactivated()) {
            CancelPendingUndo();
        }
    };

    {
        const auto preEn = CaptureSingleEntityUndo(*e, "Toggle Entity Enabled");
        if (ImGui::Checkbox("Enabled", &e->enabled)) {
            PushUndoEntry(preEn);
        }
    }
    ImGui::SameLine();
    char nameBuf[128] = {};
    std::strncpy(nameBuf, e->name.c_str(), sizeof(nameBuf) - 1);
    if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf))) e->name = nameBuf;
    trackEntEdit("Rename Entity");

    const char* types[] = {
        "StaticMesh", "PlayerSpawn", "EnemySpawn", "CoverNode", "AmmoPickup",
        "TriggerVolume", "Empty", "Light", "ExplosiveBarrel", "LevelEnd", "InteractionPoint", "WaveManager"
    };
    int typeIdx = static_cast<int>(e->type);
    const auto preType = CaptureSingleEntityUndo(*e, "Change Entity Type");
    if (ImGui::Combo("Type", &typeIdx, types, 12)) {
        PushUndoEntry(preType);
        e->type = static_cast<fps::scene::EntityType>(typeIdx);
    }

    // Parent Entity selector (for hierarchical Empty / unpacked child meshes)
    const char* parentLabel = "<Root (None)>";
    if (e->parentId != 0) {
        if (const auto* pEnt = m_level.FindEntityById(e->parentId)) {
            parentLabel = pEnt->name.c_str();
        }
    }
    if (ImGui::BeginCombo("Parent", parentLabel)) {
        if (ImGui::Selectable("<Root (None)>", e->parentId == 0)) {
            if (e->parentId != 0) {
                PushUndoEntry(CaptureSingleEntityUndo(*e, "Reparent Entity"));
                e->parentId = 0;
            }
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
                if (e->parentId != cand.id) {
                    PushUndoEntry(CaptureSingleEntityUndo(*e, "Reparent Entity"));
                    e->parentId = cand.id;
                }
            }
        }
        ImGui::EndCombo();
    }

    ImGui::DragFloat3("Position", glm::value_ptr(e->position), 0.1f);
    trackEntEdit("Move Entity");
    ImGui::DragFloat3("Rotation", glm::value_ptr(e->rotationDeg), 1.0f);
    trackEntEdit("Rotate Entity");
    ImGui::DragFloat3("Scale", glm::value_ptr(e->scale), 0.1f, 0.01f, 100.0f);
    trackEntEdit("Scale Entity");
    if (ImGui::Button("Snap to Ground (End)", ImVec2(-1.0f, 24.0f))) {
        SnapSelectedEntitiesToGround();
    }

    if (e->type == fps::scene::EntityType::StaticMesh && e->modelPath.empty()) {
        const char* texNames[] = {"Floor Grid", "Wall Grid", "Accent Orange"};
        ImGui::Combo("Texture", &e->textureIndex, texNames, 3);
    } else if (e->type == fps::scene::EntityType::PlayerSpawn) {
        ImGui::Separator();
        ImGui::Text("Player Spawn Settings (Campaign & PvP)");
        const char* spawnTeamLabels[] = {"Any (Campaign / FFA / All)", "Blue Team (PvP TDM)", "Red Team (PvP TDM)"};
        int stIdx = std::clamp(static_cast<int>(e->spawnTeam), 0, 2);
        if (ImGui::Combo("Spawn Team", &stIdx, spawnTeamLabels, 3)) {
            e->spawnTeam = static_cast<uint8_t>(stIdx);
            if (e->spawnTeam == 1)      e->tint = {0.22f, 0.62f, 1.0f, 1.0f};
            else if (e->spawnTeam == 2) e->tint = {0.96f, 0.26f, 0.24f, 1.0f};
            else                        e->tint = {0.20f, 0.90f, 0.40f, 1.0f};
        }
        ImGui::TextDisabled("In PvP TDM, Blue players spawn at Blue points and Red at Red points.");
    } else if (e->type == fps::scene::EntityType::EnemySpawn) {
        ImGui::Separator();
        ImGui::Text("Combat Agent Settings (Phase 17A)");
        const char* teamLabels[] = {"Hostile (Red)", "Friendly Ally (Blue)"};
        int teamIdx = static_cast<int>(e->agentTeam);
        if (ImGui::Combo("Team / Faction", &teamIdx, teamLabels, 2)) {
            e->agentTeam = static_cast<fps::scene::AgentTeam>(teamIdx);
            if (e->agentTeam == fps::scene::AgentTeam::Friendly) {
                e->tint = {0.20f, 0.56f, 1.0f, 1.0f};
            } else if (e->enemyBehavior == fps::scene::EnemyBehaviorType::Cover) {
                e->tint = {0.22f, 0.78f, 0.95f, 1.0f};
            } else if (e->enemyBehavior == fps::scene::EnemyBehaviorType::StandAndShoot) {
                e->tint = {0.95f, 0.28f, 0.24f, 1.0f};
            } else {
                e->tint = {0.95f, 0.82f, 0.20f, 1.0f};
            }
        }
        const char* archLabels[] = {
            "Rifleman (Balanced)",
            "Rusher (Fast Breacher / Multi-Pellet)",
            "Heavy (Armored Suppressor)",
            "Sniper (Long-Range + Laser Telegraph)"
        };
        int archIdx = static_cast<int>(e->enemyArchetype);
        if (ImGui::Combo("Archetype / Class", &archIdx, archLabels, 4)) {
            e->enemyArchetype = static_cast<fps::scene::EnemyArchetype>(archIdx);
        }
        const char* behLabels[] = {
            "Cover (Sight -> Cover -> Shoot -> Cover)",
            "StandAndShoot (Stationary Guard)",
            "Searcher (Hunt Last Known Position)"
        };
        int behIdx = static_cast<int>(e->enemyBehavior);
        if (ImGui::Combo("AI Behavior", &behIdx, behLabels, 3)) {
            e->enemyBehavior = static_cast<fps::scene::EnemyBehaviorType>(behIdx);
            if (e->enemyVariantId.empty() || e->enemyVariantId == "Cover" ||
                e->enemyVariantId == "StandAndShoot" || e->enemyVariantId == "Searcher") {
                e->enemyVariantId = fps::scene::GetEnemyBehaviorName(e->enemyBehavior);
            }
            if (e->agentTeam == fps::scene::AgentTeam::Friendly)                       e->tint = {0.20f, 0.56f, 1.0f, 1.0f};
            else if (e->enemyBehavior == fps::scene::EnemyBehaviorType::Cover)         e->tint = {0.22f, 0.78f, 0.95f, 1.0f};
            else if (e->enemyBehavior == fps::scene::EnemyBehaviorType::StandAndShoot) e->tint = {0.95f, 0.28f, 0.24f, 1.0f};
            else                                                                       e->tint = {0.95f, 0.82f, 0.20f, 1.0f};
        }
        char varBuf[128] = {};
        std::strncpy(varBuf, e->enemyVariantId.c_str(), sizeof(varBuf) - 1);
        if (ImGui::InputText("Variation ID / Name", varBuf, sizeof(varBuf))) {
            e->enemyVariantId = varBuf;
            // Allow typing preset name directly to switch behavior
            if (e->enemyVariantId == "StandAndShoot" || e->enemyVariantId == "Searcher" || e->enemyVariantId == "Cover") {
                e->enemyBehavior = fps::scene::ParseEnemyBehaviorType(e->enemyVariantId);
            }
        }
        ImGui::TextDisabled("Color: Blue=Ally | Cyan=Cover | Red=Guard | Yellow=Searcher");
        ImGui::Separator();
        ImGui::Text("Spawn Mode");
        const char* spawnModeLabels[] = {"One Time (At Start)", "Continuous (Respawn)", "On Event (Action List)"};
        int smIdx = static_cast<int>(e->spawnMode);
        const auto preSm = CaptureSingleEntityUndo(*e, "Change Spawn Mode");
        if (ImGui::Combo("Spawn Mode", &smIdx, spawnModeLabels, 3)) {
            PushUndoEntry(preSm);
            e->spawnMode = static_cast<fps::scene::SpawnMode>(smIdx);
        }
        if (e->spawnMode == fps::scene::SpawnMode::Continuous) {
            ImGui::DragFloat("Respawn Delay (s)", &e->spawnIntervalSec, 0.25f, 0.5f, 120.0f, "%.1f");
            trackEntEdit("Edit Respawn Delay");
            ImGui::DragInt("Max Spawns (0=Inf)", &e->maxSpawnCount, 1, 0, 100);
            trackEntEdit("Edit Max Spawns");
        } else if (e->spawnMode == fps::scene::SpawnMode::OnEvent) {
            ImGui::TextDisabled("Waits for Action List 'Spawn Enemies' step.");
            if (ImGui::SmallButton("Open Action Lists Editor")) {
                m_showActionLists = true;
            }
        }
    } else if (e->type == fps::scene::EntityType::AmmoPickup) {
        ImGui::Separator();
        ImGui::Text("Pickup Settings");
        const char* pkLabels[] = {"Supply Crate (All)", "Medkit (+40 HP)", "Armor Plate (+35)", "Ammo Box", "Grenade Pack (+1)"};
        int pkIdx = static_cast<int>(e->pickupKind);
        const auto prePk = CaptureSingleEntityUndo(*e, "Change Pickup Type");
        if (ImGui::Combo("Pickup Kind", &pkIdx, pkLabels, 5)) {
            PushUndoEntry(prePk);
            e->pickupKind = static_cast<fps::scene::PickupType>(pkIdx);
            if (e->pickupKind == fps::scene::PickupType::Medkit)           e->tint = {0.22f, 0.95f, 0.42f, 1.0f};
            else if (e->pickupKind == fps::scene::PickupType::ArmorPlate)  e->tint = {0.24f, 0.82f, 1.00f, 1.0f};
            else if (e->pickupKind == fps::scene::PickupType::AmmoBox)     e->tint = {1.00f, 0.86f, 0.25f, 1.0f};
            else if (e->pickupKind == fps::scene::PickupType::GrenadePack) e->tint = {0.62f, 0.82f, 0.30f, 1.0f};
            else                                                           e->tint = {0.95f, 0.85f, 0.20f, 1.0f};
        }
        ImGui::TextDisabled("Auto-respawns 12s after pickup.");
    } else if (e->type == fps::scene::EntityType::ExplosiveBarrel) {
        ImGui::Separator();
        ImGui::Text("Explosive Barrel");
        ImGui::TextDisabled("45 HP. Detonates with 6.5m blast radius & chain-reacts.");
    } else if (e->type == fps::scene::EntityType::LevelEnd) {
        ImGui::Separator();
        ImGui::Text("Level End / Extraction Beacon");
        ImGui::TextDisabled("Unlocked automatically, or locked until Objective Complete action in Campaign mode.");
    } else if (e->type == fps::scene::EntityType::WaveManager) {
        ImGui::Separator();
        ImGui::Text("Enemy Wave Manager");
        ImGui::Checkbox("Auto-Start Wave 1 On Load", &e->waveAutoStart);
        ImGui::Checkbox("Auto-Advance To Next Wave", &e->waveAutoAdvance);

        auto pickActionListCombo = [&](const char* comboLbl, uint32_t& alId) {
            const char* curAl = "<None>";
            if (const auto* al = m_level.FindActionListById(alId)) curAl = al->name.c_str();
            if (ImGui::BeginCombo(comboLbl, curAl)) {
                if (ImGui::Selectable("<None>", alId == 0)) alId = 0;
                for (const auto& al : m_level.actionLists) {
                    char ab[128];
                    std::snprintf(ab, sizeof(ab), "%s (#%u)##wm_%s_%u", al.name.c_str(), al.id, comboLbl, al.id);
                    if (ImGui::Selectable(ab, alId == al.id)) alId = al.id;
                }
                ImGui::EndCombo();
            }
        };
        pickActionListCombo("On All Waves Complete", e->waveAllCompleteActionListId);

        if (ImGui::Button("+ Add Wave")) {
            fps::scene::EnemyWaveDef nw;
            nw.name = "Wave " + std::to_string(e->waves.size() + 1);
            nw.totalEnemyCount = 5;
            nw.maxConcurrent = 3;
            e->waves.push_back(std::move(nw));
        }

        int remWave = -1, swapA = -1, swapB = -1;
        for (int wi = 0; wi < static_cast<int>(e->waves.size()); ++wi) {
            auto& w = e->waves[static_cast<size_t>(wi)];
            ImGui::PushID(5000 + wi);
            char wh[128];
            std::snprintf(wh, sizeof(wh), "Wave %d: %s (%d enemies, max %d)##wh", wi + 1, w.name.c_str(), w.totalEnemyCount, w.maxConcurrent);
            if (ImGui::CollapsingHeader(wh, ImGuiTreeNodeFlags_DefaultOpen)) {
                if (ImGui::SmallButton("Up") && wi > 0) { swapA = wi; swapB = wi - 1; }
                ImGui::SameLine();
                if (ImGui::SmallButton("Dn") && wi + 1 < static_cast<int>(e->waves.size())) { swapA = wi; swapB = wi + 1; }
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove Wave")) remWave = wi;

                char wnBuf[64] = {};
                std::strncpy(wnBuf, w.name.c_str(), sizeof(wnBuf) - 1);
                if (ImGui::InputText("Wave Name", wnBuf, sizeof(wnBuf))) w.name = wnBuf;
                ImGui::DragInt("Total Enemies", &w.totalEnemyCount, 0.2f, 1, 100);
                ImGui::DragInt("Max Concurrent Alive", &w.maxConcurrent, 0.2f, 1, 24);
                ImGui::DragFloat("Spawn Interval (s)", &w.spawnIntervalSec, 0.1f, 0.15f, 30.0f, "%.2f");
                ImGui::DragFloat("Start Delay (s)", &w.delayBeforeStartSec, 0.1f, 0.0f, 30.0f, "%.1f");

                pickActionListCombo("On Wave Start Action", w.onWaveStartActionListId);
                pickActionListCombo("On Wave End Action", w.onWaveEndActionListId);

                ImGui::Text("Spawn Points (%zu):", w.spawnPointIds.size());
                if (ImGui::BeginCombo("+ Add Spawn Point", "<Pick EnemySpawn>")) {
                    for (const auto& sp : m_level.entities) {
                        if (sp.type != fps::scene::EntityType::EnemySpawn) continue;
                        char sb[128];
                        std::snprintf(sb, sizeof(sb), "%s (#%u)##wsp_%u", sp.name.c_str(), sp.id, sp.id);
                        if (ImGui::Selectable(sb)) {
                            if (std::find(w.spawnPointIds.begin(), w.spawnPointIds.end(), sp.id) == w.spawnPointIds.end()) {
                                w.spawnPointIds.push_back(sp.id);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                int remSp = -1;
                for (int si = 0; si < static_cast<int>(w.spawnPointIds.size()); ++si) {
                    const uint32_t spId = w.spawnPointIds[static_cast<size_t>(si)];
                    const auto* spEnt = m_level.FindEntityById(spId);
                    ImGui::PushID(si);
                    if (ImGui::SmallButton("X")) remSp = si;
                    ImGui::SameLine();
                    if (spEnt) ImGui::Text("%s (#%u)", spEnt->name.c_str(), spId);
                    else       ImGui::Text("EnemySpawn #%u", spId);
                    ImGui::PopID();
                }
                if (remSp >= 0) w.spawnPointIds.erase(w.spawnPointIds.begin() + remSp);
            }
            ImGui::PopID();
        }
        if (swapA >= 0 && swapB >= 0) std::swap(e->waves[static_cast<size_t>(swapA)], e->waves[static_cast<size_t>(swapB)]);
        else if (remWave >= 0) e->waves.erase(e->waves.begin() + remWave);
    } else if (e->type == fps::scene::EntityType::InteractionPoint) {
        ImGui::Separator();
        ImGui::Text("Interaction Point (Press E)");
        char prBuf[128] = {};
        std::strncpy(prBuf, e->interactPrompt.c_str(), sizeof(prBuf) - 1);
        if (ImGui::InputText("Prompt Name", prBuf, sizeof(prBuf))) {
            e->interactPrompt = prBuf;
        }
        trackEntEdit("Edit Interact Prompt");
        ImGui::DragFloat("Interact Radius (m)", &e->interactRadius, 0.1f, 0.75f, 15.0f, "%.1f");
        trackEntEdit("Edit Interact Radius");
        ImGui::SliderFloat("Max Facing Angle (deg)", &e->interactMaxAngleDeg, 10.0f, 179.0f, "%.0f");
        trackEntEdit("Edit Interact Angle");
        {
            const auto preOnce = CaptureSingleEntityUndo(*e, "Toggle Interact Once");
            if (ImGui::Checkbox("One-Shot (Disable After Use)", &e->interactOnce)) {
                PushUndoEntry(preOnce);
            }
        }
        const char* activeAlLabel = "<None>";
        if (const auto* al = m_level.FindActionListById(e->actionListId)) {
            activeAlLabel = al->name.c_str();
        }
        if (ImGui::BeginCombo("Action List", activeAlLabel)) {
            if (ImGui::Selectable("<None>", e->actionListId == 0)) {
                PushUndoEntry(CaptureSingleEntityUndo(*e, "Clear Action List"));
                e->actionListId = 0;
            }
            for (const auto& al : m_level.actionLists) {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "%s (#%u)##al%u", al.name.c_str(), al.id, al.id);
                if (ImGui::Selectable(buf, e->actionListId == al.id)) {
                    PushUndoEntry(CaptureSingleEntityUndo(*e, "Assign Action List"));
                    e->actionListId = al.id;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::SmallButton("Open Action Lists Editor")) {
            m_showActionLists = true;
            for (int i = 0; i < static_cast<int>(m_level.actionLists.size()); ++i) {
                if (m_level.actionLists[static_cast<size_t>(i)].id == e->actionListId) {
                    m_selectedActionListIndex = i;
                    break;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+ Create & Link List")) {
            fps::scene::ActionList al;
            al.id = m_level.AllocateActionListId();
            al.name = e->name + "_Actions";
            m_level.actionLists.push_back(std::move(al));
            e->actionListId = m_level.actionLists.back().id;
            m_selectedActionListIndex = static_cast<int>(m_level.actionLists.size()) - 1;
            m_showActionLists = true;
        }
    } else if (e->type == fps::scene::EntityType::TriggerVolume) {
        char targetBuf[128] = {};
        std::strncpy(targetBuf, e->targetSceneName.c_str(), sizeof(targetBuf) - 1);
        if (ImGui::InputText("Target Scene (or 'next')", targetBuf, sizeof(targetBuf))) {
            e->targetSceneName = targetBuf;
        }
        trackEntEdit("Edit Trigger Target Scene");
        {
            const auto preOnce = CaptureSingleEntityUndo(*e, "Toggle Trigger Once");
            if (ImGui::Checkbox("Trigger Once", &e->triggerOnce)) {
                PushUndoEntry(preOnce);
            }
        }
        const char* activeAlLabel = "<None>";
        if (const auto* al = m_level.FindActionListById(e->actionListId)) {
            activeAlLabel = al->name.c_str();
        }
        if (ImGui::BeginCombo("Action List", activeAlLabel)) {
            if (ImGui::Selectable("<None>", e->actionListId == 0)) {
                PushUndoEntry(CaptureSingleEntityUndo(*e, "Clear Trigger Action List"));
                e->actionListId = 0;
            }
            for (const auto& al : m_level.actionLists) {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "%s (#%u)##tal%u", al.name.c_str(), al.id, al.id);
                if (ImGui::Selectable(buf, e->actionListId == al.id)) {
                    PushUndoEntry(CaptureSingleEntityUndo(*e, "Assign Trigger Action List"));
                    e->actionListId = al.id;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::SmallButton("Open Action Lists Editor")) {
            m_showActionLists = true;
            for (int i = 0; i < static_cast<int>(m_level.actionLists.size()); ++i) {
                if (m_level.actionLists[static_cast<size_t>(i)].id == e->actionListId) {
                    m_selectedActionListIndex = i;
                    break;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+ Create & Link List")) {
            fps::scene::ActionList al;
            al.id = m_level.AllocateActionListId();
            al.name = e->name + "_Actions";
            m_level.actionLists.push_back(std::move(al));
            e->actionListId = m_level.actionLists.back().id;
            m_selectedActionListIndex = static_cast<int>(m_level.actionLists.size()) - 1;
            m_showActionLists = true;
        }
        ImGui::Separator();
        if (ImGui::Checkbox("Is Objective Zone (Domination)", &e->isObjectiveZone)) {
            if (e->isObjectiveZone && e->objectiveLabel.empty()) {
                e->objectiveLabel = "A";
            }
            if (e->isObjectiveZone) {
                e->tint = {0.22f, 0.65f, 0.98f, 0.55f};
            }
        }
        if (e->isObjectiveZone) {
            char objBuf[32] = {};
            std::strncpy(objBuf, e->objectiveLabel.c_str(), sizeof(objBuf) - 1);
            if (ImGui::InputText("Objective Label (A/B/C)", objBuf, sizeof(objBuf))) {
                e->objectiveLabel = objBuf;
            }
        }
    } else if (e->type == fps::scene::EntityType::Light) {
        ImGui::Separator();
        ImGui::Text("Light Settings");
        const char* kindNames[] = {"Point (Lamp / Fire)", "Spot (Cone)"};
        int kIdx = static_cast<int>(e->lightKind);
        if (ImGui::Combo("Light Kind", &kIdx, kindNames, 2)) {
            e->lightKind = static_cast<fps::scene::LightKind>(kIdx);
        }

        const char* modeNames[] = {"Realtime (Per-Pixel)", "Vertex Light (Fast)", "Baked Only (Lightmap)", "Mixed (Baked + Dynamic)"};
        int mIdx = static_cast<int>(e->lightMode);
        if (ImGui::Combo("Light Mode", &mIdx, modeNames, 4)) {
            e->lightMode = static_cast<fps::scene::LightBakeMode>(mIdx);
        }
        if (e->lightMode == fps::scene::LightBakeMode::BakedOnly) {
            ImGui::TextDisabled("Zero runtime GPU cost. Click 'Bake Lightmap' to apply.");
        } else if (e->lightMode == fps::scene::LightBakeMode::Mixed) {
            ImGui::TextDisabled("Bakes into static lightmaps + lights viewmodels & dynamic objects realtime.");
        }

        if (ImGui::ColorEdit3("Light Color", glm::value_ptr(e->lightColor))) {
            e->tint = {e->lightColor.r, e->lightColor.g, e->lightColor.b, 1.0f};
        }
        ImGui::DragFloat("Intensity", &e->lightIntensity, 0.05f, 0.0f, 50.0f);
        ImGui::DragFloat("Range (m)", &e->lightRange, 0.25f, 0.5f, 150.0f);

        if (e->lightKind == fps::scene::LightKind::Spot) {
            ImGui::DragFloat("Spot Inner (deg)", &e->lightSpotInnerDeg, 0.5f, 1.0f, 88.0f);
            ImGui::DragFloat("Spot Outer (deg)", &e->lightSpotOuterDeg, 0.5f, 2.0f, 89.5f);
            if (e->lightSpotOuterDeg < e->lightSpotInnerDeg + 1.0f) {
                e->lightSpotOuterDeg = std::min(89.5f, e->lightSpotInnerDeg + 1.0f);
            }
        }

        if (e->lightMode != fps::scene::LightBakeMode::BakedOnly) {
            ImGui::DragFloat("Flicker Amount", &e->lightFlickerAmplitude, 0.01f, 0.0f, 0.9f);
            ImGui::DragFloat("Flicker Speed (Hz)", &e->lightFlickerSpeed, 0.2f, 0.5f, 30.0f);
        }

        if (ImGui::Button("Lamp Preset")) {
            e->lightKind = fps::scene::LightKind::Point;
            e->lightColor = {1.0f, 0.88f, 0.68f};
            e->lightIntensity = 3.5f;
            e->lightRange = 16.0f;
            e->lightFlickerAmplitude = 0.0f;
            e->tint = {e->lightColor.r, e->lightColor.g, e->lightColor.b, 1.0f};
        }
        ImGui::SameLine();
        if (ImGui::Button("Fire Preset")) {
            e->lightKind = fps::scene::LightKind::Point;
            e->lightColor = {1.0f, 0.48f, 0.14f};
            e->lightIntensity = 4.2f;
            e->lightRange = 12.0f;
            e->lightFlickerAmplitude = 0.32f;
            e->lightFlickerSpeed = 7.5f;
            e->tint = {e->lightColor.r, e->lightColor.g, e->lightColor.b, 1.0f};
        }
        ImGui::SameLine();
        if (ImGui::Button("Neon Preset")) {
            e->lightKind = fps::scene::LightKind::Point;
            e->lightColor = {0.35f, 0.82f, 1.0f};
            e->lightIntensity = 3.0f;
            e->lightRange = 12.0f;
            e->lightFlickerAmplitude = 0.18f;
            e->lightFlickerSpeed = 16.0f;
            e->tint = {e->lightColor.r, e->lightColor.g, e->lightColor.b, 1.0f};
        }
    }

    ImGui::ColorEdit4("Tint", glm::value_ptr(e->tint));

    // Physics Collider Settings (StaticMesh)
    if (e->type == fps::scene::EntityType::StaticMesh) {
        ImGui::Separator();
        ImGui::Text("Physics Collider");
        const char* colModes[] = {"Auto", "None (Visual Only)", "Box Collider", "Mesh Triangles (Exact)"};
        int cmIdx = static_cast<int>(e->colliderMode);
        if (ImGui::Combo("Collider Mode", &cmIdx, colModes, 4)) {
            e->colliderMode = static_cast<fps::scene::ColliderMode>(cmIdx);
        }
        ImGui::Checkbox("Collider Only (Invisible in Game)", &e->colliderOnly);
    }

    // Distance LOD Settings (works on BOTH StaticMesh entities AND Empty LOD/Group containers!)
    if (e->type == fps::scene::EntityType::StaticMesh || e->type == fps::scene::EntityType::Empty) {
        ImGui::Separator();
        ImGui::Text("Distance LOD Settings");
        const int prevLod = e->lodLevel;
        if (ImGui::DragInt("LOD Tier (-1 = Always)", &e->lodLevel, 0.1f, -1, 3)) {
            if (prevLod < 0 && e->lodLevel >= 0 && e->lodMaxDist <= 0.0f) {
                if (e->lodLevel == 0)      { e->lodMinDist = 0.0f;  e->lodMaxDist = 30.0f; }
                else if (e->lodLevel == 1) { e->lodMinDist = 30.0f; e->lodMaxDist = 75.0f; }
                else                       { e->lodMinDist = 75.0f; e->lodMaxDist = 1000.0f; }
            } else if (e->lodLevel < 0) {
                e->lodMinDist = 0.0f;
                e->lodMaxDist = 0.0f;
            }
        }
        if (ImGui::SmallButton("Always")) { e->lodLevel = -1; e->lodMinDist = 0.0f; e->lodMaxDist = 0.0f; }
        ImGui::SameLine();
        if (ImGui::SmallButton("LOD0")) { e->lodLevel = 0; e->lodMinDist = 0.0f; e->lodMaxDist = m_blenderImportOpts.lod0MaxDist; }
        ImGui::SameLine();
        if (ImGui::SmallButton("LOD1")) { e->lodLevel = 1; e->lodMinDist = m_blenderImportOpts.lod0MaxDist; e->lodMaxDist = m_blenderImportOpts.lod1MaxDist; }
        ImGui::SameLine();
        if (ImGui::SmallButton("LOD2")) { e->lodLevel = 2; e->lodMinDist = m_blenderImportOpts.lod1MaxDist; e->lodMaxDist = 1000.0f; }

        if (e->lodLevel >= 0) {
            ImGui::DragFloat("LOD Min Dist (m)", &e->lodMinDist, 0.5f, 0.0f, 500.0f);
            bool noFarCull = (e->lodMaxDist >= 9000.0f);
            if (ImGui::Checkbox("No Far Cull (Keep Visible Forever)", &noFarCull)) {
                if (noFarCull) {
                    e->lodMaxDist = 10000.0f;
                } else {
                    e->lodMaxDist = std::max(e->lodMinDist + 45.0f, m_blenderImportOpts.lod1MaxDist);
                }
            }
            if (noFarCull) {
                ImGui::TextDisabled("LOD Max Dist: Infinite (never culled at far distance)");
            } else {
                ImGui::DragFloat("LOD Max Dist (m)", &e->lodMaxDist, 0.5f, 0.0f, 5000.0f);
                if (e->lodMaxDist > 0.0f && e->lodMaxDist < e->lodMinDist) {
                    e->lodMaxDist = e->lodMinDist;
                }
            }
        }

        // Check if this entity has child entities so we can offer recursive LOD batch controls
        const uint32_t selId = e->id;
        bool hasAnyChild = false;
        for (const auto& candidate : m_level.entities) {
            if (candidate.parentId == selId) {
                hasAnyChild = true;
                break;
            }
        }
        if (hasAnyChild) {
            auto isDescendantOfSel = [&](uint32_t entId) -> bool {
                uint32_t cur = entId;
                for (int guard = 0; cur != 0 && guard < 32; ++guard) {
                    const auto* p = m_level.FindEntityById(cur);
                    if (!p) return false;
                    if (p->parentId == selId) return true;
                    cur = p->parentId;
                }
                return false;
            };

            if (ImGui::Button("Apply This LOD to All Children")) {
                int count = 0;
                const int targetTier = e->lodLevel;
                const float targetMin = e->lodMinDist;
                const float targetMax = e->lodMaxDist;
                for (auto& ch : m_level.entities) {
                    if (ch.id != selId && isDescendantOfSel(ch.id)) {
                        ch.lodLevel = targetTier;
                        ch.lodMinDist = targetMin;
                        ch.lodMaxDist = targetMax;
                        ++count;
                    }
                }
                SetStatus("Applied LOD settings to " + std::to_string(count) + " child entities.");
            }

            ImGui::DragFloat("Group LOD0->LOD1 (m)", &m_blenderImportOpts.lod0MaxDist, 1.0f, 5.0f, 300.0f);
            ImGui::DragFloat("Group LOD1->LOD2 (m)", &m_blenderImportOpts.lod1MaxDist, 1.0f, 10.0f, 600.0f);
            if (ImGui::Button("Update Child LOD0/1/2 Distances")) {
                int count = 0;
                for (auto& ch : m_level.entities) {
                    if (ch.id == selId || !isDescendantOfSel(ch.id)) continue;
                    if (ch.lodLevel == 0) {
                        ch.lodMinDist = 0.0f;
                        ch.lodMaxDist = m_blenderImportOpts.lod0MaxDist;
                        ++count;
                    } else if (ch.lodLevel == 1) {
                        ch.lodMinDist = m_blenderImportOpts.lod0MaxDist;
                        ch.lodMaxDist = m_blenderImportOpts.lod1MaxDist;
                        ++count;
                    } else if (ch.lodLevel >= 2) {
                        ch.lodMinDist = m_blenderImportOpts.lod1MaxDist;
                        ch.lodMaxDist = 1000.0f;
                        ++count;
                    }
                }
                SetStatus("Updated LOD distances on " + std::to_string(count) + " descendant entities.");
            }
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
                e->materialSlotOverrides.clear();
                m_selectedModelNodeIndex = -1;
            }
            for (const auto& mp : m_discoveredModels) {
                if (ImGui::Selectable(mp.c_str(), mp == e->modelPath)) {
                    e->modelPath = mp;
                    e->scale = {1.0f, 1.0f, 1.0f};
                    e->nodeOverrides.clear();
                    e->materialSlotOverrides.clear();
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

            // 1. Materials Used in Mesh Data + Per-Slot Material & Texture Editing
            const auto& meshMats = mdl->GetMaterials();
            if (!meshMats.empty()) {
                char matHdr[96];
                std::snprintf(matHdr, sizeof(matHdr), "Materials Used in Mesh (%zu)###mesh_mats", meshMats.size());
                if (ImGui::CollapsingHeader(matHdr, ImGuiTreeNodeFlags_DefaultOpen)) {
                    auto extractAndAssignAll = [&]() -> std::vector<std::string> {
                        std::vector<std::string> extractedPaths;
                        try {
                            SaveActiveScene();
                            FPS_LOG_INFO("[Materials] Link/Extract started for '%s' (%zu slots)",
                                         e->modelPath.c_str(), meshMats.size());
                            fps::core::FlushLogFile();
                            const std::string modelStem = std::filesystem::path(e->modelPath).stem().string();
                            const std::string outDir = m_assetsRoot + "/Materials/" + modelStem;
                            const std::string projRoot = std::filesystem::path(m_assetsRoot).parent_path().generic_string();
                            if (mdl->ExtractAllMaterials(outDir, projRoot, extractedPaths)) {
                                if (e->materialSlotOverrides.size() < extractedPaths.size()) {
                                    e->materialSlotOverrides.resize(extractedPaths.size());
                                }
                                for (size_t si = 0; si < extractedPaths.size(); ++si) {
                                    if (e->IsMaterialSlotDeleted(static_cast<int>(si))) {
                                        continue;
                                    }
                                    if (!extractedPaths[si].empty()) {
                                        if (e->materialSlotOverrides[si].empty()) {
                                            e->materialSlotOverrides[si] = extractedPaths[si];
                                        }
                                        m_materials.GetOrLoad(e->materialSlotOverrides[si]);
                                    }
                                }
                                RefreshAssetDiscovery();
                            }
                            FPS_LOG_INFO("[Materials] Link/Extract finished (%zu paths)", extractedPaths.size());
                            fps::core::FlushLogFile();
                        } catch (const std::exception& ex) {
                            FPS_LOG_ERROR("[Materials] Link/Extract error: %s", ex.what());
                            fps::core::FlushLogFile();
                            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Material Extract Error", ex.what(), m_window.GetHandle());
                        }
                        return extractedPaths;
                    };

                    if (ImGui::Button("Link / Extract Shared Materials (.mat.json)", ImVec2(-1.0f, 26.0f))) {
                        const auto extractedPaths = extractAndAssignAll();
                        if (!extractedPaths.empty()) {
                            SetStatus("Linked/extracted " + std::to_string(extractedPaths.size()) + " shared materials (reusing existing library materials).");
                        } else {
                            SetStatus("Failed to link/extract materials from mesh.");
                        }
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Reuses existing .mat.json files of the same name from Assets/Materials/ (no duplicates!) and extracts only missing ones.");
                    }

                    int deletedSlotCount = 0;
                    for (size_t mi = 0; mi < meshMats.size(); ++mi) {
                        if (e->IsMaterialSlotDeleted(static_cast<int>(mi))) ++deletedSlotCount;
                    }
                    if (deletedSlotCount > 0) {
                        char restoreBtn[64];
                        std::snprintf(restoreBtn, sizeof(restoreBtn), "Restore Deleted Materials (%d)", deletedSlotCount);
                        if (ImGui::Button(restoreBtn, ImVec2(-1.0f, 22.0f))) {
                            for (size_t mi = 0; mi < meshMats.size(); ++mi) {
                                e->SetMaterialSlotDeleted(static_cast<int>(mi), false);
                            }
                            SetStatus("Restored all deleted material slots.");
                        }
                    }

                    const float listH = std::min(260.0f, 56.0f * static_cast<float>(meshMats.size()) + 14.0f);
                    ImGui::BeginChild("##mesh_mat_list", ImVec2(0, listH), true);
                    for (size_t mi = 0; mi < meshMats.size(); ++mi) {
                        const auto& slot = meshMats[mi];
                        const bool isDeleted = e->IsMaterialSlotDeleted(static_cast<int>(mi));
                        const std::string curOverride = (!isDeleted && mi < e->materialSlotOverrides.size()) ? e->materialSlotOverrides[mi] : "";
                        const fps::renderer::GpuMaterial* ovGpuMat = !curOverride.empty() ? m_materials.GetOrLoad(curOverride) : nullptr;

                        ImGui::PushID(static_cast<int>(mi));
                        if (isDeleted) {
                            ImGui::TextDisabled("[%zu] %s (%zu) [DELETED]", mi, slot.name.c_str(), slot.subMeshIndices.size());
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Restore")) {
                                e->SetMaterialSlotDeleted(static_cast<int>(mi), false);
                                SetStatus("Restored material slot: " + slot.name);
                            }
                            ImGui::PopID();
                            continue;
                        }

                        if (ovGpuMat && ovGpuMat->hasAlbedo && ovGpuMat->albedoTex.GetId() != 0) {
                            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(ovGpuMat->albedoTex.GetId())), ImVec2(24, 24));
                        } else if (const auto* tex = mdl->GetTextureByIndex(slot.albedoTextureIndex); tex && tex->GetId() != 0) {
                            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->GetId())), ImVec2(24, 24));
                        } else {
                            const glm::vec4 c = ovGpuMat ? ovGpuMat->asset.baseColor : slot.baseColor;
                            ImGui::ColorButton("##col", ImVec4(c.r, c.g, c.b, 1.0f), 0, ImVec2(24, 24));
                        }
                        ImGui::SameLine();
                        ImGui::Text("[%zu] %s (%zu)", mi, slot.name.c_str(), slot.subMeshIndices.size());
                        ImGui::SameLine();
                        const bool hasTex = (ovGpuMat && ovGpuMat->hasAlbedo) || (slot.albedoTextureIndex >= 0);
                        if (hasTex) {
                            ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.55f, 1.0f), "[TEX]");
                        } else {
                            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.30f, 1.0f), "[NO TEX]");
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Material Slot #%zu: %s\nOverride: %s\nSource URI: %s\nResolved Albedo: %s\nMetallic: %.2f | Roughness: %.2f",
                                              mi, slot.name.c_str(),
                                              curOverride.empty() ? "<Model Default>" : curOverride.c_str(),
                                              slot.sourceTextureUri.empty() ? "<none>" : slot.sourceTextureUri.c_str(),
                                              slot.resolvedAlbedoPath.empty() ? "<unresolved>" : slot.resolvedAlbedoPath.c_str(),
                                              slot.metallic, slot.roughness);
                        }

                        // Per-slot Material Override Picker + Edit + Reset + Delete
                        const char* slotPreview = curOverride.empty() ? "<Model Default>" : curOverride.c_str();
                        const float buttonsW = curOverride.empty() ? 92.0f : 118.0f;
                        ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - buttonsW));
                        if (ImGui::BeginCombo("##slot_mat", slotPreview)) {
                            if (ImGui::Selectable("<Model Default>", curOverride.empty())) {
                                if (mi < e->materialSlotOverrides.size()) {
                                    e->materialSlotOverrides[mi].clear();
                                }
                            }
                            for (const auto& item : m_browserAssets) {
                                if (item.category != "Materials") continue;
                                if (ImGui::Selectable(item.relPath.c_str(), item.relPath == curOverride)) {
                                    if (e->materialSlotOverrides.size() <= mi) {
                                        e->materialSlotOverrides.resize(mi + 1);
                                    }
                                    e->materialSlotOverrides[mi] = item.relPath;
                                    m_materials.GetOrLoad(item.relPath);
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Edit")) {
                            if (curOverride.empty()) {
                                const auto extractedPaths = extractAndAssignAll();
                                if (mi < extractedPaths.size() && !extractedPaths[mi].empty()) {
                                    if (e->materialSlotOverrides.size() <= mi) {
                                        e->materialSlotOverrides.resize(mi + 1);
                                    }
                                    e->materialSlotOverrides[mi] = extractedPaths[mi];
                                }
                            }
                            if (mi < e->materialSlotOverrides.size() && !e->materialSlotOverrides[mi].empty()) {
                                m_activeMaterialPath = e->materialSlotOverrides[mi];
                                m_materials.GetOrLoad(m_activeMaterialPath);
                                m_showMaterialEditor = true;
                            }
                        }
                        if (!curOverride.empty()) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("X")) {
                                e->materialSlotOverrides[mi].clear();
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Reset slot override back to model default");
                            }
                        }
                        ImGui::SameLine();
                        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.18f, 0.18f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.82f, 0.24f, 0.24f, 1.0f));
                        if (ImGui::SmallButton("Del")) {
                            e->SetMaterialSlotDeleted(static_cast<int>(mi), true);
                            SetStatus("Deleted material slot '" + slot.name + "' from mesh.");
                        }
                        ImGui::PopStyleColor(2);
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Delete/exclude this material slot from the mesh (hides its geometry, skips physics & unpack)");
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndChild();
                }
            }

            // 2. Unpack All Child Meshes into Editable Scene Entities
            if (e->modelSubMeshIndex < 0 && !subs.empty()) {
                if (ImGui::Button("Create Child Meshes in Scene (Unpack)", ImVec2(-1.0f, 28.0f))) {
                    try {
                        // Auto-save scene BEFORE unpacking so user never loses progress
                        SaveActiveScene();
                        FPS_LOG_INFO("[Unpack] Starting unpack for entity '%s' (model='%s', nodes=%zu, submeshes=%zu)",
                                     e->name.c_str(), e->modelPath.c_str(), nodes.size(), subs.size());
                        fps::core::FlushLogFile();

                        // Extract/link shared materials first so every child mesh automatically gets its own editable .mat.json!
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
                        const fps::scene::ColliderMode origColliderMode = e->colliderMode;
                        const std::vector<std::string> origMatOverrides = e->materialSlotOverrides;
                        const std::vector<fps::scene::ModelNodeOverride> origNodeOverrides = e->nodeOverrides;

                        // Convert this entity into a clean Empty parent container
                        e->type = fps::scene::EntityType::Empty;
                        e->modelPath.clear();
                        e->modelSubMeshIndex = -1;
                        e->nodeOverrides.clear();
                        e->materialSlotOverrides.clear();

                        std::vector<fps::scene::LevelEntity> spawnedChildren;
                        uint32_t nextId = m_level.AllocateEntityId();

                        auto findOrigNodeOverride = [&](int nodeIdx) -> const fps::scene::ModelNodeOverride* {
                            for (const auto& ov : origNodeOverrides) {
                                if (ov.nodeIndex == nodeIdx) return &ov;
                            }
                            return nullptr;
                        };
                        auto isOrigSlotDeleted = [&](int slotIdx) -> bool {
                            return slotIdx >= 0 && slotIdx < static_cast<int>(origMatOverrides.size()) &&
                                   origMatOverrides[static_cast<size_t>(slotIdx)] == fps::scene::LevelEntity::kDeletedMaterialSlot;
                        };
                        auto resolveChildMat = [&](int slotIdx) -> std::string {
                            if (slotIdx >= 0 && slotIdx < static_cast<int>(origMatOverrides.size()) &&
                                !origMatOverrides[static_cast<size_t>(slotIdx)].empty() &&
                                origMatOverrides[static_cast<size_t>(slotIdx)] != fps::scene::LevelEntity::kDeletedMaterialSlot) {
                                return origMatOverrides[static_cast<size_t>(slotIdx)];
                            }
                            if (slotIdx >= 0 && slotIdx < static_cast<int>(extractedMatPaths.size()) &&
                                !extractedMatPaths[static_cast<size_t>(slotIdx)].empty()) {
                                return extractedMatPaths[static_cast<size_t>(slotIdx)];
                            }
                            return {};
                        };

                        if (!nodes.empty()) {
                            bool hasExplicitColliderNodes = false;
                            std::vector<uint8_t> hasContentInSubtree(nodes.size(), 0);
                            for (size_t ni = 0; ni < nodes.size(); ++ni) {
                                if (nodes[ni].isColliderNode) {
                                    hasExplicitColliderNodes = true;
                                }
                                if (!nodes[ni].subMeshIndices.empty()) {
                                    hasContentInSubtree[ni] = 1;
                                }
                            }
                            // Propagate subtree content upward so parent Empty/Group/LOD nodes are preserved
                            for (int ni = static_cast<int>(nodes.size()) - 1; ni >= 0; --ni) {
                                if (hasContentInSubtree[static_cast<size_t>(ni)] &&
                                    nodes[static_cast<size_t>(ni)].parentIndex >= 0 &&
                                    nodes[static_cast<size_t>(ni)].parentIndex < ni) {
                                    hasContentInSubtree[static_cast<size_t>(nodes[static_cast<size_t>(ni)].parentIndex)] = 1;
                                }
                            }

                            std::vector<uint32_t> nodeToEntityId(nodes.size(), 0);
                            auto findParentEntId = [&](int parentNodeIdx) -> uint32_t {
                                int cur = parentNodeIdx;
                                for (int guard = 0; cur >= 0 && cur < static_cast<int>(nodes.size()) && guard < 64; ++guard) {
                                    if (nodeToEntityId[static_cast<size_t>(cur)] != 0) {
                                        return nodeToEntityId[static_cast<size_t>(cur)];
                                    }
                                    cur = nodes[static_cast<size_t>(cur)].parentIndex;
                                }
                                return parentId;
                            };

                            for (size_t ni = 0; ni < nodes.size(); ++ni) {
                                if (!hasContentInSubtree[ni]) continue;

                                const auto& nd = nodes[ni];
                                const auto* ov = findOrigNodeOverride(static_cast<int>(ni));
                                const bool selfVis = ov ? ov->visible : true;

                                // Preserve exact local transform relative to parent node (avoids shear & position drift!)
                                glm::mat4 localMat = nd.localMatrix;
                                if (ov) {
                                    glm::mat4 delta(1.0f);
                                    delta = glm::translate(delta, ov->positionOffset);
                                    delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.y), {0.0f, 1.0f, 0.0f});
                                    delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.x), {1.0f, 0.0f, 0.0f});
                                    delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.z), {0.0f, 0.0f, 1.0f});
                                    delta = glm::scale(delta, ov->scaleMultiplier);
                                    localMat = localMat * delta;
                                }

                                glm::vec3 localPos{0.0f}, localRotDeg{0.0f}, localScale{1.0f};
                                fps::scene::LevelEntity::DecomposeMatrixYXZ(localMat, localPos, localRotDeg, localScale);
                                const uint32_t pEntId = findParentEntId(nd.parentIndex);

                                // Collect active (non-deleted) submeshes on this node
                                std::vector<int> validSubs;
                                validSubs.reserve(nd.subMeshIndices.size());
                                for (int subIdx : nd.subMeshIndices) {
                                    if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
                                    if (!nd.isColliderNode && isOrigSlotDeleted(subs[subIdx].materialSlotIndex)) continue;
                                    validSubs.push_back(subIdx);
                                }

                                if (validSubs.empty()) {
                                    // Preserve Empty / Group / LOD container node with its exact local transform & LOD window
                                    fps::scene::LevelEntity grp;
                                    grp.id = nextId++;
                                    grp.parentId = pEntId;
                                    grp.enabled = selfVis;
                                    grp.type = fps::scene::EntityType::Empty;
                                    grp.name = nd.name;
                                    grp.position = localPos;
                                    grp.rotationDeg = localRotDeg;
                                    grp.scale = localScale;
                                    grp.lodLevel = nd.lodLevel;
                                    grp.lodMinDist = nd.lodMinDist;
                                    grp.lodMaxDist = nd.lodMaxDist;
                                    nodeToEntityId[ni] = grp.id;
                                    spawnedChildren.push_back(std::move(grp));
                                    continue;
                                }

                                // If this node has multiple materials, create a parent Empty holding the node's transform
                                // so all material submeshes + any child objects move together as one hierarchy unit!
                                uint32_t meshParentId = pEntId;
                                const bool useMultiMatContainer = (validSubs.size() > 1);
                                if (useMultiMatContainer) {
                                    fps::scene::LevelEntity grp;
                                    grp.id = nextId++;
                                    grp.parentId = pEntId;
                                    grp.enabled = selfVis;
                                    grp.type = fps::scene::EntityType::Empty;
                                    grp.name = nd.name;
                                    grp.position = localPos;
                                    grp.rotationDeg = localRotDeg;
                                    grp.scale = localScale;
                                    grp.lodLevel = nd.lodLevel;
                                    grp.lodMinDist = nd.lodMinDist;
                                    grp.lodMaxDist = nd.lodMaxDist;
                                    nodeToEntityId[ni] = grp.id;
                                    meshParentId = grp.id;
                                    spawnedChildren.push_back(std::move(grp));
                                }

                                for (int subIdx : validSubs) {
                                    const auto& sub = subs[subIdx];
                                    fps::scene::LevelEntity child;
                                    child.id = nextId++;
                                    child.parentId = meshParentId;
                                    child.enabled = useMultiMatContainer ? true : selfVis;
                                    child.type = fps::scene::EntityType::StaticMesh;
                                    child.name = useMultiMatContainer ? (nd.name + "_" + sub.materialName) : nd.name;
                                    child.modelPath = origModelPath;
                                    child.modelTexturePath = origTexPath;
                                    child.modelSubMeshIndex = subIdx;
                                    child.animationClipIndex = origClipIdx;
                                    child.tint = origTint;

                                    if (nd.isColliderNode) {
                                        child.colliderOnly = true;
                                        child.colliderMode = nd.isBoxColliderNode
                                            ? fps::scene::ColliderMode::Box
                                            : fps::scene::ColliderMode::MeshTriangles;
                                        child.tint = {0.15f, 0.95f, 0.45f, 0.55f};
                                    } else {
                                        child.lodLevel = nd.lodLevel;
                                        child.lodMinDist = nd.lodMinDist;
                                        child.lodMaxDist = nd.lodMaxDist;
                                        if (nd.lodLevel > 0) {
                                            child.colliderMode = fps::scene::ColliderMode::None;
                                        } else if (origColliderMode == fps::scene::ColliderMode::Auto) {
                                            child.colliderMode = (!hasExplicitColliderNodes && !sub.isSkinned)
                                                ? fps::scene::ColliderMode::MeshTriangles
                                                : fps::scene::ColliderMode::None;
                                        } else {
                                            child.colliderMode = origColliderMode;
                                        }
                                        child.materialPath = resolveChildMat(sub.materialSlotIndex);
                                    }

                                    if (!useMultiMatContainer && !sub.isSkinned) {
                                        child.position = localPos;
                                        child.rotationDeg = localRotDeg;
                                        child.scale = localScale;
                                    }
                                    if (nodeToEntityId[ni] == 0) {
                                        nodeToEntityId[ni] = child.id;
                                    }
                                    spawnedChildren.push_back(std::move(child));
                                }
                            }
                        } else {
                            for (size_t si = 0; si < subs.size(); ++si) {
                                const auto& sub = subs[si];
                                if (isOrigSlotDeleted(sub.materialSlotIndex)) {
                                    continue;
                                }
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
                                child.colliderMode = (origColliderMode == fps::scene::ColliderMode::Auto)
                                    ? (sub.isSkinned ? fps::scene::ColliderMode::None : fps::scene::ColliderMode::MeshTriangles)
                                    : origColliderMode;
                                child.materialPath = resolveChildMat(sub.materialSlotIndex);
                                spawnedChildren.push_back(std::move(child));
                            }
                        }

                        const size_t createdCount = spawnedChildren.size();
                        m_level.entities.reserve(m_level.entities.size() + createdCount);
                        for (auto& ch : spawnedChildren) {
                            m_level.entities.push_back(std::move(ch));
                        }
                        m_selectedModelNodeIndex = -1;
                        FPS_LOG_INFO("[Unpack] Successfully created %zu child meshes", createdCount);
                        fps::core::FlushLogFile();
                        SetStatus("Saved scene & created " + std::to_string(createdCount) + " editable child meshes!");
                        ImGui::End();
                        return;
                    } catch (const std::exception& ex) {
                        FPS_LOG_ERROR("[Unpack] Failed with exception: %s", ex.what());
                        fps::core::FlushLogFile();
                        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Unpack Error", ex.what(), m_window.GetHandle());
                    }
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
    if (ImGui::Button("Duplicate (+Children)")) {
        PushUndoEntry(CaptureEntityListUndo("Duplicate Entity"));
        std::vector<uint32_t> roots = m_selectedEntityIds.empty()
            ? std::vector<uint32_t>{e->id} : m_selectedEntityIds;
        std::vector<uint32_t> newIds;
        for (uint32_t rid : roots) {
            bool hasSelAncestor = false;
            if (const auto* ent = m_level.FindEntityById(rid)) {
                uint32_t cur = ent->parentId;
                for (int g = 0; cur != 0 && g < 32; ++g) {
                    if (IsEntitySelected(cur)) { hasSelAncestor = true; break; }
                    const auto* p = m_level.FindEntityById(cur);
                    cur = p ? p->parentId : 0;
                }
            }
            if (!hasSelAncestor) {
                const uint32_t cid = DuplicateEntityRecursive(rid, {1.5f, 0.0f, 0.0f});
                if (cid != 0) newIds.push_back(cid);
            }
        }
        if (!newIds.empty()) {
            m_selectedEntityIds = newIds;
            m_selectedEntityId = newIds.back();
            m_scrollHierarchyToSelected = true;
        }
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

    // Live Attachments Preview (Phase 17B)
    if (ImGui::CollapsingHeader("Attachments Preview (PIE)")) {
        static std::vector<fps::shooting::WeaponAttachment> s_attCatalog;
        static std::vector<std::string> s_previewIds;
        static bool s_attLoaded = false;
        if (!s_attLoaded) {
            s_attLoaded = true;
            if (!fps::shooting::LoadAttachmentsCatalogJson(m_assetsRoot + "/Weapons/attachments.json", s_attCatalog)) {
                s_attCatalog = fps::shooting::CreateDefaultAttachmentsCatalog();
            }
        }
        bool attChanged = false;
        for (const auto& att : s_attCatalog) {
            auto it = std::find(s_previewIds.begin(), s_previewIds.end(), att.id);
            bool eq = (it != s_previewIds.end());
            const std::string lbl = att.name + " [" + fps::shooting::GetAttachmentSlotName(att.slot) + "]";
            if (ImGui::Checkbox(lbl.c_str(), &eq)) {
                if (eq) {
                    s_previewIds.push_back(att.id);
                } else if (it != s_previewIds.end()) {
                    s_previewIds.erase(it);
                }
                attChanged = true;
            }
        }
        if (attChanged && m_inPie && m_selectedWeaponIndex >= 0 &&
            m_selectedWeaponIndex < static_cast<int>(m_level.weapons.size())) {
            if (auto* liveCfg = m_pieWeapons.GetMutableWeaponConfig(m_selectedWeaponIndex)) {
                *liveCfg = fps::shooting::ApplyAttachmentsToWeapon(
                    m_level.weapons[static_cast<size_t>(m_selectedWeaponIndex)], s_attCatalog, s_previewIds);
                SetStatus("Applied attachment preview to PIE weapon.");
            }
        }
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
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.72f, 1.0f));
    if (ImGui::Button("Open Weapon Visual Editor (3D, Multi-Material & Sockets)", ImVec2(-1.0f, 26.0f))) {
        m_showWeaponVisualEditor = true;
    }
    ImGui::PopStyleColor();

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

            ImGui::Separator();
            ImGui::Text("Live Weapon View Preview (PIE)");
            ImGui::RadioButton("Auto (Input)", &m_weaponPreviewViewMode, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Hip", &m_weaponPreviewViewMode, 1);
            ImGui::SameLine();
            ImGui::RadioButton("ADS", &m_weaponPreviewViewMode, 2);
            ImGui::SameLine();
            ImGui::RadioButton("Run", &m_weaponPreviewViewMode, 3);
            ImGui::SameLine();
            ImGui::RadioButton("Crouch", &m_weaponPreviewViewMode, 4);
            if (m_inPie) {
                if (m_pieWeapons.GetActiveSlot() != m_selectedWeaponIndex) {
                    m_pieWeapons.EquipSlot(m_selectedWeaponIndex, true);
                }
                ImGui::TextDisabled("Live ADS Blend: %.0f%% | Active FOV: %.1f deg",
                                    m_pieWeapons.GetAdsAlpha() * 100.0f,
                                    m_pieWeapons.GetCurrentFov(75.0f));
            } else {
                ImGui::TextDisabled("Click Play (PIE) and press ESC to unlock cursor & tune Hip/ADS/Run/Crouch live.");
            }

            ImGui::DragFloat3("Hip Offset", glm::value_ptr(w.handling.viewmodelOffset), 0.005f, -2.0f, 2.0f);
            ImGui::DragFloat3("ADS Offset", glm::value_ptr(vm.adsOffset), 0.005f, -2.0f, 2.0f);
            ImGui::SliderFloat("ADS FOV##vm", &w.handling.adsFov, 15.0f, 75.0f);
            ImGui::DragFloat3("Rotation (deg)", glm::value_ptr(vm.rotationDeg), 1.0f, -360.0f, 360.0f);
            ImGui::DragFloat("Scale##vm", &vm.scale, 0.01f, 0.005f, 20.0f);

            ImGui::Separator();
            ImGui::TextDisabled("Run / Sprint Pose (delta from Hip)");
            ImGui::DragFloat3("Run Offset", glm::value_ptr(vm.runOffset), 0.005f, -1.0f, 1.0f);
            ImGui::DragFloat3("Run Rotation (deg)", glm::value_ptr(vm.runRotationDeg), 0.5f, -90.0f, 90.0f);
            ImGui::TextDisabled("Crouch Pose (delta from Hip)");
            ImGui::DragFloat3("Crouch Offset", glm::value_ptr(vm.crouchOffset), 0.005f, -1.0f, 1.0f);
            ImGui::DragFloat3("Crouch Rotation (deg)", glm::value_ptr(vm.crouchRotationDeg), 0.5f, -90.0f, 90.0f);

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
                    clipPicker("Reload Clip (Simple)", vm.reloadClipIndex);
                    clipPicker("Charge Clip (After Empty Reload)", vm.chargeClipIndex);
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
        ImGui::SliderFloat("ADS Recoil Mult", &w.recoil.adsRecoilMultiplier, 0.0f, 1.5f, "%.2fx");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Recoil kick multiplier while ADS/Zoomed (0.0 = fully suppressed, 1.0 = full hip recoil)");
        }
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

void EditorApp::DrawWeaponVisualEditorPanel() {
    ImGui::SetNextWindowSize(ImVec2(980.0f, 620.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Weapon Visual Editor", &m_showWeaponVisualEditor)) {
        ImGui::End();
        return;
    }

    if (m_level.weapons.empty()) {
        ImGui::TextDisabled("No weapon configs loaded. Create or load a weapon in Live Weapon Tuner.");
        ImGui::End();
        return;
    }

    m_selectedWeaponIndex = std::clamp(m_selectedWeaponIndex, 0, static_cast<int>(m_level.weapons.size()) - 1);

    // Top bar: Weapon picker + Test Fire + Save
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::BeginCombo("##wve_weapon", m_level.weapons[m_selectedWeaponIndex].name.c_str())) {
        for (int i = 0; i < static_cast<int>(m_level.weapons.size()); ++i) {
            char lbl[128];
            std::snprintf(lbl, sizeof(lbl), "[%d] %s##wve%d", i + 1, m_level.weapons[i].name.c_str(), i);
            if (ImGui::Selectable(lbl, i == m_selectedWeaponIndex)) {
                m_selectedWeaponIndex = i;
                if (m_inPie) m_pieWeapons.EquipSlot(i, false);
            }
        }
        ImGui::EndCombo();
    }

    auto& w = m_level.weapons[m_selectedWeaponIndex];
    auto& vm = w.viewmodel;

    // Clamp selection index if custom sockets shrank
    const int maxSel = 4 + static_cast<int>(vm.childSockets.size());
    m_weaponEditSelection = std::clamp(m_weaponEditSelection, 0, maxSel);

    ImGui::SameLine();
    if (ImGui::Button("Test Fire VFX")) {
        m_weaponPreviewFlashTimer = 0.08f;
        m_weaponPreviewShellTimer = 1.2f;
        m_weaponPreviewShellPos = vm.shellEjectOffset;
        const float dLen = glm::length(vm.shellEjectDir);
        const glm::vec3 dir = (dLen > 1e-4f) ? (vm.shellEjectDir / dLen) : glm::vec3{1.0f, 0.55f, 0.15f};
        m_weaponPreviewShellVel = dir * 1.45f + glm::vec3{0.0f, 0.55f, 0.0f};
        if (!vm.modelPath.empty() && vm.fireClipIndex >= 0) {
            if (const auto* mdl = m_models.GetOrLoad(vm.modelPath, vm.textureDir); mdl && mdl->HasSkinning()) {
                if (vm.fireClipIndex < static_cast<int>(mdl->GetSkeleton().clips.size())) {
                    m_weaponAnimClipIndex = vm.fireClipIndex;
                    m_weaponAnimPlaying = true;
                    m_weaponPreviewAnimator.PlayRange(vm.fireClipIndex, vm.fireRange.x, vm.fireRange.y, false);
                }
            }
        }
    }
    ImGui::SameLine();
    ImGui::Checkbox("Markers", &m_weaponShowMarkers);
    ImGui::SameLine();
    ImGui::Checkbox("Hands", &m_weaponShowHandsInPreview);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.28f, 1.0f));
    if (ImGui::Button("Save Weapon JSON")) {
        const std::string outPath = m_assetsRoot + "/Weapons/" + w.id + ".json";
        if (fps::shooting::SaveWeaponConfigToFile(outPath, w)) {
            SetStatus("Saved weapon config: " + outPath);
        }
    }
    ImGui::PopStyleColor();

    ImGui::Separator();

    // Reusable Multi-Material Slot Editor for both Weapon Model & Hands Model
    auto drawMultiMaterialSlotEditor = [&](const char* idTag,
                                           const std::string& modelPath,
                                           const std::string& textureDir,
                                           std::vector<std::string>& slotOverrides,
                                           auto isDeletedFn,
                                           auto setDeletedFn) {
        if (modelPath.empty()) {
            ImGui::TextDisabled("Assign a custom .fbx / .gltf / .glb model to edit its multi-material slots.");
            return;
        }
        const auto* mdl = m_models.GetOrLoad(modelPath, textureDir);
        if (!mdl) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "Failed to load model: %s", modelPath.c_str());
            return;
        }
        const auto& meshMats = mdl->GetMaterials();
        ImGui::TextDisabled("Submeshes: %zu | Material Slots: %zu | Bones: %zu | Clips: %zu",
                            mdl->GetSubMeshes().size(), meshMats.size(),
                            mdl->GetSkeleton().bones.size(), mdl->GetSkeleton().clips.size());
        if (meshMats.empty()) {
            ImGui::TextDisabled("No material slots found in model.");
            return;
        }

        ImGui::PushID(idTag);
        auto extractAndAssignAll = [&]() -> std::vector<std::string> {
            std::vector<std::string> extractedPaths;
            try {
                const std::string modelStem = std::filesystem::path(modelPath).stem().string();
                const std::string outDir = m_assetsRoot + "/Materials/" + modelStem;
                const std::string projRoot = std::filesystem::path(m_assetsRoot).parent_path().generic_string();
                if (mdl->ExtractAllMaterials(outDir, projRoot, extractedPaths)) {
                    if (slotOverrides.size() < extractedPaths.size()) {
                        slotOverrides.resize(extractedPaths.size());
                    }
                    for (size_t si = 0; si < extractedPaths.size(); ++si) {
                        if (isDeletedFn(static_cast<int>(si))) continue;
                        if (!extractedPaths[si].empty()) {
                            if (slotOverrides[si].empty()) {
                                slotOverrides[si] = extractedPaths[si];
                            }
                            m_materials.GetOrLoad(slotOverrides[si]);
                        }
                    }
                    RefreshAssetDiscovery();
                }
            } catch (const std::exception& ex) {
                FPS_LOG_ERROR("[WeaponMaterials] Extract error: %s", ex.what());
            }
            return extractedPaths;
        };

        if (ImGui::Button("Link / Extract Shared Materials (.mat.json)", ImVec2(-1.0f, 26.0f))) {
            const auto extracted = extractAndAssignAll();
            if (!extracted.empty()) {
                SetStatus("Linked/extracted " + std::to_string(extracted.size()) + " materials for " + modelPath);
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Extracts all material slots to .mat.json (reusing existing shared materials of the same name) so you can edit textures & PBR properties per slot.");
        }

        int deletedCount = 0;
        for (size_t mi = 0; mi < meshMats.size(); ++mi) {
            if (isDeletedFn(static_cast<int>(mi))) ++deletedCount;
        }
        if (deletedCount > 0) {
            char restoreBtn[64];
            std::snprintf(restoreBtn, sizeof(restoreBtn), "Restore Deleted Materials (%d)", deletedCount);
            if (ImGui::Button(restoreBtn, ImVec2(-1.0f, 22.0f))) {
                for (size_t mi = 0; mi < meshMats.size(); ++mi) {
                    setDeletedFn(static_cast<int>(mi), false);
                }
            }
        }

        const float listH = std::min(300.0f, 58.0f * static_cast<float>(meshMats.size()) + 16.0f);
        ImGui::BeginChild("##wve_mat_slots", ImVec2(0, listH), true);
        for (size_t mi = 0; mi < meshMats.size(); ++mi) {
            const auto& slot = meshMats[mi];
            const bool isDeleted = isDeletedFn(static_cast<int>(mi));
            const std::string curOverride = (!isDeleted && mi < slotOverrides.size()) ? slotOverrides[mi] : "";
            const fps::renderer::GpuMaterial* ovGpuMat = !curOverride.empty() ? m_materials.GetOrLoad(curOverride) : nullptr;

            ImGui::PushID(static_cast<int>(mi));
            if (isDeleted) {
                ImGui::TextDisabled("[%zu] %s (%zu) [HIDDEN]", mi, slot.name.c_str(), slot.subMeshIndices.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("Restore")) {
                    setDeletedFn(static_cast<int>(mi), false);
                }
                ImGui::PopID();
                continue;
            }

            if (ovGpuMat && ovGpuMat->hasAlbedo && ovGpuMat->albedoTex.GetId() != 0) {
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(ovGpuMat->albedoTex.GetId())), ImVec2(24, 24));
            } else if (const auto* tex = mdl->GetTextureByIndex(slot.albedoTextureIndex); tex && tex->GetId() != 0) {
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->GetId())), ImVec2(24, 24));
            } else {
                const glm::vec4 c = ovGpuMat ? ovGpuMat->asset.baseColor : slot.baseColor;
                ImGui::ColorButton("##col", ImVec4(c.r, c.g, c.b, 1.0f), 0, ImVec2(24, 24));
            }
            ImGui::SameLine();
            ImGui::Text("[%zu] %s (%zu)", mi, slot.name.c_str(), slot.subMeshIndices.size());
            ImGui::SameLine();
            const bool hasTex = (ovGpuMat && ovGpuMat->hasAlbedo) || (slot.albedoTextureIndex >= 0);
            if (hasTex) {
                ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.55f, 1.0f), "[TEX]");
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.30f, 1.0f), "[NO TEX]");
            }

            const char* slotPreview = curOverride.empty() ? "<Model Default>" : curOverride.c_str();
            const float buttonsW = curOverride.empty() ? 92.0f : 118.0f;
            ImGui::SetNextItemWidth(std::max(80.0f, ImGui::GetContentRegionAvail().x - buttonsW));
            if (ImGui::BeginCombo("##slot_mat", slotPreview)) {
                if (ImGui::Selectable("<Model Default>", curOverride.empty())) {
                    if (mi < slotOverrides.size()) slotOverrides[mi].clear();
                }
                for (const auto& item : m_browserAssets) {
                    if (item.category != "Materials") continue;
                    if (ImGui::Selectable(item.relPath.c_str(), item.relPath == curOverride)) {
                        if (slotOverrides.size() <= mi) slotOverrides.resize(mi + 1);
                        slotOverrides[mi] = item.relPath;
                        m_materials.GetOrLoad(item.relPath);
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Edit")) {
                if (curOverride.empty()) {
                    const auto extracted = extractAndAssignAll();
                    if (mi < extracted.size() && !extracted[mi].empty()) {
                        if (slotOverrides.size() <= mi) slotOverrides.resize(mi + 1);
                        slotOverrides[mi] = extracted[mi];
                    }
                }
                if (mi < slotOverrides.size() && !slotOverrides[mi].empty()) {
                    m_activeMaterialPath = slotOverrides[mi];
                    m_materials.GetOrLoad(m_activeMaterialPath);
                    m_showMaterialEditor = true;
                }
            }
            if (!curOverride.empty()) {
                ImGui::SameLine();
                if (ImGui::SmallButton("X")) {
                    slotOverrides[mi].clear();
                }
            }
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.18f, 0.18f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.82f, 0.24f, 0.24f, 1.0f));
            if (ImGui::SmallButton("Del")) {
                setDeletedFn(static_cast<int>(mi), true);
            }
            ImGui::PopStyleColor(2);
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::PopID();
    };

    // Split layout: Left = Interactive 3D Weapon Preview + ImGuizmo; Right = Hierarchy, Sockets, Weapon/Hands Multi-Materials
    const float totalW = ImGui::GetContentRegionAvail().x;
    const float leftW = std::max(320.0f, totalW * 0.54f);

    // ==================== LEFT PANE: 3D WEAPON PREVIEW & GIZMO ====================
    ImGui::BeginChild("##wve_left", ImVec2(leftW, 0.0f), false);

    // Camera Presets & Gizmo Toolbar
    if (ImGui::SmallButton("3/4")) {
        m_weaponPreviewCamMode = 0; m_weaponPreviewYaw = 0.65f; m_weaponPreviewPitch = 0.22f; m_weaponPreviewDist = 1.05f;
        m_weaponPreviewTarget = {0.0f, 0.0f, -0.12f};
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Right")) {
        m_weaponPreviewCamMode = 0; m_weaponPreviewYaw = 1.5708f; m_weaponPreviewPitch = 0.05f; m_weaponPreviewDist = 1.0f;
        m_weaponPreviewTarget = {0.0f, 0.0f, -0.12f};
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Left")) {
        m_weaponPreviewCamMode = 0; m_weaponPreviewYaw = -1.5708f; m_weaponPreviewPitch = 0.05f; m_weaponPreviewDist = 1.0f;
        m_weaponPreviewTarget = {0.0f, 0.0f, -0.12f};
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Top")) {
        m_weaponPreviewCamMode = 0; m_weaponPreviewYaw = 0.0f; m_weaponPreviewPitch = 1.45f; m_weaponPreviewDist = 1.1f;
        m_weaponPreviewTarget = {0.0f, 0.0f, -0.12f};
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("FPS Hip")) { m_weaponPreviewCamMode = 1; }
    ImGui::SameLine();
    if (ImGui::SmallButton("FPS ADS")) { m_weaponPreviewCamMode = 2; }

    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    if (ImGui::RadioButton("Move##wg", m_weaponGizmoOp == ImGuizmo::TRANSLATE)) m_weaponGizmoOp = ImGuizmo::TRANSLATE;
    ImGui::SameLine();
    if (ImGui::RadioButton("Rot##wg", m_weaponGizmoOp == ImGuizmo::ROTATE)) m_weaponGizmoOp = ImGuizmo::ROTATE;
    ImGui::SameLine();
    if (ImGui::RadioButton("Scale##wg", m_weaponGizmoOp == ImGuizmo::SCALE)) m_weaponGizmoOp = ImGuizmo::SCALE;

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    m_weaponPreviewWidth = std::max(160, static_cast<int>(avail.x));
    m_weaponPreviewHeight = std::max(160, static_cast<int>(avail.y - 22.0f));
    const ImVec2 imgPos = ImGui::GetCursorScreenPos();
    const ImVec2 imgSize(static_cast<float>(m_weaponPreviewWidth), static_cast<float>(m_weaponPreviewHeight));

    ImGui::Image(
        static_cast<ImTextureID>(static_cast<uintptr_t>(m_weaponPreviewFbo.GetColorTextureId())),
        imgSize, ImVec2(0, 1), ImVec2(1, 0));

    const bool previewHovered = ImGui::IsItemHovered();

    // Compute active weapon root matrix (matches RenderWeaponPreview)
    glm::mat4 weaponRoot(1.0f);
    if (m_weaponPreviewCamMode == 1) weaponRoot = glm::translate(glm::mat4(1.0f), w.handling.viewmodelOffset);
    else if (m_weaponPreviewCamMode == 2) weaponRoot = glm::translate(glm::mat4(1.0f), vm.adsOffset);

    const glm::mat4 view = m_weaponPreviewCamera.GetViewMatrix();
    const glm::mat4 proj = m_weaponPreviewCamera.GetProjectionMatrix();
    const glm::mat4 viewProj = proj * view;

    // Draw projected 2D labels for child attach points + FPS center crosshair
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(imgPos, ImVec2(imgPos.x + imgSize.x, imgPos.y + imgSize.y), true);

        auto drawLabel3D = [&](const glm::vec3& localPt, const char* text, ImU32 col) {
            const glm::vec4 clip = viewProj * weaponRoot * glm::vec4(localPt, 1.0f);
            if (clip.w <= 0.01f) return;
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            const ImVec2 sp(imgPos.x + (ndc.x * 0.5f + 0.5f) * imgSize.x,
                            imgPos.y + (0.5f - ndc.y * 0.5f) * imgSize.y);
            dl->AddText(ImVec2(sp.x + 8.0f, sp.y - 7.0f), IM_COL32(0, 0, 0, 220), text);
            dl->AddText(ImVec2(sp.x + 7.0f, sp.y - 8.0f), col, text);
        };

        if (m_weaponShowMarkers) {
            drawLabel3D(vm.bulletSpawnOffset, "Bullet Spawn", IM_COL32(255, 195, 65, 255));
            drawLabel3D(vm.shellEjectOffset, "Shell Eject", IM_COL32(80, 235, 255, 255));
            drawLabel3D(vm.scopeAimOffset, "ADS Sight", IM_COL32(105, 255, 120, 255));
            for (const auto& sock : vm.childSockets) {
                if (sock.visible) {
                    drawLabel3D(sock.position, sock.name.c_str(), IM_COL32(150, 200, 255, 255));
                }
            }
        }

        if (m_weaponPreviewCamMode == 1 || m_weaponPreviewCamMode == 2) {
            const ImVec2 c(imgPos.x + imgSize.x * 0.5f, imgPos.y + imgSize.y * 0.5f);
            dl->AddLine(ImVec2(c.x - 10, c.y), ImVec2(c.x - 3, c.y), IM_COL32(255, 255, 255, 180), 1.5f);
            dl->AddLine(ImVec2(c.x + 3, c.y), ImVec2(c.x + 10, c.y), IM_COL32(255, 255, 255, 180), 1.5f);
            dl->AddLine(ImVec2(c.x, c.y - 10), ImVec2(c.x, c.y - 3), IM_COL32(255, 255, 255, 180), 1.5f);
            dl->AddLine(ImVec2(c.x, c.y + 3), ImVec2(c.x, c.y + 10), IM_COL32(255, 255, 255, 180), 1.5f);
        }
        dl->PopClipRect();
    }

    // Interactive 3D ImGuizmo for the selected weapon node / child point
    {
        ImGuizmo::SetID(4201);
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(imgPos.x, imgPos.y, imgSize.x, imgSize.y);

        auto buildTRS = [](const glm::vec3& pos, const glm::vec3& rotDeg, const glm::vec3& sc) {
            glm::mat4 m(1.0f);
            m = glm::translate(m, pos);
            m = glm::rotate(m, glm::radians(rotDeg.y), {0.0f, 1.0f, 0.0f});
            m = glm::rotate(m, glm::radians(rotDeg.x), {1.0f, 0.0f, 0.0f});
            m = glm::rotate(m, glm::radians(rotDeg.z), {0.0f, 0.0f, 1.0f});
            m = glm::scale(m, sc);
            return m;
        };

        glm::mat4 gizmoMat(1.0f);
        ImGuizmo::OPERATION op = m_weaponGizmoOp;

        if (m_weaponEditSelection == 0) {
            // Weapon Model root
            if (m_weaponPreviewCamMode == 1 || m_weaponPreviewCamMode == 2) {
                const glm::vec3& off = (m_weaponPreviewCamMode == 2) ? vm.adsOffset : w.handling.viewmodelOffset;
                gizmoMat = buildTRS(off, vm.rotationDeg, glm::vec3{vm.scale});
            } else {
                gizmoMat = buildTRS({0, 0, 0}, vm.rotationDeg, glm::vec3{vm.scale});
                if (op == ImGuizmo::TRANSLATE) op = ImGuizmo::ROTATE;
            }
        } else if (m_weaponEditSelection == 1) {
            // Hands Model
            gizmoMat = weaponRoot * buildTRS(vm.handsOffset, vm.handsRotationDeg, glm::vec3{vm.handsScale});
        } else if (m_weaponEditSelection == 2) {
            // Bullet Spawn Point
            op = ImGuizmo::TRANSLATE;
            gizmoMat = weaponRoot * glm::translate(glm::mat4(1.0f), vm.bulletSpawnOffset);
        } else if (m_weaponEditSelection == 3) {
            // Shell Eject Point (Translate moves point; Rotate aims eject direction)
            if (op == ImGuizmo::SCALE) op = ImGuizmo::TRANSLATE;
            const float dLen = glm::length(vm.shellEjectDir);
            const glm::vec3 fwd = (dLen > 1e-4f) ? (vm.shellEjectDir / dLen) : glm::vec3{1.0f, 0.55f, 0.15f};
            const glm::vec3 refUp = (std::abs(fwd.y) > 0.95f) ? glm::vec3{1.0f, 0.0f, 0.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
            const glm::vec3 right = glm::normalize(glm::cross(refUp, fwd));
            const glm::vec3 up = glm::cross(fwd, right);
            glm::mat4 localM(1.0f);
            localM[0] = glm::vec4(right, 0.0f);
            localM[1] = glm::vec4(up, 0.0f);
            localM[2] = glm::vec4(fwd, 0.0f);
            localM[3] = glm::vec4(vm.shellEjectOffset, 1.0f);
            gizmoMat = weaponRoot * localM;
        } else if (m_weaponEditSelection == 4) {
            // ADS Sight Point
            op = ImGuizmo::TRANSLATE;
            gizmoMat = weaponRoot * glm::translate(glm::mat4(1.0f), vm.scopeAimOffset);
        } else if (m_weaponEditSelection >= 5) {
            const size_t si = static_cast<size_t>(m_weaponEditSelection - 5);
            if (si < vm.childSockets.size()) {
                const auto& sock = vm.childSockets[si];
                gizmoMat = weaponRoot * buildTRS(sock.position, sock.rotationDeg, sock.scale);
            }
        }

        if (ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj), op, ImGuizmo::LOCAL, glm::value_ptr(gizmoMat))) {
            if (m_weaponEditSelection == 0) {
                glm::vec3 tr, rt, sc;
                fps::scene::LevelEntity::DecomposeMatrixYXZ(gizmoMat, tr, rt, sc);
                if (m_weaponPreviewCamMode == 1) w.handling.viewmodelOffset = tr;
                else if (m_weaponPreviewCamMode == 2) vm.adsOffset = tr;
                vm.rotationDeg = rt;
                vm.scale = std::max(0.005f, (std::abs(sc.x) + std::abs(sc.y) + std::abs(sc.z)) / 3.0f);
            } else {
                const glm::mat4 localMat = glm::inverse(weaponRoot) * gizmoMat;
                glm::vec3 tr, rt, sc;
                fps::scene::LevelEntity::DecomposeMatrixYXZ(localMat, tr, rt, sc);
                if (m_weaponEditSelection == 1) {
                    vm.handsOffset = tr;
                    vm.handsRotationDeg = rt;
                    vm.handsScale = std::max(0.005f, (std::abs(sc.x) + std::abs(sc.y) + std::abs(sc.z)) / 3.0f);
                } else if (m_weaponEditSelection == 2) {
                    vm.bulletSpawnOffset = tr;
                } else if (m_weaponEditSelection == 3) {
                    vm.shellEjectOffset = tr;
                    const glm::vec3 newDir = glm::vec3(localMat[2]);
                    if (glm::length(newDir) > 1e-4f) {
                        vm.shellEjectDir = glm::normalize(newDir);
                    }
                } else if (m_weaponEditSelection == 4) {
                    vm.scopeAimOffset = tr;
                } else if (m_weaponEditSelection >= 5) {
                    const size_t si = static_cast<size_t>(m_weaponEditSelection - 5);
                    if (si < vm.childSockets.size()) {
                        vm.childSockets[si].position = tr;
                        vm.childSockets[si].rotationDeg = rt;
                        vm.childSockets[si].scale = glm::max(sc, glm::vec3{0.005f});
                    }
                }
            }
        }
        ImGuizmo::SetID(0);
    }

    // Orbit / Pan / Zoom controls on 3D Weapon Preview
    if (previewHovered && m_weaponPreviewCamMode == 0 && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing()) {
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            m_weaponPreviewYaw -= io.MouseDelta.x * 0.010f;
            m_weaponPreviewPitch = std::clamp(m_weaponPreviewPitch + io.MouseDelta.y * 0.010f, -1.48f, 1.48f);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            const float panScale = m_weaponPreviewDist * 0.0018f;
            m_weaponPreviewTarget -= m_weaponPreviewCamera.GetRight() * (io.MouseDelta.x * panScale);
            m_weaponPreviewTarget += m_weaponPreviewCamera.GetUp() * (io.MouseDelta.y * panScale);
        }
        if (std::abs(io.MouseWheel) > 0.001f) {
            m_weaponPreviewDist = std::clamp(m_weaponPreviewDist * std::pow(0.88f, io.MouseWheel), 0.15f, 8.0f);
        }
    }

    ImGui::TextDisabled("Drag: Orbit | Middle: Pan | Wheel: Zoom | Gizmo edits selected child point live");
    ImGui::EndChild();

    ImGui::SameLine();

    // ==================== RIGHT PANE: HIERARCHY, SOCKETS & MULTI-MATERIALS ====================
    ImGui::BeginChild("##wve_right", ImVec2(0.0f, 0.0f), true);
    if (ImGui::BeginTabBar("##wve_tabs")) {
        // TAB 1: Hierarchy & Child Sockets
        if (ImGui::BeginTabItem("Hierarchy & Points")) {
            ImGui::TextDisabled("Click any child below to drag it in the 3D preview:");
            ImGui::BeginChild("##wve_tree", ImVec2(0, 170), true);
            if (ImGui::Selectable("Weapon Root Model", m_weaponEditSelection == 0)) m_weaponEditSelection = 0;
            ImGui::Indent(14.0f);
            if (ImGui::Selectable(vm.handsModelPath.empty() ? "Hands Model (None)" : "Hands Model", m_weaponEditSelection == 1)) {
                m_weaponEditSelection = 1;
            }
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.28f, 1.0f));
            if (ImGui::Selectable("Bullet Spawn Point (Muzzle)", m_weaponEditSelection == 2)) m_weaponEditSelection = 2;
            ImGui::PopStyleColor();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.32f, 0.92f, 1.0f, 1.0f));
            if (ImGui::Selectable("Shell Eject Point", m_weaponEditSelection == 3)) m_weaponEditSelection = 3;
            ImGui::PopStyleColor();
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.42f, 1.0f, 0.48f, 1.0f));
            if (ImGui::Selectable("ADS Sight Point", m_weaponEditSelection == 4)) m_weaponEditSelection = 4;
            ImGui::PopStyleColor();

            for (size_t si = 0; si < vm.childSockets.size(); ++si) {
                char sLbl[128];
                std::snprintf(sLbl, sizeof(sLbl), "%s [Child]##sock%zu", vm.childSockets[si].name.c_str(), si);
                if (ImGui::Selectable(sLbl, m_weaponEditSelection == 5 + static_cast<int>(si))) {
                    m_weaponEditSelection = 5 + static_cast<int>(si);
                }
            }
            ImGui::Unindent(14.0f);
            ImGui::EndChild();

            // Add custom child socket
            ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - 110.0f));
            ImGui::InputText("##new_sock", m_newSocketName, sizeof(m_newSocketName));
            ImGui::SameLine();
            if (ImGui::Button("+ Add Child", ImVec2(-1.0f, 0.0f))) {
                fps::shooting::WeaponChildSocket ns{};
                ns.name = (m_newSocketName[0] != '\0') ? m_newSocketName : "Attachment";
                ns.position = {0.0f, 0.02f, -0.20f};
                vm.childSockets.push_back(std::move(ns));
                m_weaponEditSelection = 4 + static_cast<int>(vm.childSockets.size());
            }

            ImGui::Separator();

            // Selected child inspector
            if (m_weaponEditSelection == 0) {
                ImGui::Text("Weapon Root Transform & View Offsets");
                ImGui::DragFloat3("Hip Offset", glm::value_ptr(w.handling.viewmodelOffset), 0.005f, -2.0f, 2.0f);
                ImGui::DragFloat3("ADS Offset", glm::value_ptr(vm.adsOffset), 0.005f, -2.0f, 2.0f);
                ImGui::SliderFloat("ADS FOV", &w.handling.adsFov, 15.0f, 75.0f);
                ImGui::DragFloat3("Rotation (deg)", glm::value_ptr(vm.rotationDeg), 1.0f, -360.0f, 360.0f);
                ImGui::DragFloat("Scale", &vm.scale, 0.01f, 0.005f, 20.0f);
            } else if (m_weaponEditSelection == 1) {
                ImGui::Text("Hands Model Attachment Transform");
                ImGui::DragFloat3("Hands Offset", glm::value_ptr(vm.handsOffset), 0.005f, -2.0f, 2.0f);
                ImGui::DragFloat3("Hands Rotation (deg)", glm::value_ptr(vm.handsRotationDeg), 1.0f, -360.0f, 360.0f);
                ImGui::DragFloat("Hands Scale", &vm.handsScale, 0.01f, 0.005f, 20.0f);
                ImGui::TextDisabled("Configure Hands model & multi-material slots in the 'Hands & Materials' tab.");
            } else if (m_weaponEditSelection == 2) {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.28f, 1.0f), "Bullet Spawn / Muzzle Point");
                ImGui::DragFloat3("Position##muzzle", glm::value_ptr(vm.bulletSpawnOffset), 0.005f, -3.0f, 3.0f);
                if (ImGui::Button("Reset Muzzle Default")) {
                    vm.bulletSpawnOffset = {0.0f, 0.015f, -0.45f};
                }
                ImGui::TextDisabled("Controls muzzle flash & bullet tracer spawn point in PIE and GameRuntime.");
            } else if (m_weaponEditSelection == 3) {
                ImGui::TextColored(ImVec4(0.32f, 0.92f, 1.0f, 1.0f), "Shell Eject Point");
                ImGui::DragFloat3("Position##shell", glm::value_ptr(vm.shellEjectOffset), 0.005f, -3.0f, 3.0f);
                ImGui::DragFloat3("Eject Direction", glm::value_ptr(vm.shellEjectDir), 0.02f, -2.0f, 2.0f);
                if (ImGui::Button("Normalize Dir")) {
                    const float len = glm::length(vm.shellEjectDir);
                    if (len > 1e-4f) vm.shellEjectDir /= len;
                }
                ImGui::SameLine();
                if (ImGui::Button("Reset Shell Default")) {
                    vm.shellEjectOffset = {0.04f, 0.02f, -0.05f};
                    vm.shellEjectDir = {1.0f, 0.55f, 0.15f};
                }
                ImGui::TextDisabled("Tip: Switch Gizmo to 'Rot' to visually aim the shell ejection direction.");
            } else if (m_weaponEditSelection == 4) {
                ImGui::TextColored(ImVec4(0.42f, 1.0f, 0.48f, 1.0f), "ADS Sight Reference Point");
                ImGui::DragFloat3("Sight Position", glm::value_ptr(vm.scopeAimOffset), 0.005f, -3.0f, 3.0f);
                if (ImGui::Button("Align ADS Offset to Sight Point", ImVec2(-1.0f, 26.0f))) {
                    vm.adsOffset.x = -vm.scopeAimOffset.x;
                    vm.adsOffset.y = -vm.scopeAimOffset.y;
                    m_weaponPreviewCamMode = 2;
                    SetStatus("Aligned ADS Offset to Sight Point.");
                }
                ImGui::TextDisabled("Place this marker on your iron sight or optic reticle, then click Align.");
            } else if (m_weaponEditSelection >= 5) {
                const size_t si = static_cast<size_t>(m_weaponEditSelection - 5);
                if (si < vm.childSockets.size()) {
                    auto& sock = vm.childSockets[si];
                    char nameBuf[64] = {};
                    std::strncpy(nameBuf, sock.name.c_str(), sizeof(nameBuf) - 1);
                    if (ImGui::InputText("Socket Name", nameBuf, sizeof(nameBuf))) sock.name = nameBuf;
                    ImGui::Checkbox("Visible##sock", &sock.visible);
                    ImGui::DragFloat3("Position##sock", glm::value_ptr(sock.position), 0.005f, -3.0f, 3.0f);
                    ImGui::DragFloat3("Rotation##sock", glm::value_ptr(sock.rotationDeg), 1.0f, -360.0f, 360.0f);
                    ImGui::DragFloat3("Scale##sock", glm::value_ptr(sock.scale), 0.01f, 0.005f, 20.0f);

                    const char* mPrev = sock.modelPath.empty() ? "<Point Only (No Mesh)>" : sock.modelPath.c_str();
                    if (ImGui::BeginCombo("Child Mesh", mPrev)) {
                        if (ImGui::Selectable("<Point Only (No Mesh)>", sock.modelPath.empty())) sock.modelPath.clear();
                        for (const auto& mp : m_discoveredModels) {
                            if (ImGui::Selectable(mp.c_str(), mp == sock.modelPath)) {
                                sock.modelPath = mp;
                                m_models.GetOrLoad(sock.modelPath, "");
                            }
                        }
                        ImGui::EndCombo();
                    }

                    const char* matPrev = sock.materialPath.empty() ? "<Model Default>" : sock.materialPath.c_str();
                    if (ImGui::BeginCombo("Child Material", matPrev)) {
                        if (ImGui::Selectable("<Model Default>", sock.materialPath.empty())) sock.materialPath.clear();
                        for (const auto& item : m_browserAssets) {
                            if (item.category != "Materials") continue;
                            if (ImGui::Selectable(item.relPath.c_str(), item.relPath == sock.materialPath)) {
                                sock.materialPath = item.relPath;
                                m_materials.GetOrLoad(sock.materialPath);
                            }
                        }
                        ImGui::EndCombo();
                    }

                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.18f, 0.18f, 1.0f));
                    if (ImGui::Button("Delete Child Socket", ImVec2(-1.0f, 24.0f))) {
                        vm.childSockets.erase(vm.childSockets.begin() + static_cast<ptrdiff_t>(si));
                        m_weaponEditSelection = 0;
                    }
                    ImGui::PopStyleColor();
                }
            }
            ImGui::EndTabItem();
        }

        // TAB 2: Weapon Multi-Materials & Textures
        if (ImGui::BeginTabItem("Weapon Materials")) {
            const char* mPrev = vm.modelPath.empty() ? "<Procedural Graybox>" : vm.modelPath.c_str();
            if (ImGui::BeginCombo("Weapon Model##wve", mPrev)) {
                if (ImGui::Selectable("<Procedural Graybox>", vm.modelPath.empty())) {
                    vm.modelPath.clear();
                    vm.materialSlotOverrides.clear();
                }
                for (const auto& mp : m_discoveredModels) {
                    if (ImGui::Selectable(mp.c_str(), mp == vm.modelPath)) {
                        if (vm.modelPath != mp) vm.materialSlotOverrides.clear();
                        vm.modelPath = mp;
                        m_models.GetOrLoad(vm.modelPath, vm.textureDir);
                    }
                }
                ImGui::EndCombo();
            }
            if (!m_discoveredTextureDirs.empty() && !vm.modelPath.empty()) {
                const char* tdPrev = vm.textureDir.empty() ? "<Auto>" : vm.textureDir.c_str();
                if (ImGui::BeginCombo("Textures Folder##wve_w", tdPrev)) {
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
            if (!vm.modelPath.empty()) {
                const char* wholePrev = vm.materialPath.empty() ? "<None (Use Per-Slot)>" : vm.materialPath.c_str();
                if (ImGui::BeginCombo("Fallback Whole Material##wve_w", wholePrev)) {
                    if (ImGui::Selectable("<None (Use Per-Slot)>", vm.materialPath.empty())) vm.materialPath.clear();
                    for (const auto& item : m_browserAssets) {
                        if (item.category != "Materials") continue;
                        if (ImGui::Selectable(item.relPath.c_str(), item.relPath == vm.materialPath)) {
                            vm.materialPath = item.relPath;
                            m_materials.GetOrLoad(vm.materialPath);
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            ImGui::Separator();
            drawMultiMaterialSlotEditor(
                "weapon_mats", vm.modelPath, vm.textureDir, vm.materialSlotOverrides,
                [&](int idx) { return vm.IsMaterialSlotDeleted(idx); },
                [&](int idx, bool del) { vm.SetMaterialSlotDeleted(idx, del); });
            ImGui::EndTabItem();
        }

        // TAB 3: Hands Model & Multi-Materials
        if (ImGui::BeginTabItem("Hands & Materials")) {
            const char* hPrev = vm.handsModelPath.empty() ? "<None / Included in Weapon Model>" : vm.handsModelPath.c_str();
            if (ImGui::BeginCombo("Hands Model##wve", hPrev)) {
                if (ImGui::Selectable("<None / Included in Weapon Model>", vm.handsModelPath.empty())) {
                    vm.handsModelPath.clear();
                    vm.handsMaterialSlotOverrides.clear();
                }
                for (const auto& mp : m_discoveredModels) {
                    if (ImGui::Selectable(mp.c_str(), mp == vm.handsModelPath)) {
                        if (vm.handsModelPath != mp) vm.handsMaterialSlotOverrides.clear();
                        vm.handsModelPath = mp;
                        m_models.GetOrLoad(vm.handsModelPath, vm.handsTextureDir);
                    }
                }
                ImGui::EndCombo();
            }
            if (!vm.handsModelPath.empty()) {
                if (!m_discoveredTextureDirs.empty()) {
                    const char* tdPrev = vm.handsTextureDir.empty() ? "<Auto>" : vm.handsTextureDir.c_str();
                    if (ImGui::BeginCombo("Hands Textures Folder##wve_h", tdPrev)) {
                        if (ImGui::Selectable("<Auto>", vm.handsTextureDir.empty())) {
                            vm.handsTextureDir.clear();
                            m_models.Invalidate(vm.handsModelPath, vm.handsTextureDir);
                        }
                        for (const auto& td : m_discoveredTextureDirs) {
                            if (ImGui::Selectable(td.c_str(), td == vm.handsTextureDir)) {
                                vm.handsTextureDir = td;
                                m_models.Invalidate(vm.handsModelPath, vm.handsTextureDir);
                                m_models.GetOrLoad(vm.handsModelPath, vm.handsTextureDir);
                            }
                        }
                        ImGui::EndCombo();
                    }
                }
                const char* hWholePrev = vm.handsMaterialPath.empty() ? "<None (Use Per-Slot)>" : vm.handsMaterialPath.c_str();
                if (ImGui::BeginCombo("Fallback Whole Hands Material##wve_h", hWholePrev)) {
                    if (ImGui::Selectable("<None (Use Per-Slot)>", vm.handsMaterialPath.empty())) vm.handsMaterialPath.clear();
                    for (const auto& item : m_browserAssets) {
                        if (item.category != "Materials") continue;
                        if (ImGui::Selectable(item.relPath.c_str(), item.relPath == vm.handsMaterialPath)) {
                            vm.handsMaterialPath = item.relPath;
                            m_materials.GetOrLoad(vm.handsMaterialPath);
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::DragFloat3("Hands Offset##hm", glm::value_ptr(vm.handsOffset), 0.005f, -2.0f, 2.0f);
                ImGui::DragFloat3("Hands Rotation##hm", glm::value_ptr(vm.handsRotationDeg), 1.0f, -360.0f, 360.0f);
                ImGui::DragFloat("Hands Scale##hm", &vm.handsScale, 0.01f, 0.005f, 20.0f);
            }
            ImGui::Separator();
            drawMultiMaterialSlotEditor(
                "hands_mats", vm.handsModelPath, vm.handsTextureDir, vm.handsMaterialSlotOverrides,
                [&](int idx) { return vm.IsHandsMaterialSlotDeleted(idx); },
                [&](int idx, bool del) { vm.SetHandsMaterialSlotDeleted(idx, del); });
            ImGui::EndTabItem();
        }

        // TAB 4: Animations Preview & Clip Mapping
        if (ImGui::BeginTabItem("Animations")) {
            const fps::renderer::Model* wMdl = !vm.modelPath.empty()
                ? m_models.GetOrLoad(vm.modelPath, vm.textureDir) : nullptr;
            const fps::renderer::Model* hMdl = !vm.handsModelPath.empty()
                ? m_models.GetOrLoad(vm.handsModelPath, vm.handsTextureDir) : nullptr;

            const bool hasWeaponClips = (wMdl && wMdl->HasSkinning() && !wMdl->GetSkeleton().clips.empty());
            const bool hasHandsClips = (hMdl && hMdl->HasSkinning() && !hMdl->GetSkeleton().clips.empty());

            if (!hasWeaponClips && !hasHandsClips) {
                ImGui::TextDisabled("No skeletal animation clips found on the assigned Weapon or Hands model.");
                ImGui::TextDisabled("Assign a rigged .fbx / .gltf / .glb model to preview and map animations here.");
            } else {
                // Playback Transport Bar
                if (ImGui::Button(m_weaponAnimPlaying ? "Pause" : "Play", ImVec2(64.0f, 0.0f))) {
                    m_weaponAnimPlaying = !m_weaponAnimPlaying;
                }
                ImGui::SameLine();
                if (ImGui::Button("Restart")) {
                    m_weaponPreviewAnimator.SetTime(0.0f);
                    m_weaponPreviewHandsAnimator.SetTime(0.0f);
                    m_weaponAnimPlaying = true;
                }
                ImGui::SameLine();
                ImGui::Checkbox("Loop", &m_weaponAnimLoop);
                ImGui::SliderFloat("Preview Speed", &m_weaponAnimPreviewSpeed, 0.1f, 2.5f);
                ImGui::SliderFloat("Weapon Anim Speed", &vm.animSpeed, 0.1f, 3.0f);

                if (hasWeaponClips) {
                    const auto& clips = wMdl->GetSkeleton().clips;
                    m_weaponAnimClipIndex = std::clamp(m_weaponAnimClipIndex, 0, static_cast<int>(clips.size()) - 1);

                    ImGui::Separator();
                    ImGui::Text("Quick Preview Mapped Actions");
                    auto previewActionBtn = [&](const char* label, int clipIdx, glm::vec2 range, bool loop) {
                        const bool valid = (clipIdx >= 0 && clipIdx < static_cast<int>(clips.size()));
                        if (!valid) ImGui::BeginDisabled();
                        if (ImGui::Button(label)) {
                            m_weaponAnimClipIndex = clipIdx;
                            m_weaponAnimPlaying = true;
                            m_weaponPreviewAnimator.PlayRange(clipIdx, range.x, range.y, loop);
                        }
                        if (!valid) ImGui::EndDisabled();
                    };
                    previewActionBtn("Idle", vm.idleClipIndex, vm.idleRange, true);
                    ImGui::SameLine();
                    previewActionBtn("Fire", vm.fireClipIndex, vm.fireRange, m_weaponAnimLoop);
                    ImGui::SameLine();
                    previewActionBtn("Reload", vm.reloadClipIndex, vm.reloadRange, m_weaponAnimLoop);
                    ImGui::SameLine();
                    previewActionBtn("Charge", vm.chargeClipIndex, vm.chargeRange, m_weaponAnimLoop);
                    ImGui::SameLine();
                    previewActionBtn("Equip", vm.equipClipIndex, vm.equipRange, m_weaponAnimLoop);

                    // Interactive Timeline Scrubber
                    const float clipDur = std::max(clips[m_weaponAnimClipIndex].duration, 0.001f);
                    float curT = (m_weaponPreviewAnimator.GetCurrentTime)();
                    char timeFmt[64];
                    std::snprintf(timeFmt, sizeof(timeFmt), "%.2fs / %.2fs", curT, clipDur);
                    if (ImGui::SliderFloat("Timeline##w_anim", &curT, 0.0f, clipDur, timeFmt)) {
                        m_weaponAnimPlaying = false;
                        m_weaponPreviewAnimator.SetPlaying(false);
                        m_weaponPreviewAnimator.SetTime(curT);
                    }

                    // All Clips Selector
                    const char* curClipName = clips[m_weaponAnimClipIndex].name.c_str();
                    if (ImGui::BeginCombo("Preview Clip##w_anim", curClipName)) {
                        for (int ci = 0; ci < static_cast<int>(clips.size()); ++ci) {
                            char cBuf[128];
                            std::snprintf(cBuf, sizeof(cBuf), "[%d] %s (%.2fs)", ci, clips[ci].name.c_str(), clips[ci].duration);
                            if (ImGui::Selectable(cBuf, ci == m_weaponAnimClipIndex)) {
                                m_weaponAnimClipIndex = ci;
                                m_weaponAnimPlaying = true;
                                m_weaponPreviewAnimator.Play(ci, m_weaponAnimLoop);
                            }
                        }
                        ImGui::EndCombo();
                    }

                    // Action Clip Mapping + Sub-Range Controls
                    ImGui::Separator();
                    ImGui::Text("Weapon State Clip Mapping");
                    auto clipMapRow = [&](const char* label, int& clipIdx, glm::vec2& range) {
                        ImGui::PushID(label);
                        const char* cName = (clipIdx >= 0 && clipIdx < static_cast<int>(clips.size()))
                            ? clips[clipIdx].name.c_str() : "<None / Procedural>";
                        if (ImGui::BeginCombo(label, cName)) {
                            if (ImGui::Selectable("<None / Procedural>", clipIdx < 0)) clipIdx = -1;
                            for (int ci = 0; ci < static_cast<int>(clips.size()); ++ci) {
                                char cBuf[128];
                                std::snprintf(cBuf, sizeof(cBuf), "[%d] %s (%.2fs)", ci, clips[ci].name.c_str(), clips[ci].duration);
                                if (ImGui::Selectable(cBuf, clipIdx == ci)) {
                                    clipIdx = ci;
                                    m_weaponAnimClipIndex = ci;
                                    m_weaponAnimPlaying = true;
                                    m_weaponPreviewAnimator.PlayRange(ci, range.x, range.y, m_weaponAnimLoop);
                                }
                            }
                            ImGui::EndCombo();
                        }
                        if (clipIdx >= 0 && clipIdx < static_cast<int>(clips.size())) {
                            ImGui::DragFloat2("Sub-Range (s)", glm::value_ptr(range), 0.01f, 0.0f, clips[clipIdx].duration);
                        }
                        ImGui::PopID();
                    };
                    clipMapRow("Idle Clip", vm.idleClipIndex, vm.idleRange);
                    clipMapRow("Fire Clip", vm.fireClipIndex, vm.fireRange);
                    clipMapRow("Reload Clip (Simple)", vm.reloadClipIndex, vm.reloadRange);
                    clipMapRow("Charge Clip (Empty)", vm.chargeClipIndex, vm.chargeRange);
                    clipMapRow("Equip Clip", vm.equipClipIndex, vm.equipRange);
                }

                if (hasHandsClips) {
                    const auto& hClips = hMdl->GetSkeleton().clips;
                    m_weaponAnimHandsClipIndex = std::clamp(m_weaponAnimHandsClipIndex, 0, static_cast<int>(hClips.size()) - 1);
                    ImGui::Separator();
                    ImGui::Text("Separate Hands Clip Preview");
                    if (ImGui::BeginCombo("Hands Clip##h_anim", hClips[m_weaponAnimHandsClipIndex].name.c_str())) {
                        for (int ci = 0; ci < static_cast<int>(hClips.size()); ++ci) {
                            char cBuf[128];
                            std::snprintf(cBuf, sizeof(cBuf), "[%d] %s (%.2fs)", ci, hClips[ci].name.c_str(), hClips[ci].duration);
                            if (ImGui::Selectable(cBuf, ci == m_weaponAnimHandsClipIndex)) {
                                m_weaponAnimHandsClipIndex = ci;
                                m_weaponAnimPlaying = true;
                                m_weaponPreviewHandsAnimator.Play(ci, m_weaponAnimLoop);
                            }
                        }
                        ImGui::EndCombo();
                    }
                }
            }
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }
    ImGui::EndChild();

    // Live-sync edits into active PIE weapon immediately
    if (m_inPie) {
        if (auto* liveCfg = m_pieWeapons.GetMutableWeaponConfig(m_selectedWeaponIndex)) {
            *liveCfg = w;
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
    if (ImGui::Button("Scene Static -> Mobile Diffuse", ImVec2(-1.0f, 24.0f))) {
        std::vector<std::string> staticMatPaths;
        for (const auto& e : m_level.entities) {
            if (e.type != fps::scene::EntityType::StaticMesh) continue;
            if (!e.materialPath.empty()) staticMatPaths.push_back(e.materialPath);
            for (const auto& mp : e.materialSlotOverrides) {
                if (!mp.empty() && mp != "__DELETED__") staticMatPaths.push_back(mp);
            }
        }
        std::sort(staticMatPaths.begin(), staticMatPaths.end());
        staticMatPaths.erase(std::unique(staticMatPaths.begin(), staticMatPaths.end()), staticMatPaths.end());
        int converted = 0;
        for (const auto& mp : staticMatPaths) {
            if (auto* gm = m_materials.GetOrLoadMutable(mp)) {
                if (gm->asset.shadingModel != fps::renderer::ShadingModel::MobileDiffuse) {
                    gm->asset.shadingModel = fps::renderer::ShadingModel::MobileDiffuse;
                    gm->ReloadTextures(m_assetsRoot);
                    const std::string savePath = (mp.find("Assets/") == 0)
                        ? (m_assetsRoot + mp.substr(6)) : mp;
                    fps::renderer::SaveMaterialJson(savePath, gm->asset);
                    ++converted;
                }
            }
        }
        SetStatus("Converted " + std::to_string(converted) + " scene static material(s) to Mobile Diffuse.");
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Switch all materials used by StaticMesh entities in this scene to Mobile Diffuse (Lightmap Only) and save JSON.\nViewmodel/weapon materials are not affected.");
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
    const char* shadingModes[] = {
        "PBR-Lite (Normal + Spec + IBL)",
        "Mobile Diffuse (Lightmap Only)",
        "Foliage / Tree Leaves (Cutout + Sway)"
    };
    int shadeIdx = static_cast<int>(ma.shadingModel);
    if (shadeIdx < 0 || shadeIdx > 2) shadeIdx = 0;
    if (ImGui::Combo("Shading Model", &shadeIdx, shadingModes, 3)) {
        ma.shadingModel = static_cast<fps::renderer::ShadingModel>(shadeIdx);
        if (ma.shadingModel == fps::renderer::ShadingModel::Foliage &&
            ma.alphaMode == fps::renderer::AlphaMode::Opaque) {
            ma.alphaMode = fps::renderer::AlphaMode::Cutout;
        }
        gpuMat->ReloadTextures(m_assetsRoot);
    }
    const bool isMobileDiff = (ma.shadingModel == fps::renderer::ShadingModel::MobileDiffuse);
    const bool isFoliage = (ma.shadingModel == fps::renderer::ShadingModel::Foliage);
    if (isMobileDiff) {
        ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f),
                           "Fast Path: Albedo + Lightmap only (No Normal/Spec/IBL, Early-Z)");
    } else if (isFoliage) {
        ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.55f, 1.0f),
                           "Tree Leaves: Double-sided Cutout + Wind Sway + Canopy Normals + Backlit SSS");
        ImGui::Checkbox("Unlit Foliage (Skip Lighting & Shadows)", &ma.foliageUnlit);
        ImGui::Checkbox("UV Bottom-to-Top Gradient", &ma.foliageUvGradient);
        if (ma.foliageUvGradient) {
            ImGui::SliderFloat("Bottom Darkness", &ma.foliageUvDarkness, 0.0f, 1.0f, "%.2f");
            ImGui::Checkbox("Invert UV Gradient (V=0 Bottom)", &ma.foliageUvGradientInvert);
        }
    }

    ImGui::ColorEdit4("Base Color", glm::value_ptr(ma.baseColor));
    if (!isMobileDiff && !isFoliage) {
        ImGui::SliderFloat("Metallic", &ma.metallic, 0.0f, 1.0f);
        ImGui::SliderFloat("Roughness", &ma.roughness, 0.08f, 1.0f);
    }
    ImGui::DragFloat2("UV Tiling", glm::value_ptr(ma.uvTiling), 0.05f, 0.1f, 32.0f);
    ImGui::ColorEdit3("Emissive Color", glm::value_ptr(ma.emissiveColor));

    const char* alphaModes[] = {"Opaque", "Cutout (Alpha Test)", "Blend (Transparent)"};
    int alphaIdx = static_cast<int>(ma.alphaMode);
    if (ImGui::Combo("Alpha Mode", &alphaIdx, alphaModes, 3)) {
        ma.alphaMode = static_cast<fps::renderer::AlphaMode>(alphaIdx);
    }
    const char* surfaceNames[] = {"Generic", "Concrete", "Metal", "Wood", "Flesh"};
    int surfIdx = static_cast<int>(ma.surfaceType);
    if (surfIdx < 0 || surfIdx > 4) surfIdx = 0;
    if (ImGui::Combo("Surface Type (Decals/VFX)", &surfIdx, surfaceNames, 5)) {
        ma.surfaceType = static_cast<uint8_t>(surfIdx);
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
    if (!isMobileDiff) {
        drawTexSlot("Normal Map", ma.normalPath, gpuMat->normalTex, gpuMat->hasNormal);
        drawTexSlot("ORM Map",    ma.ormPath,    gpuMat->ormTex,    gpuMat->hasOrm);
        drawTexSlot("Emissive",   ma.emissivePath, gpuMat->emissiveTex, gpuMat->hasEmissive);
    }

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

    const char* targetNames[] = {"In-Game HUD (hud.ui.json)", "Main Menu (main_menu.ui.json)"};
    ImGui::SetNextItemWidth(250.0f);
    if (ImGui::Combo("Editing UI", &m_uiEditTarget, targetNames, 2)) {
        auto& switched = (m_uiEditTarget == 1) ? m_mainMenuLayout : m_level.hudLayout;
        m_selectedUiId = switched.elements.empty() ? 0 : switched.elements[0].id;
    }
    ImGui::SameLine();
    auto& layout = (m_uiEditTarget == 1) ? m_mainMenuLayout : m_level.hudLayout;
    const char* activeUiPath = (m_uiEditTarget == 1) ? m_mainMenuJsonPath : m_uiJsonPath;
    if (ImGui::Button("Save UI JSON")) {
        if (fps::ui::SaveUILayoutJson(activeUiPath, layout)) SetStatus(std::string("Saved UI Layout: ") + activeUiPath);
    }
    ImGui::SameLine();
    if (ImGui::Button(m_uiEditTarget == 1 ? "Reset Default Main Menu" : "Reset Default HUD")) {
        layout = (m_uiEditTarget == 1) ? fps::ui::CreateDefaultMainMenuLayout() : fps::ui::CreateDefaultHudLayout();
        m_selectedUiId = layout.elements.empty() ? 0 : layout.elements[0].id;
    }
    if (m_uiEditTarget == 0) {
        ImGui::SameLine();
        if (ImGui::Button("+ Add Missing HUD Widgets")) {
            const int added = fps::ui::EnsureDefaultHudWidgets(layout);
            SetStatus(added > 0 ? ("Added " + std::to_string(added) + " missing HUD widget(s).") : "All HUD widgets are already present.");
        }
    }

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

    // Quick Widget Selector (allows selecting hidden, mobile-only, or overlapping HUD widgets)
    {
        const char* selPreview = selectedElem ? selectedElem->name.c_str() : "<Select Widget>";
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::BeginCombo("Select Widget", selPreview)) {
            for (auto& we : layout.elements) {
                char itemBuf[160];
                std::snprintf(itemBuf, sizeof(itemBuf), "%s [%s]%s%s##w%u",
                              we.name.c_str(),
                              fps::ui::GetUIBindingName(we.binding),
                              we.visible ? "" : " (Hidden)",
                              we.mobileOnly ? " (Mobile)" : "",
                              we.id);
                if (ImGui::Selectable(itemBuf, we.id == m_selectedUiId)) {
                    m_selectedUiId = we.id;
                    selectedElem = &we;
                }
            }
            ImGui::EndCombo();
        }
    }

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
            "TouchJump", "TouchSwitch", "TouchAutoFire", "TouchJoystick",
            "MenuPlay", "MenuQuit", "TouchInteract",
            "HudShieldBar", "HudGrenadeBadge", "HudMissionObjective", "HudRadar",
            "HudCompass", "HudInteractPrompt", "HudGameModeBanner", "HudAlertBanner",
            "HudRadioComms", "HudKillFeed", "TouchCrouch", "MenuMultiplayer"
        };
        int bIdx = static_cast<int>(selectedElem->binding);
        if (ImGui::Combo("Data Binding", &bIdx, bindings, static_cast<int>(std::size(bindings)))) {
            selectedElem->binding = static_cast<fps::ui::UIBinding>(bIdx);
        }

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

    bool navChanged = false;
    auto trackNavEdit = [&](const char* label) {
        if (ImGui::IsItemActivated()) {
            BeginNavUndo(label);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            CommitPendingUndo();
        } else if (ImGui::IsItemDeactivated()) {
            CancelPendingUndo();
        }
    };

    if (ImGui::DragFloat("Cell Size", &m_navSettings.cellSize, 0.01f, 0.10f, 1.0f)) navChanged = true;
    trackNavEdit("Edit NavMesh Cell Size");
    if (ImGui::DragFloat("Cell Height", &m_navSettings.cellHeight, 0.01f, 0.05f, 0.5f)) navChanged = true;
    trackNavEdit("Edit NavMesh Cell Height");
    if (ImGui::DragFloat("Agent Radius", &m_navSettings.agentRadius, 0.02f, 0.15f, 1.5f)) navChanged = true;
    trackNavEdit("Edit NavMesh Agent Radius");
    if (ImGui::DragFloat("Agent Height", &m_navSettings.agentHeight, 0.05f, 0.5f, 3.0f)) navChanged = true;
    trackNavEdit("Edit NavMesh Agent Height");
    if (ImGui::DragFloat("Max Step Climb", &m_navSettings.agentMaxClimb, 0.02f, 0.1f, 1.0f)) navChanged = true;
    trackNavEdit("Edit NavMesh Max Climb");
    if (ImGui::SliderFloat("Max Slope (deg)", &m_navSettings.agentMaxSlopeDeg, 15.0f, 65.0f)) navChanged = true;
    trackNavEdit("Edit NavMesh Max Slope");
    {
        const char* srcLabels[] = {"Visual + Colliders (Auto)", "Colliders Only (Physics)"};
        int srcIdx = static_cast<int>(m_navSettings.geometrySource);
        const auto preSrc = CaptureNavSettingsUndo("Change NavMesh Geometry Source");
        if (ImGui::Combo("Geometry Source", &srcIdx, srcLabels, 2)) {
            PushUndoEntry(preSrc);
            m_navSettings.geometrySource = static_cast<fps::nav::NavGeometrySource>(srcIdx);
            navChanged = true;
        }
    }

    ImGui::Checkbox("Show NavMesh Overlay", &m_showNavOverlay);
    ImGui::SameLine();
    ImGui::Checkbox("X-Ray (Through Walls)", &m_navOverlayXRay);

    ImGui::Separator();
    ImGui::Text("NavMesh Bake Area (Volume Definition):");
    {
        const auto preBounds = CaptureNavSettingsUndo("Toggle NavMesh Bake Bounds");
        if (ImGui::Checkbox("Restrict to Bake Area Bounds", &m_navSettings.useBounds)) {
            PushUndoEntry(preBounds);
            navChanged = true;
        }
    }
    if (m_navSettings.useBounds) {
        if (ImGui::DragFloat3("Area Center", glm::value_ptr(m_navSettings.boundsCenter), 0.25f, -500.0f, 500.0f, "%.1f")) navChanged = true;
        trackNavEdit("Edit NavMesh Area Center");
        if (ImGui::DragFloat3("Area Size",   glm::value_ptr(m_navSettings.boundsSize),   0.50f, 2.0f, 400.0f, "%.1f")) navChanged = true;
        trackNavEdit("Edit NavMesh Area Size");
        if (ImGui::SmallButton("Center on Camera")) {
            PushUndoEntry(CaptureNavSettingsUndo("Center NavMesh Bounds"));
            m_navSettings.boundsCenter = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * 8.0f;
            navChanged = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Fit Spawns & Cover")) {
            glm::vec3 mn{1e9f}, mx{-1e9f};
            int count = 0;
            for (const auto& e : m_level.entities) {
                if (!m_level.IsEntityEffectivelyEnabled(e)) continue;
                if (e.type == fps::scene::EntityType::PlayerSpawn ||
                    e.type == fps::scene::EntityType::EnemySpawn ||
                    e.type == fps::scene::EntityType::CoverNode) {
                    const glm::vec3 p = glm::vec3(m_level.ComputeEntityWorldMatrix(e)[3]);
                    mn = glm::min(mn, p);
                    mx = glm::max(mx, p);
                    ++count;
                }
            }
            if (count > 0) {
                PushUndoEntry(CaptureNavSettingsUndo("Fit NavMesh Bounds"));
                m_navSettings.boundsCenter = (mn + mx) * 0.5f;
                m_navSettings.boundsSize = glm::max((mx - mn) + glm::vec3{16.0f, 10.0f, 16.0f}, glm::vec3{20.0f, 10.0f, 20.0f});
                navChanged = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Fit Selected")) {
            if (const auto* sel = m_level.FindEntityById(m_selectedEntityId)) {
                PushUndoEntry(CaptureNavSettingsUndo("Fit NavMesh to Selected"));
                m_navSettings.boundsCenter = glm::vec3(m_level.ComputeEntityWorldMatrix(*sel)[3]);
                navChanged = true;
            }
        }
        ImGui::TextDisabled("Cyan wireframe box in Viewport shows the exact bake area.");
    }

    if (navChanged) {
        m_level.navBakeSettings = m_navSettings;
    }

    ImGui::Separator();
    if (ImGui::Button("Save NavMesh Settings", ImVec2(-1.0f, 26.0f))) {
        m_level.navBakeSettings = m_navSettings;
        SaveActiveScene();
        SaveEditorState();
        SetStatus("Saved NavMesh settings to scene.");
    }
    if (ImGui::Button("Bake NavMesh", ImVec2(-1.0f, 32.0f))) {
        m_level.navBakeSettings = m_navSettings;
        if (m_navMesh.BuildFromLevel(m_level, m_navSettings, &m_models)) {
            m_level.packedNavMesh = m_navMesh.GetSerializedData();
            m_showNavOverlay = true;
            SaveActiveScene();
            SaveEditorState();
            SetStatus("NavMesh baked & saved (" + std::to_string(m_navMesh.GetPolyCount()) + " polys).");
        } else {
            SetStatus("NavMesh bake failed! Check Bake Area bounds & StaticMesh colliders.");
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

void EditorApp::ApplyLevelEnvironment() {
    const auto& env = m_level.environment;
    fps::renderer::EnvironmentConfig cfg{};
    cfg.usePanorama = (env.skyMode == fps::scene::SkyMode::Panorama);
    cfg.panoramaPath = env.skyboxPath.empty() ? "" : m_models.ResolvePath(env.skyboxPath, false);
    cfg.skyZenithColor = env.skyZenithColor;
    cfg.skyHorizonColor = env.skyHorizonColor;
    cfg.groundColor = env.groundColor;
    cfg.sunDirection = env.sunDirection;
    cfg.sunColor = env.sunColor;
    cfg.sunIntensity = env.sunIntensity;
    cfg.ambientIntensity = env.ambientIntensity;
    cfg.reflectionIntensity = env.reflectionIntensity;
    cfg.skyExposure = env.skyExposure;
    cfg.skyRotationDeg = env.skyRotationDeg;
    cfg.fogEnabled = env.fogEnabled;
    cfg.fogColor = env.fogColor;
    cfg.fogStart = env.fogStart;
    cfg.fogEnd = env.fogEnd;
    cfg.tonemapEnabled = env.tonemapEnabled;
    cfg.tonemapExposure = env.tonemapExposure;
    cfg.colorSaturation = env.colorSaturation;
    cfg.colorTemperature = env.colorTemperature;
    cfg.shadowNearDistance = env.shadowNearDistance;
    cfg.shadowFarDistance = env.shadowFarDistance;
    cfg.shadowNearResolution = env.shadowNearResolution;
    cfg.shadowFarResolution = env.shadowFarResolution;
    m_renderer.SetEnvironment(cfg);
    m_shadowsEnabled = env.realtimeShadows;
    m_renderer.SetShadowsEnabled(env.realtimeShadows);
    m_sunDirection = env.sunDirection;
    m_sunColor = env.sunColor;
}

void EditorApp::DrawEnvironmentPanel() {
    if (!ImGui::Begin("Environment & Skybox", &m_showEnvironment)) {
        ImGui::End();
        return;
    }

    auto& env = m_level.environment;

    auto trackEnvEdit = [&](const char* label) {
        if (ImGui::IsItemActivated()) {
            BeginEnvUndo(label);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            CommitPendingUndo();
        } else if (ImGui::IsItemDeactivated()) {
            CancelPendingUndo();
        }
    };

    auto sliderFloatWithInput = [&](const char* label, float* value, float minV, float maxV, const char* fmt = "%.2f", bool trackUndo = true) {
        bool changed = false;
        ImGui::PushID(label);
        const float avail = ImGui::GetContentRegionAvail().x;
        const float inputW = 72.0f;
        const float sliderW = std::max(80.0f, std::min(avail * 0.45f, 220.0f));
        ImGui::SetNextItemWidth(sliderW);
        if (ImGui::SliderFloat("##slider", value, minV, maxV, fmt)) {
            changed = true;
        }
        if (trackUndo) trackEnvEdit(label);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(inputW);
        if (ImGui::InputFloat("##input", value, 0.0f, 0.0f, fmt)) {
            *value = std::clamp(*value, minV, maxV);
            changed = true;
        }
        if (trackUndo) trackEnvEdit(label);
        ImGui::SameLine();
        ImGui::TextUnformatted(label);
        ImGui::PopID();
        return changed;
    };

    auto sliderIntWithInput = [&](const char* label, int* value, int minV, int maxV) {
        bool changed = false;
        ImGui::PushID(label);
        const float avail = ImGui::GetContentRegionAvail().x;
        const float inputW = 72.0f;
        const float sliderW = std::max(80.0f, std::min(avail * 0.45f, 220.0f));
        ImGui::SetNextItemWidth(sliderW);
        if (ImGui::SliderInt("##slider", value, minV, maxV)) {
            changed = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(inputW);
        if (ImGui::InputInt("##input", value, 0, 0)) {
            *value = std::clamp(*value, minV, maxV);
            changed = true;
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(label);
        ImGui::PopID();
        return changed;
    };

    ImGui::Text("Atmosphere Presets");
    if (ImGui::SmallButton("Clear Day")) {
        PushUndoEntry(CaptureEnvironmentUndo("Environment Preset: Clear Day"));
        env.skyMode = fps::scene::SkyMode::Procedural;
        env.skyZenithColor = {0.16f, 0.34f, 0.68f};
        env.skyHorizonColor = {0.58f, 0.72f, 0.88f};
        env.groundColor = {0.18f, 0.19f, 0.21f};
        env.sunDirection = glm::normalize(glm::vec3{-0.45f, -0.85f, -0.35f});
        env.sunColor = {1.0f, 0.97f, 0.92f};
        env.sunIntensity = 1.0f;
        env.ambientIntensity = 1.0f;
        env.reflectionIntensity = 0.85f;
        env.skyExposure = 1.0f;
        env.fogColor = env.skyHorizonColor;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Golden Sunset")) {
        PushUndoEntry(CaptureEnvironmentUndo("Environment Preset: Golden Sunset"));
        env.skyMode = fps::scene::SkyMode::Procedural;
        env.skyZenithColor = {0.14f, 0.18f, 0.38f};
        env.skyHorizonColor = {0.92f, 0.48f, 0.24f};
        env.groundColor = {0.16f, 0.12f, 0.11f};
        env.sunDirection = glm::normalize(glm::vec3{-0.85f, -0.22f, -0.48f});
        env.sunColor = {1.0f, 0.68f, 0.38f};
        env.sunIntensity = 1.15f;
        env.ambientIntensity = 0.95f;
        env.reflectionIntensity = 1.0f;
        env.skyExposure = 1.05f;
        env.fogColor = env.skyHorizonColor;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Overcast")) {
        PushUndoEntry(CaptureEnvironmentUndo("Environment Preset: Overcast"));
        env.skyMode = fps::scene::SkyMode::Procedural;
        env.skyZenithColor = {0.42f, 0.46f, 0.52f};
        env.skyHorizonColor = {0.62f, 0.65f, 0.69f};
        env.groundColor = {0.22f, 0.23f, 0.25f};
        env.sunDirection = glm::normalize(glm::vec3{-0.25f, -0.92f, -0.25f});
        env.sunColor = {0.86f, 0.89f, 0.94f};
        env.sunIntensity = 0.72f;
        env.ambientIntensity = 1.15f;
        env.reflectionIntensity = 0.75f;
        env.skyExposure = 0.95f;
        env.fogColor = env.skyHorizonColor;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Night")) {
        PushUndoEntry(CaptureEnvironmentUndo("Environment Preset: Night"));
        env.skyMode = fps::scene::SkyMode::Procedural;
        env.skyZenithColor = {0.02f, 0.04f, 0.10f};
        env.skyHorizonColor = {0.07f, 0.11f, 0.20f};
        env.groundColor = {0.03f, 0.04f, 0.06f};
        env.sunDirection = glm::normalize(glm::vec3{0.40f, -0.70f, 0.55f});
        env.sunColor = {0.48f, 0.62f, 0.92f};
        env.sunIntensity = 0.42f;
        env.ambientIntensity = 0.65f;
        env.reflectionIntensity = 0.70f;
        env.skyExposure = 0.85f;
        env.fogColor = env.skyHorizonColor;
    }

    ImGui::Separator();
    const char* skyModes[] = {"Procedural Atmosphere", "Equirectangular Panorama (.png/.jpg/.hdr)"};
    int sm = static_cast<int>(env.skyMode);
    const auto preSky = CaptureEnvironmentUndo("Change Sky Mode");
    if (ImGui::Combo("Sky Mode", &sm, skyModes, 2)) {
        PushUndoEntry(preSky);
        env.skyMode = static_cast<fps::scene::SkyMode>(sm);
    }

    if (env.skyMode == fps::scene::SkyMode::Panorama) {
        char skyBuf[256] = {};
        std::strncpy(skyBuf, env.skyboxPath.c_str(), sizeof(skyBuf) - 1);
        if (ImGui::InputText("Panorama Path", skyBuf, sizeof(skyBuf))) {
            env.skyboxPath = skyBuf;
        }
        trackEnvEdit("Edit Panorama Path");
        const char* prev = env.skyboxPath.empty() ? "<Pick Texture>" : env.skyboxPath.c_str();
        if (ImGui::BeginCombo("Pick Panorama", prev)) {
            if (ImGui::Selectable("<None>", env.skyboxPath.empty())) {
                PushUndoEntry(CaptureEnvironmentUndo("Clear Panorama"));
                env.skyboxPath.clear();
            }
            for (const auto& tp : m_discoveredTextures) {
                if (ImGui::Selectable(tp.c_str(), tp == env.skyboxPath)) {
                    PushUndoEntry(CaptureEnvironmentUndo("Pick Panorama"));
                    env.skyboxPath = tp;
                }
            }
            ImGui::EndCombo();
        }
    } else {
        ImGui::ColorEdit3("Sky Zenith", glm::value_ptr(env.skyZenithColor));
        trackEnvEdit("Edit Sky Zenith Color");
        ImGui::ColorEdit3("Sky Horizon", glm::value_ptr(env.skyHorizonColor));
        trackEnvEdit("Edit Sky Horizon Color");
        ImGui::ColorEdit3("Ground Color", glm::value_ptr(env.groundColor));
        trackEnvEdit("Edit Ground Color");
    }

    sliderFloatWithInput("Sky Exposure", &env.skyExposure, 0.1f, 3.0f, "%.2f");
    sliderFloatWithInput("Sky Rotation (deg)", &env.skyRotationDeg, -180.0f, 180.0f, "%.1f");

    ImGui::Separator();
    ImGui::Text("Sun & IBL Lighting");
    {
        const auto preSh = CaptureEnvironmentUndo("Toggle Realtime Shadows");
        if (ImGui::Checkbox("Real-Time PCF Soft Shadows", &env.realtimeShadows)) {
            PushUndoEntry(preSh);
            m_shadowsEnabled = env.realtimeShadows;
            m_renderer.SetShadowsEnabled(env.realtimeShadows);
        }
    }
    if (env.realtimeShadows) {
        if (sliderFloatWithInput("Shadow Near Distance (m)", &env.shadowNearDistance, 5.0f, 150.0f, "%.1f")) {
            if (env.shadowFarDistance < env.shadowNearDistance + 5.0f) {
                env.shadowFarDistance = env.shadowNearDistance + 5.0f;
            }
        }
        if (sliderFloatWithInput("Shadow Far Distance (m)", &env.shadowFarDistance, 15.0f, 350.0f, "%.1f")) {
            if (env.shadowFarDistance < env.shadowNearDistance + 5.0f) {
                env.shadowFarDistance = env.shadowNearDistance + 5.0f;
            }
        }
        {
            static constexpr int kNearResVals[] = {512, 1024, 2048, 4096};
            static constexpr const char* kNearResNames[] = {"512", "1024", "2048", "4096"};
            int nearIdx = 2;
            for (int i = 0; i < 4; ++i) {
                if (env.shadowNearResolution == kNearResVals[i]) { nearIdx = i; break; }
            }
            const auto preNearRes = CaptureEnvironmentUndo("Change Near Shadow Resolution");
            if (ImGui::Combo("Near Shadow Resolution", &nearIdx, kNearResNames, 4)) {
                PushUndoEntry(preNearRes);
                env.shadowNearResolution = kNearResVals[nearIdx];
            }
        }
        {
            static constexpr int kFarResVals[] = {256, 512, 1024, 2048};
            static constexpr const char* kFarResNames[] = {"256", "512", "1024", "2048"};
            int farIdx = 2;
            for (int i = 0; i < 4; ++i) {
                if (env.shadowFarResolution == kFarResVals[i]) { farIdx = i; break; }
            }
            const auto preFarRes = CaptureEnvironmentUndo("Change Far Shadow Resolution");
            if (ImGui::Combo("Far Shadow Resolution", &farIdx, kFarResNames, 4)) {
                PushUndoEntry(preFarRes);
                env.shadowFarResolution = kFarResVals[farIdx];
            }
        }
    }
    ImGui::TextDisabled("Note: Lightmapped static meshes use baked shadows; this affects unbaked/dynamic meshes.");
    if (ImGui::DragFloat3("Sun Direction", glm::value_ptr(env.sunDirection), 0.02f, -1.0f, 1.0f)) {
        if (glm::length(env.sunDirection) > 1e-4f) {
            env.sunDirection = glm::normalize(env.sunDirection);
        }
    }
    trackEnvEdit("Edit Sun Direction");
    ImGui::ColorEdit3("Sun Color", glm::value_ptr(env.sunColor));
    trackEnvEdit("Edit Sun Color");
    sliderFloatWithInput("Sun Intensity", &env.sunIntensity, 0.0f, 3.0f, "%.2f");
    sliderFloatWithInput("Ambient Intensity", &env.ambientIntensity, 0.0f, 3.0f, "%.2f");
    sliderFloatWithInput("IBL Reflection Intensity", &env.reflectionIntensity, 0.0f, 2.5f, "%.2f");

    ImGui::Separator();
    ImGui::Text("Distance Fog");
    {
        const auto preFog = CaptureEnvironmentUndo("Toggle Distance Fog");
        if (ImGui::Checkbox("Enable Distance Fog", &env.fogEnabled)) {
            PushUndoEntry(preFog);
        }
    }
    if (env.fogEnabled) {
        ImGui::ColorEdit3("Fog Color", glm::value_ptr(env.fogColor));
        trackEnvEdit("Edit Fog Color");
        ImGui::SameLine();
        if (ImGui::SmallButton("Match Horizon")) {
            PushUndoEntry(CaptureEnvironmentUndo("Match Fog to Horizon"));
            env.fogColor = env.skyHorizonColor;
        }
        ImGui::DragFloat("Fog Start (m)", &env.fogStart, 0.5f, 0.0f, 500.0f);
        trackEnvEdit("Edit Fog Start");
        ImGui::DragFloat("Fog End (m)", &env.fogEnd, 1.0f, env.fogStart + 1.0f, 1000.0f);
        trackEnvEdit("Edit Fog End");
    }

    ImGui::Separator();
    ImGui::Text("Tonemapping & Color Grading");
    {
        const auto preTm = CaptureEnvironmentUndo("Toggle Tonemapping");
        if (ImGui::Checkbox("ACES Filmic Tonemapping", &env.tonemapEnabled)) {
            PushUndoEntry(preTm);
        }
    }
    if (env.tonemapEnabled) {
        sliderFloatWithInput("Tonemap Exposure", &env.tonemapExposure, 0.25f, 2.50f, "%.2f");
        sliderFloatWithInput("Color Saturation", &env.colorSaturation, 0.0f, 2.0f, "%.2f");
        sliderFloatWithInput("Warm/Cool Grading", &env.colorTemperature, 0.0f, 2.0f, "%.2f");
        if (ImGui::SmallButton("Reset Tonemap Defaults")) {
            PushUndoEntry(CaptureEnvironmentUndo("Reset Tonemap Defaults"));
            env.tonemapExposure = 1.12f;
            env.colorSaturation = 1.06f;
            env.colorTemperature = 1.0f;
        }
    }

    ImGui::Separator();
    if (ImGui::CollapsingHeader("Lightmap Baking (GPU / CPU)", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& lmSettings = m_level.lightmapBakeSettings;
        const char* backendNames[] = {"GPU (Fast, Custom Meshes + UV2)", "CPU (Raytraced AO)"};
        int backendIdx = static_cast<int>(lmSettings.backend);
        if (ImGui::Combo("Bake Backend", &backendIdx, backendNames, 2)) {
            lmSettings.backend = static_cast<fps::renderer::LightmapBakeBackend>(backendIdx);
        }

        static const int kMaxSizeOpts[] = {128, 256, 512, 1024, 2048, 4096};
        static const char* kMaxSizeLabels[] = {"128", "256", "512", "1024", "2048", "4096"};
        int maxIdx = 4;
        for (int i = 0; i < 6; ++i) {
            if (lmSettings.maxLightmapSize <= kMaxSizeOpts[i]) { maxIdx = i; break; }
        }
        if (ImGui::Combo("Max Lightmap Size", &maxIdx, kMaxSizeLabels, 6)) {
            lmSettings.maxLightmapSize = kMaxSizeOpts[maxIdx];
            if (lmSettings.resolution > lmSettings.maxLightmapSize) {
                lmSettings.resolution = lmSettings.maxLightmapSize;
            }
        }

        if (lmSettings.backend == fps::renderer::LightmapBakeBackend::GPU) {
            sliderFloatWithInput("Lightmap Resolution (tex/m)", &lmSettings.texelsPerMeter, 0.5f, 32.0f, "%.1f", false);
            ImGui::Checkbox("Split Into Multiple Lightmaps", &lmSettings.allowSplitLightmaps);
            if (lmSettings.allowSplitLightmaps) {
                ImGui::TextDisabled("Auto-spills into 2nd, 3rd... lightmap if meshes exceed Max Size.");
            }
        } else {
            static const int kResOpts[] = {64, 128, 256, 512};
            static const char* kResLabels[] = {"64 x 64", "128 x 128", "256 x 256", "512 x 512"};
            int resIdx = 1;
            for (int i = 0; i < 4; ++i) {
                if (lmSettings.resolution <= kResOpts[i]) { resIdx = i; break; }
            }
            if (ImGui::Combo("CPU Lightmap Size", &resIdx, kResLabels, 4)) {
                lmSettings.resolution = std::min(kResOpts[resIdx], lmSettings.maxLightmapSize);
            }
        }

        ImGui::Checkbox("Bake Custom Meshes (glTF/FBX)", &lmSettings.bakeCustomMeshes);
        ImGui::Checkbox("Auto-Generate Lightmap UV2", &lmSettings.autoGenerateUV2);
        if (lmSettings.autoGenerateUV2) {
            ImGui::Checkbox("Use xatlas UV2 Packing (Slower, High Quality)", &lmSettings.useXatlas);
        }

        const char* overlapNames[] = {
            "Auto-Fix Overlaps (Re-Unwrap UV2)",
            "Always Regenerate UV2",
            "Keep Existing UV2"
        };
        int ovIdx = static_cast<int>(lmSettings.overlapPolicy);
        if (ImGui::Combo("Overlapping UVs", &ovIdx, overlapNames, 3)) {
            lmSettings.overlapPolicy = static_cast<fps::renderer::OverlapUVPolicy>(ovIdx);
        }

        ImGui::Checkbox("Bake Ambient Occlusion (AO)", &lmSettings.bakeAo);
        if (lmSettings.bakeAo) {
            const int maxAo = (lmSettings.backend == fps::renderer::LightmapBakeBackend::GPU) ? 24 : 32;
            if (lmSettings.aoSamples > maxAo) lmSettings.aoSamples = maxAo;
            sliderIntWithInput("AO Samples", &lmSettings.aoSamples, 4, maxAo);
            sliderFloatWithInput("AO Radius (m)", &lmSettings.aoRadius, 0.5f, 12.0f, "%.2f", false);
            sliderFloatWithInput("AO Strength", &lmSettings.aoStrength, 0.0f, 1.0f, "%.2f", false);
        }

        sliderIntWithInput("Chart Padding (px)", &lmSettings.chartPaddingPx, 1, 8);
        sliderIntWithInput("Seam Dilation (px)", &lmSettings.dilationPx, 0, 12);
        sliderFloatWithInput("Direct Sun Strength", &lmSettings.directStrength, 0.0f, 2.0f, "%.2f", false);
        sliderFloatWithInput("Ambient Strength", &lmSettings.ambientStrength, 0.0f, 1.5f, "%.2f", false);
        ImGui::Checkbox("Denoise Blur Pass", &lmSettings.blurPass);

        const char* bakeBtnLabel = (lmSettings.backend == fps::renderer::LightmapBakeBackend::GPU)
            ? "Bake Lightmap (GPU)" : "Bake Lightmap (CPU)";
        if (ImGui::Button(bakeBtnLabel, ImVec2(-1.0f, 32.0f))) {
            ApplyLevelEnvironment();
            const glm::vec3 effectiveSunColor = env.sunColor * std::max(env.sunIntensity, 0.0f);
            const auto baked = fps::renderer::LightmapBaker::Bake(m_level, env.sunDirection, effectiveSunColor, lmSettings, &m_models, &m_materials);
            m_level.bakedLightmapSize = static_cast<uint32_t>(baked.width);
            m_level.bakedLightmapRGBA = baked.rgbaPixels;
            m_level.lightmapBounds = baked.worldBoundsXZ;
            m_level.bakedLightmapPages.clear();
            for (const auto& pg : baked.pages) {
                m_level.bakedLightmapPages.push_back({static_cast<uint32_t>(pg.width), pg.rgbaPixels});
            }
            m_lastLightmapBakeMs = baked.bakeTimeMs;
            if (!m_level.bakedLightmapPages.empty()) {
                m_scene.UploadBakedLightmapPages(m_level.bakedLightmapPages);
            } else {
                m_scene.UploadBakedLightmap(baked.width, baked.height, baked.rgbaPixels.data());
            }
            if (m_projectOpen && !m_project.scenes.empty()) {
                namespace fs = std::filesystem;
                const fs::path lvlPath(m_project.scenes[m_activeSceneIndex].jsonPath);
                const fs::path lvlDir = lvlPath.has_parent_path() ? lvlPath.parent_path() : fs::path(".");
                const std::string relUv2 = "Lightmaps/" + lvlPath.stem().string() + "_uv2.bin";
                if (fps::renderer::LightmapBaker::SaveUv2Cache(m_level, &m_models, (lvlDir / relUv2).string())) {
                    m_level.uv2CacheFile = relUv2;
                }
            }
            SaveActiveScene();
            SetStatus(std::string(baked.usedGpu ? "GPU" : "CPU") + " lightmap baked & saved (" +
                      std::to_string(baked.pages.size()) + " page(s), " +
                      std::to_string(baked.width) + "x" + std::to_string(baked.height) +
                      ", " + std::to_string(baked.bakedMeshCount) + " meshes, " +
                      std::to_string(baked.autoUnwrappedCount) + " auto-UV2, " +
                      std::to_string(baked.bakedLightCount) + " baked lights, " +
                      std::to_string(static_cast<int>(baked.bakeTimeMs)) + " ms).");
        }

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.22f, 0.20f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.70f, 0.28f, 0.25f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.45f, 0.16f, 0.15f, 1.0f));
        if (ImGui::Button("Remove Baked Lightmap (Keep Light Modes)", ImVec2(-1.0f, 28.0f))) {
            for (auto& ent : m_level.entities) {
                ent.lightmapScaleOffset = {0.0f, 0.0f, 0.0f, 0.0f};
                ent.lightmapIndex = 0;
            }
            m_level.lightmapBounds = {0.0f, 0.0f, 0.0f, 0.0f};
            m_level.bakedLightmapSize = 0;
            m_level.bakedLightmapRGBA.clear();
            m_level.bakedLightmapPages.clear();
            m_level.externalLightmapFiles.clear();
            m_level.uv2CacheFile.clear();
            m_level.lightProbes = {};
            m_scene.ClearBakedLightmaps();
            m_lastLightmapBakeMs = 0.0f;
            m_lastProbeBakeMs = 0.0f;

            ApplyLevelEnvironment();

            // Remove stale sidecar lightmap/probe/uv2 files for this scene
            if (m_projectOpen && m_activeSceneIndex >= 0 &&
                m_activeSceneIndex < static_cast<int>(m_project.scenes.size())) {
                namespace fs = std::filesystem;
                const fs::path lvlPath(m_project.scenes[m_activeSceneIndex].jsonPath);
                const fs::path lmDir = (lvlPath.has_parent_path() ? lvlPath.parent_path() : fs::path(".")) / "Lightmaps";
                const std::string stem = lvlPath.stem().string();
                std::error_code ec;
                for (int pi = 0; pi < 32; ++pi) {
                    const fs::path png = lmDir / (stem + "_lm" + std::to_string(pi) + ".png");
                    if (fs::exists(png, ec)) {
                        fs::remove(png, ec);
                    }
                }
                const fs::path probeFile = lmDir / (stem + "_probes.bin");
                if (fs::exists(probeFile, ec)) {
                    fs::remove(probeFile, ec);
                }
                const fs::path uv2File = lmDir / (stem + "_uv2.bin");
                if (fs::exists(uv2File, ec)) {
                    fs::remove(uv2File, ec);
                }
            }

            SaveActiveScene();
            SetStatus("Removed baked lightmaps, UV2 cache & probes (light modes kept unchanged).");
        }
        ImGui::PopStyleColor(3);

        const auto& lmPages = m_scene.GetLightmapPages();
        if (!lmPages.empty()) {
            ImGui::Text("Baked Lightmaps: %zu page(s)  (%.1f ms)", lmPages.size(), m_lastLightmapBakeMs);
            for (size_t pi = 0; pi < lmPages.size(); ++pi) {
                if (lmPages[pi].GetId() == 0) continue;
                if (pi > 0 && (pi % 3) != 0) ImGui::SameLine();
                ImGui::BeginGroup();
                ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(lmPages[pi].GetId())), ImVec2(80.0f, 80.0f));
                ImGui::TextDisabled("LM %zu (%dx%d)", pi, lmPages[pi].GetWidth(), lmPages[pi].GetHeight());
                ImGui::EndGroup();
            }
        } else if (m_scene.GetLightmapTexture().GetId() != 0) {
            ImGui::Image(static_cast<ImTextureID>(static_cast<uintptr_t>(m_scene.GetLightmapTexture().GetId())),
                         ImVec2(96.0f, 96.0f));
            if (m_lastLightmapBakeMs > 0.0f) {
                ImGui::SameLine();
                ImGui::Text("Last Bake: %.1f ms\nSize: %u x %u",
                            m_lastLightmapBakeMs, m_level.bakedLightmapSize, m_level.bakedLightmapSize);
            }
        }
    }

    if (ImGui::CollapsingHeader("3D Light Probes (Dynamic Objects & Weapons)", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& probeSettings = m_level.lightProbeBakeSettings;
        ImGui::DragFloat("Probe Spacing XZ (m)", &probeSettings.spacingXZ, 0.25f, 1.0f, 12.0f);
        ImGui::DragFloat("Probe Spacing Y (m)", &probeSettings.spacingY, 0.25f, 1.0f, 8.0f);
        sliderIntWithInput("Rays / Probe", &probeSettings.samplesPerProbe, 16, 128);
        sliderFloatWithInput("Probe Sky Intensity", &probeSettings.skyIntensity, 0.1f, 3.0f, "%.2f", false);
        sliderFloatWithInput("Probe Bounce Intensity", &probeSettings.bounceIntensity, 0.1f, 3.0f, "%.2f", false);

        if (ImGui::Button("Bake 3D Light Probes", ImVec2(-1.0f, 28.0f))) {
            ApplyLevelEnvironment();
            const auto res = fps::renderer::LightmapBaker::BakeLightProbes(m_level, &m_models, probeSettings);
            m_lastProbeBakeMs = res.bakeTimeMs;
            SaveActiveScene();
            SetStatus("Baked & saved " + std::to_string(res.probeCount) + " light probes (" +
                      std::to_string(res.countX) + "x" + std::to_string(res.countY) + "x" + std::to_string(res.countZ) +
                      (res.sampledLightmaps ? ", sampled lightmaps" : ", sky+bounce") + ")");
        }
        if (m_level.lightProbes.IsValid()) {
            ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.55f, 1.0f),
                               "Active Grid: %dx%dx%d (%zu probes) | Last: %.1f ms",
                               m_level.lightProbes.countX, m_level.lightProbes.countY, m_level.lightProbes.countZ,
                               m_level.lightProbes.probes.size(), m_lastProbeBakeMs);
            ImGui::Checkbox("Show Light Probes in Viewport", &m_showLightProbes);
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear Probes")) {
                m_level.lightProbes = {};
                SetStatus("Cleared 3D Light Probe Grid.");
            }
        } else {
            ImGui::TextDisabled("No light probes baked yet. Bake to match weapons & enemies to baked rooms.");
        }
    }

    if (ImGui::CollapsingHeader("External Lightmaps (Blender / Cycles)")) {
        ImGui::InputInt("Target Lightmap Page", &m_extLightmapPageIndex);
        m_extLightmapPageIndex = std::clamp(m_extLightmapPageIndex, 0, 15);
        const char* extPrev = m_extLightmapSelectedPath.empty() ? "<Pick Lightmap Image>" : m_extLightmapSelectedPath.c_str();
        if (ImGui::BeginCombo("Lightmap Image", extPrev)) {
            if (ImGui::Selectable("<None>", m_extLightmapSelectedPath.empty())) m_extLightmapSelectedPath.clear();
            for (const auto& tp : m_discoveredTextures) {
                if (ImGui::Selectable(tp.c_str(), tp == m_extLightmapSelectedPath)) {
                    m_extLightmapSelectedPath = tp;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button("Load External Lightmap Page", ImVec2(-1.0f, 26.0f)) && !m_extLightmapSelectedPath.empty()) {
            const std::string resolved = m_models.ResolvePath(m_extLightmapSelectedPath, false);
            if (fps::renderer::LightmapBaker::LoadExternalLightmapPage(m_level, m_extLightmapPageIndex, resolved)) {
                if (m_level.externalLightmapFiles.size() <= static_cast<size_t>(m_extLightmapPageIndex)) {
                    m_level.externalLightmapFiles.resize(static_cast<size_t>(m_extLightmapPageIndex) + 1);
                }
                m_level.externalLightmapFiles[static_cast<size_t>(m_extLightmapPageIndex)] = m_extLightmapSelectedPath;
                m_scene.UploadBakedLightmapPages(m_level.bakedLightmapPages);
                SetStatus("Loaded external lightmap page " + std::to_string(m_extLightmapPageIndex) + ": " + m_extLightmapSelectedPath);
            } else {
                SetStatus("Failed to load external lightmap: " + m_extLightmapSelectedPath);
            }
        }
        ImGui::TextDisabled("Tip: After loading a Blender lightmap, click 'Bake 3D Light Probes' so weapons sample it!");
    }

    ImGui::Separator();
    if (ImGui::Button("Save Scene JSON (With Environment)", ImVec2(-1.0f, 26.0f))) {
        SaveActiveScene();
        SetStatus("Saved scene environment & skybox settings.");
    }

    ImGui::End();
}

void EditorApp::DrawActionListsPanel() {
    ImGui::SetNextWindowSize(ImVec2(560, 480), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Action Lists (Sequencer)", &m_showActionLists)) {
        ImGui::End();
        return;
    }

    if (ImGui::Button("+ New Action List")) {
        fps::scene::ActionList al;
        al.id = m_level.AllocateActionListId();
        al.name = "ActionList_" + std::to_string(al.id);
        m_level.actionLists.push_back(std::move(al));
        m_selectedActionListIndex = static_cast<int>(m_level.actionLists.size()) - 1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Save Scene")) {
        SaveActiveScene();
    }

    if (m_level.actionLists.empty()) {
        ImGui::TextDisabled("No Action Lists yet. Click '+ New Action List' or link one from a Trigger/Interaction Point.");
        ImGui::End();
        return;
    }

    m_selectedActionListIndex = std::clamp(m_selectedActionListIndex, 0, static_cast<int>(m_level.actionLists.size()) - 1);

    ImGui::Separator();
    ImGui::BeginChild("##ActionListSidebar", ImVec2(170, 0), true);
    for (int i = 0; i < static_cast<int>(m_level.actionLists.size()); ++i) {
        const auto& al = m_level.actionLists[static_cast<size_t>(i)];
        char lbl[160];
        std::snprintf(lbl, sizeof(lbl), "%s (%zu)##alSide%u", al.name.c_str(), al.steps.size(), al.id);
        if (ImGui::Selectable(lbl, i == m_selectedActionListIndex)) {
            m_selectedActionListIndex = i;
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("##ActionListEditor", ImVec2(0, 0), true);
    auto& activeList = m_level.actionLists[static_cast<size_t>(m_selectedActionListIndex)];
    char listNameBuf[128] = {};
    std::strncpy(listNameBuf, activeList.name.c_str(), sizeof(listNameBuf) - 1);
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::InputText("Name", listNameBuf, sizeof(listNameBuf))) {
        activeList.name = listNameBuf;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("ID: #%u", activeList.id);
    ImGui::SameLine();
    if (ImGui::SmallButton("Delete List")) {
        const uint32_t removedId = activeList.id;
        for (auto& ent : m_level.entities) {
            if (ent.actionListId == removedId) ent.actionListId = 0;
        }
        m_level.actionLists.erase(m_level.actionLists.begin() + m_selectedActionListIndex);
        m_selectedActionListIndex = m_level.actionLists.empty() ? -1 : std::max(0, m_selectedActionListIndex - 1);
        ImGui::EndChild();
        ImGui::End();
        return;
    }

    ImGui::Separator();
    if (ImGui::Button("+ Add Action Step")) {
        activeList.steps.push_back({});
    }
    if (m_inPie) {
        ImGui::SameLine();
        if (ImGui::Button("Test Run Now (PIE)")) {
            m_pieGameplay.TriggerActionList(activeList.id);
        }
    }

    const char* actionTypeNames[] = {
        "Show Objective Text",
        "Add Objective Marker",
        "Remove Objective Marker",
        "Objective Complete",
        "Show Danger Message",
        "Move AI To Location",
        "Spawn Enemies",
        "Wait For Area Clear",
        "Toggle Door / Gate",
        "Play Radio Comms",
        "Set Checkpoint",
        "Play Cutscene",
        "Start Wave Manager"
    };
    const char* markerKindNames[] = {"Extraction (Green)", "Objective (Amber/Cyan)", "Target (Red)"};
    const char* teamFilterNames[] = {"All Hostiles", "All Friendlies", "All Living AI"};

    auto pickEntityCombo = [&](const char* label, uint32_t& entId, bool onlyEnemies) {
        const char* curName = onlyEnemies ? "<Filter by Team>" : "<Custom XYZ>";
        if (entId != 0) {
            if (const auto* found = m_level.FindEntityById(entId)) {
                curName = found->name.c_str();
            }
        }
        if (ImGui::BeginCombo(label, curName)) {
            if (ImGui::Selectable(onlyEnemies ? "<Filter by Team>" : "<Custom XYZ>", entId == 0)) {
                entId = 0;
            }
            for (const auto& cand : m_level.entities) {
                if (onlyEnemies && cand.type != fps::scene::EntityType::EnemySpawn) continue;
                char eb[160];
                std::snprintf(eb, sizeof(eb), "%s (#%u)##pe%u", cand.name.c_str(), cand.id, cand.id);
                if (ImGui::Selectable(eb, entId == cand.id)) {
                    entId = cand.id;
                }
            }
            ImGui::EndCombo();
        }
    };

    int removeIdx = -1;
    int swapA = -1, swapB = -1;

    for (int si = 0; si < static_cast<int>(activeList.steps.size()); ++si) {
        auto& st = activeList.steps[static_cast<size_t>(si)];
        ImGui::PushID(si);

        char hdr[192];
        std::snprintf(hdr, sizeof(hdr), "%d. [Wait %.1fs] %s", si + 1, st.waitTimeSec, fps::scene::GetActionTypeName(st.type));
        const bool open = ImGui::CollapsingHeader(hdr, ImGuiTreeNodeFlags_DefaultOpen);
        if (open) {
            if (ImGui::SmallButton("Up") && si > 0) { swapA = si; swapB = si - 1; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Dn") && si + 1 < static_cast<int>(activeList.steps.size())) { swapA = si; swapB = si + 1; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) removeIdx = si;

            ImGui::SetNextItemWidth(110.0f);
            ImGui::DragFloat("Wait Time (s)", &st.waitTimeSec, 0.1f, 0.0f, 120.0f, "%.1f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(200.0f);
            int typeIdx = static_cast<int>(st.type);
            if (ImGui::Combo("Action", &typeIdx, actionTypeNames, 13)) {
                st.type = static_cast<fps::scene::ActionType>(typeIdx);
            }

            switch (st.type) {
                case fps::scene::ActionType::ShowObjectiveText: {
                    char tBuf[128] = {};
                    char sBuf[128] = {};
                    std::strncpy(tBuf, st.text.c_str(), sizeof(tBuf) - 1);
                    std::strncpy(sBuf, st.subText.c_str(), sizeof(sBuf) - 1);
                    if (ImGui::InputText("Objective Title", tBuf, sizeof(tBuf))) st.text = tBuf;
                    if (ImGui::InputText("Detail Text", sBuf, sizeof(sBuf))) st.subText = sBuf;
                    ImGui::DragFloat("Duration (0=Persist)", &st.durationSec, 0.5f, 0.0f, 60.0f, "%.1f");
                    break;
                }
                case fps::scene::ActionType::AddObjectiveMarker: {
                    char idBuf[64] = {};
                    char lbBuf[64] = {};
                    std::strncpy(idBuf, st.markerId.c_str(), sizeof(idBuf) - 1);
                    std::strncpy(lbBuf, st.markerLabel.c_str(), sizeof(lbBuf) - 1);
                    if (ImGui::InputText("Marker ID", idBuf, sizeof(idBuf))) st.markerId = idBuf;
                    if (ImGui::InputText("Marker Label", lbBuf, sizeof(lbBuf))) st.markerLabel = lbBuf;
                    int mk = static_cast<int>(std::min<uint8_t>(st.markerKind, 2));
                    if (ImGui::Combo("Marker Kind", &mk, markerKindNames, 3)) {
                        st.markerKind = static_cast<uint8_t>(mk);
                    }
                    pickEntityCombo("Target Entity", st.targetEntityId, false);
                    if (st.targetEntityId == 0) {
                        ImGui::DragFloat3("Position XYZ", glm::value_ptr(st.targetPosition), 0.25f);
                    }
                    break;
                }
                case fps::scene::ActionType::RemoveObjectiveMarker: {
                    char idBuf[64] = {};
                    std::strncpy(idBuf, st.markerId.c_str(), sizeof(idBuf) - 1);
                    if (ImGui::InputText("Marker ID (blank=All)", idBuf, sizeof(idBuf))) st.markerId = idBuf;
                    break;
                }
                case fps::scene::ActionType::ObjectiveComplete: {
                    char tBuf[128] = {};
                    char sBuf[128] = {};
                    std::strncpy(tBuf, st.text.c_str(), sizeof(tBuf) - 1);
                    std::strncpy(sBuf, st.subText.c_str(), sizeof(sBuf) - 1);
                    if (ImGui::InputText("Completion Text", tBuf, sizeof(tBuf))) st.text = tBuf;
                    if (ImGui::InputText("Detail Text", sBuf, sizeof(sBuf))) st.subText = sBuf;
                    ImGui::Checkbox("Unlock Level End / Extraction", &st.unlockLevelEnd);
                    ImGui::DragFloat("Banner Duration (s)", &st.durationSec, 0.25f, 1.0f, 30.0f, "%.1f");
                    break;
                }
                case fps::scene::ActionType::ShowDangerMessage: {
                    char tBuf[128] = {};
                    std::strncpy(tBuf, st.text.c_str(), sizeof(tBuf) - 1);
                    if (ImGui::InputText("Danger Message", tBuf, sizeof(tBuf))) st.text = tBuf;
                    ImGui::DragFloat("Duration (s)", &st.durationSec, 0.25f, 1.0f, 30.0f, "%.1f");
                    break;
                }
                case fps::scene::ActionType::MoveAiToLocation: {
                    pickEntityCombo("AI Entity", st.aiEntityId, true);
                    if (st.aiEntityId == 0) {
                        int tf = static_cast<int>(std::min<uint8_t>(st.aiFilterTeam, 2));
                        if (ImGui::Combo("AI Team Filter", &tf, teamFilterNames, 3)) {
                            st.aiFilterTeam = static_cast<uint8_t>(tf);
                        }
                    }
                    pickEntityCombo("Destination Entity", st.targetEntityId, false);
                    if (st.targetEntityId == 0) {
                        ImGui::DragFloat3("Destination XYZ", glm::value_ptr(st.targetPosition), 0.25f);
                    }
                    ImGui::Checkbox("Only If Not Engaged", &st.onlyIfNotEngaged);
                    break;
                }
                case fps::scene::ActionType::SpawnEnemies: {
                    pickEntityCombo("Spawn Point", st.aiEntityId, true);
                    if (st.aiEntityId == 0) {
                        int tf = static_cast<int>(std::min<uint8_t>(st.aiFilterTeam, 2));
                        if (ImGui::Combo("On-Event Team", &tf, teamFilterNames, 3)) {
                            st.aiFilterTeam = static_cast<uint8_t>(tf);
                        }
                        ImGui::TextDisabled("Triggers all 'On Event' spawn points matching team.");
                    } else {
                        ImGui::TextDisabled("Spawns/revives the selected EnemySpawn point.");
                    }
                    break;
                }
                case fps::scene::ActionType::WaitForAreaClear: {
                    pickEntityCombo("Target Enemy (Optional)", st.aiEntityId, true);
                    if (st.aiEntityId == 0) {
                        int tf = static_cast<int>(std::min<uint8_t>(st.aiFilterTeam, 2));
                        if (ImGui::Combo("Team To Clear", &tf, teamFilterNames, 3)) {
                            st.aiFilterTeam = static_cast<uint8_t>(tf);
                        }
                        ImGui::TextDisabled("Pauses this Action List until all matching alive agents are eliminated.");
                    } else {
                        ImGui::TextDisabled("Pauses until the selected EnemySpawn agent is eliminated.");
                    }
                    break;
                }
                case fps::scene::ActionType::ToggleDoor: {
                    pickEntityCombo("Door / Gate Entity", st.targetEntityId, false);
                    ImGui::Checkbox("Open Door (Uncheck = Close)", &st.doorOpen);
                    ImGui::DragFloat3("Open Offset XYZ (m)", glm::value_ptr(st.doorOffset), 0.1f);
                    ImGui::DragFloat3("Open Rotation Delta (deg)", glm::value_ptr(st.doorRotDeg), 1.0f, -180.0f, 180.0f);
                    ImGui::DragFloat("Slide / Swing Duration (s)", &st.durationSec, 0.1f, 0.1f, 10.0f, "%.2f");
                    ImGui::Checkbox("Disable Collider While Open", &st.disableColliderWhenOpen);
                    break;
                }
                case fps::scene::ActionType::PlayRadioComms: {
                    char spkBuf[64] = {};
                    char msgBuf[192] = {};
                    char audBuf[192] = {};
                    std::strncpy(spkBuf, st.speakerName.c_str(), sizeof(spkBuf) - 1);
                    std::strncpy(msgBuf, st.text.c_str(), sizeof(msgBuf) - 1);
                    std::strncpy(audBuf, st.audioClipPath.c_str(), sizeof(audBuf) - 1);
                    if (ImGui::InputText("Speaker Name", spkBuf, sizeof(spkBuf))) st.speakerName = spkBuf;
                    if (ImGui::InputText("Radio Message", msgBuf, sizeof(msgBuf))) st.text = msgBuf;
                    if (ImGui::InputText("Audio Clip (optional)", audBuf, sizeof(audBuf))) st.audioClipPath = audBuf;
                    ImGui::DragFloat("Display Duration (s)", &st.durationSec, 0.25f, 1.5f, 20.0f, "%.1f");
                    break;
                }
                case fps::scene::ActionType::SetCheckpoint: {
                    char lblBuf[96] = {};
                    std::strncpy(lblBuf, st.text.c_str(), sizeof(lblBuf) - 1);
                    if (ImGui::InputText("Toast Label", lblBuf, sizeof(lblBuf))) st.text = lblBuf;
                    pickEntityCombo("Respawn Entity (Optional)", st.targetEntityId, false);
                    if (st.targetEntityId == 0) {
                        ImGui::DragFloat3("Override Pos (0=Player Pos)", glm::value_ptr(st.targetPosition), 0.25f);
                    }
                    ImGui::DragFloat("Toast Duration (s)", &st.durationSec, 0.25f, 1.0f, 10.0f, "%.1f");
                    break;
                }
                case fps::scene::ActionType::PlayCutscene: {
                    const char* csCur = "<None>";
                    for (const auto& cs : m_level.cutscenes) {
                        if (cs.id == st.cutsceneId) { csCur = cs.name.c_str(); break; }
                    }
                    if (ImGui::BeginCombo("Cutscene Sequence", csCur)) {
                        if (ImGui::Selectable("<None>", st.cutsceneId == 0)) st.cutsceneId = 0;
                        for (const auto& cs : m_level.cutscenes) {
                            char cb[128];
                            std::snprintf(cb, sizeof(cb), "%s (#%u)##cs%u", cs.name.c_str(), cs.id, cs.id);
                            if (ImGui::Selectable(cb, st.cutsceneId == cs.id)) st.cutsceneId = cs.id;
                        }
                        ImGui::EndCombo();
                    }
                    if (ImGui::SmallButton("Open Cutscenes Editor")) {
                        m_showCutscenes = true;
                    }
                    ImGui::TextDisabled("Plays cutscene & pauses Action List until finished or skipped.");
                    break;
                }
                case fps::scene::ActionType::StartWaveManager: {
                    const char* wmCur = "<All WaveManagers>";
                    if (const auto* wme = m_level.FindEntityById(st.targetEntityId)) wmCur = wme->name.c_str();
                    if (ImGui::BeginCombo("Wave Manager Entity", wmCur)) {
                        if (ImGui::Selectable("<All WaveManagers>", st.targetEntityId == 0)) st.targetEntityId = 0;
                        for (const auto& cand : m_level.entities) {
                            if (cand.type != fps::scene::EntityType::WaveManager) continue;
                            char wb[128];
                            std::snprintf(wb, sizeof(wb), "%s (#%u)##wmact%u", cand.name.c_str(), cand.id, cand.id);
                            if (ImGui::Selectable(wb, st.targetEntityId == cand.id)) st.targetEntityId = cand.id;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::DragInt("Wave Index (-1 = Next/Start)", &st.waveIndex, 0.2f, -1, 32);
                    ImGui::TextDisabled("Starts the selected WaveManager at Wave 0/next (-1) or a specific wave.");
                    break;
                }
            }
        }
        ImGui::PopID();
    }

    if (swapA >= 0 && swapB >= 0) {
        std::swap(activeList.steps[static_cast<size_t>(swapA)], activeList.steps[static_cast<size_t>(swapB)]);
    } else if (removeIdx >= 0) {
        activeList.steps.erase(activeList.steps.begin() + removeIdx);
    }

    ImGui::EndChild();
    ImGui::End();
}

void EditorApp::DrawCutscenesPanel() {
    ImGui::SetNextWindowSize(ImVec2(580, 480), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Cutscenes (Cinematic)", &m_showCutscenes)) {
        ImGui::End();
        return;
    }

    if (ImGui::Button("+ New Cutscene")) {
        fps::scene::CutsceneSequence cs;
        cs.id = m_level.AllocateCutsceneId();
        cs.name = "Cutscene_" + std::to_string(cs.id);
        fps::scene::CutsceneKeyframe k0;
        k0.timeSec = 0.0f;
        k0.position = m_editorCamera.GetPosition();
        k0.lookAt = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * 8.0f;
        k0.fovDeg = 60.0f;
        cs.keyframes.push_back(k0);
        m_level.cutscenes.push_back(std::move(cs));
        m_selectedCutsceneIndex = static_cast<int>(m_level.cutscenes.size()) - 1;
        m_cutscenePreviewPlaying = false;
        m_cutscenePreviewTime = 0.0f;
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete") && m_selectedCutsceneIndex >= 0 &&
        m_selectedCutsceneIndex < static_cast<int>(m_level.cutscenes.size())) {
        m_level.cutscenes.erase(m_level.cutscenes.begin() + m_selectedCutsceneIndex);
        m_selectedCutsceneIndex = std::min(m_selectedCutsceneIndex, static_cast<int>(m_level.cutscenes.size()) - 1);
        m_cutscenePreviewPlaying = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Save Scene")) {
        SaveActiveScene();
    }

    if (m_selectedCutsceneIndex < 0 && !m_level.cutscenes.empty()) {
        m_selectedCutsceneIndex = 0;
    }

    ImGui::Separator();
    ImGui::BeginChild("CsList", ImVec2(170, 0), true);
    for (int i = 0; i < static_cast<int>(m_level.cutscenes.size()); ++i) {
        const auto& cs = m_level.cutscenes[static_cast<size_t>(i)];
        char lbl[128];
        std::snprintf(lbl, sizeof(lbl), "%s%s (#%u)##csitem%u",
                      cs.playOnLevelStart ? "[INTRO] " : "", cs.name.c_str(), cs.id, cs.id);
        if (ImGui::Selectable(lbl, m_selectedCutsceneIndex == i)) {
            m_selectedCutsceneIndex = i;
            m_cutscenePreviewPlaying = false;
            m_cutscenePreviewTime = 0.0f;
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();

    ImGui::BeginChild("CsDetail", ImVec2(0, 0), true);
    if (m_selectedCutsceneIndex < 0 || m_selectedCutsceneIndex >= static_cast<int>(m_level.cutscenes.size())) {
        ImGui::TextDisabled("Select or create a Cutscene Sequence to author camera keyframes.");
        ImGui::EndChild();
        ImGui::End();
        return;
    }

    auto& cs = m_level.cutscenes[static_cast<size_t>(m_selectedCutsceneIndex)];
    char nameBuf[128] = {};
    std::strncpy(nameBuf, cs.name.c_str(), sizeof(nameBuf) - 1);
    if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf))) cs.name = nameBuf;
    ImGui::Checkbox("Play On Level Start (Intro)", &cs.playOnLevelStart);
    ImGui::SameLine();
    ImGui::Checkbox("Skippable", &cs.skippable);
    ImGui::Checkbox("Cinematic Letterbox Bars", &cs.letterbox);
    ImGui::SameLine();
    ImGui::Checkbox("Fade In / Out", &cs.fadeInOut);

    // Live Viewport Camera Preview & Scrubber
    float maxTime = 0.5f;
    for (const auto& kf : cs.keyframes) maxTime = std::max(maxTime, kf.timeSec);
    if (ImGui::Button(m_cutscenePreviewPlaying ? "Stop Preview" : "Preview In Viewport")) {
        m_cutscenePreviewPlaying = !m_cutscenePreviewPlaying;
        if (m_cutscenePreviewPlaying && m_cutscenePreviewTime >= maxTime) m_cutscenePreviewTime = 0.0f;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(200.0f);
    bool scrubbed = ImGui::SliderFloat("Time (s)", &m_cutscenePreviewTime, 0.0f, maxTime, "%.2f");
    if (m_cutscenePreviewPlaying) {
        m_cutscenePreviewTime += ImGui::GetIO().DeltaTime;
        if (m_cutscenePreviewTime >= maxTime) {
            m_cutscenePreviewTime = maxTime;
            m_cutscenePreviewPlaying = false;
        }
    }
    if ((m_cutscenePreviewPlaying || scrubbed) && !m_inPie && !cs.keyframes.empty()) {
        fps::scene::ActiveCutsceneState ev{};
        if (fps::scene::GameplaySystem::EvaluateCutsceneAt(cs, m_cutscenePreviewTime, ev)) {
            glm::vec3 d = ev.camLookAt - ev.camPos;
            const float len = glm::length(d);
            d = (len > 1e-4f) ? (d / len) : glm::vec3{0.0f, 0.0f, -1.0f};
            m_editorCamera.SetPosition(ev.camPos);
            m_editorCamera.SetYawPitch(std::atan2(d.x, -d.z), std::asin(std::clamp(d.y, -0.999f, 0.999f)));
        }
    }

    ImGui::Separator();
    if (ImGui::Button("+ Capture Current Viewport Camera")) {
        fps::scene::CutsceneKeyframe kf;
        kf.timeSec = cs.keyframes.empty() ? 0.0f : (maxTime + 3.0f);
        kf.position = m_editorCamera.GetPosition();
        kf.lookAt = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * 8.0f;
        kf.fovDeg = 60.0f;
        cs.keyframes.push_back(std::move(kf));
    }

    int removeKf = -1;
    for (int ki = 0; ki < static_cast<int>(cs.keyframes.size()); ++ki) {
        auto& kf = cs.keyframes[static_cast<size_t>(ki)];
        ImGui::PushID(ki);
        char kh[96];
        std::snprintf(kh, sizeof(kh), "Keyframe %d  [%.1fs]  %s", ki + 1, kf.timeSec, kf.subtitle.empty() ? "" : kf.subtitle.c_str());
        if (ImGui::CollapsingHeader(kh, ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::SmallButton("Jump Cam Here")) {
                glm::vec3 d = kf.lookAt - kf.position;
                const float len = glm::length(d);
                d = (len > 1e-4f) ? (d / len) : glm::vec3{0.0f, 0.0f, -1.0f};
                m_editorCamera.SetPosition(kf.position);
                m_editorCamera.SetYawPitch(std::atan2(d.x, -d.z), std::asin(std::clamp(d.y, -0.999f, 0.999f)));
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Set From Cam")) {
                kf.position = m_editorCamera.GetPosition();
                kf.lookAt = m_editorCamera.GetPosition() + m_editorCamera.GetForward() * 8.0f;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) removeKf = ki;

            ImGui::SetNextItemWidth(110.0f);
            ImGui::DragFloat("Time (s)", &kf.timeSec, 0.1f, 0.0f, 120.0f, "%.1f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.0f);
            ImGui::DragFloat("FOV", &kf.fovDeg, 0.5f, 25.0f, 100.0f, "%.0f");
            ImGui::DragFloat3("Cam Position", glm::value_ptr(kf.position), 0.15f);
            ImGui::DragFloat3("Look At Point", glm::value_ptr(kf.lookAt), 0.15f);
            char spkB[64] = {}, subB[192] = {}, audB[192] = {};
            std::strncpy(spkB, kf.speaker.c_str(), sizeof(spkB) - 1);
            std::strncpy(subB, kf.subtitle.c_str(), sizeof(subB) - 1);
            std::strncpy(audB, kf.audioClipPath.c_str(), sizeof(audB) - 1);
            if (ImGui::InputText("Speaker", spkB, sizeof(spkB))) kf.speaker = spkB;
            if (ImGui::InputText("Subtitle", subB, sizeof(subB))) kf.subtitle = subB;
            if (ImGui::InputText("Audio Clip (optional)", audB, sizeof(audB))) kf.audioClipPath = audB;
        }
        ImGui::PopID();
    }
    if (removeKf >= 0) {
        cs.keyframes.erase(cs.keyframes.begin() + removeKf);
    }

    ImGui::EndChild();
    ImGui::End();
}

void EditorApp::DrawCampaignDataPanel() {
    ImGui::SetNextWindowSize(ImVec2(680, 540), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Campaign Data Manager", &m_showCampaignData)) {
        ImGui::End();
        return;
    }

    const std::string dataPath = m_assetsRoot + "/Campaign/missions.json";

    if (ImGui::Button("+ Add Mission")) {
        fps::gameplay::MissionDefinition m;
        m.id = m_campaignData.AllocateUniqueId("m_");
        m.name = "Mission " + std::to_string(m_campaignData.missions.size() + 1);
        if (m_projectOpen && m_activeSceneIndex >= 0 && m_activeSceneIndex < static_cast<int>(m_project.scenes.size())) {
            m.linkedSceneName = m_project.scenes[static_cast<size_t>(m_activeSceneIndex)].name;
        } else {
            m.linkedSceneName = m_level.name;
        }
        m.gameMode.type = fps::gameplay::GameModeType::Campaign;
        m_campaignData.missions.push_back(std::move(m));
        m_selectedCampaignMissionIdx = static_cast<int>(m_campaignData.missions.size()) - 1;
    }
    ImGui::SameLine();
    if (ImGui::Button("Up") && m_selectedCampaignMissionIdx > 0) {
        std::swap(m_campaignData.missions[static_cast<size_t>(m_selectedCampaignMissionIdx)],
                  m_campaignData.missions[static_cast<size_t>(m_selectedCampaignMissionIdx - 1)]);
        --m_selectedCampaignMissionIdx;
    }
    ImGui::SameLine();
    if (ImGui::Button("Dn") && m_selectedCampaignMissionIdx >= 0 &&
        m_selectedCampaignMissionIdx + 1 < static_cast<int>(m_campaignData.missions.size())) {
        std::swap(m_campaignData.missions[static_cast<size_t>(m_selectedCampaignMissionIdx)],
                  m_campaignData.missions[static_cast<size_t>(m_selectedCampaignMissionIdx + 1)]);
        ++m_selectedCampaignMissionIdx;
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete") && m_selectedCampaignMissionIdx >= 0 &&
        m_selectedCampaignMissionIdx < static_cast<int>(m_campaignData.missions.size())) {
        m_campaignData.missions.erase(m_campaignData.missions.begin() + m_selectedCampaignMissionIdx);
        m_selectedCampaignMissionIdx = std::min(m_selectedCampaignMissionIdx, static_cast<int>(m_campaignData.missions.size()) - 1);
    }
    ImGui::SameLine();
    if (ImGui::Button("Save missions.json")) {
        if (m_campaignData.SaveToJson(dataPath)) {
            SetStatus("Saved Campaign Data (" + std::to_string(m_campaignData.missions.size()) + " missions) -> " + dataPath);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload")) {
        m_campaignData.LoadFromJson(dataPath);
        SetStatus("Reloaded Campaign Data (" + std::to_string(m_campaignData.missions.size()) + " missions)");
    }

    if (m_missionPreviewActive) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.25f, 0.15f, 1.0f));
        if (ImGui::Button("Restore All Scene Entities")) {
            fps::gameplay::CampaignDataManager::RestoreLevelState(m_level, m_missionPreviewRestore);
            m_missionPreviewActive = false;
            SetStatus("Restored all scene entities.");
        }
        ImGui::PopStyleColor();
    }

    ImGui::Separator();

    // Left column: Mission list
    ImGui::BeginChild("CampMissionList", ImVec2(210, 0), true);
    for (int i = 0; i < static_cast<int>(m_campaignData.missions.size()); ++i) {
        const auto& m = m_campaignData.missions[static_cast<size_t>(i)];
        char lbl[160];
        std::snprintf(lbl, sizeof(lbl), "%02d. %s [%s]##cm%d", i + 1, m.name.c_str(),
                      m.linkedSceneName.empty() ? "?" : m.linkedSceneName.c_str(), i);
        if (ImGui::Selectable(lbl, m_selectedCampaignMissionIdx == i)) {
            m_selectedCampaignMissionIdx = i;
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();

    // Right column: Selected Mission Inspector
    ImGui::BeginChild("CampMissionDetail", ImVec2(0, 0), true);
    if (m_selectedCampaignMissionIdx < 0 ||
        m_selectedCampaignMissionIdx >= static_cast<int>(m_campaignData.missions.size())) {
        ImGui::TextDisabled("Add or select a mission to link a scene and assign mission-specific entities.");
        ImGui::EndChild();
        ImGui::End();
        return;
    }

    auto& m = m_campaignData.missions[static_cast<size_t>(m_selectedCampaignMissionIdx)];
    char idBuf[64] = {}, nameBuf[128] = {}, subBuf[192] = {};
    std::strncpy(idBuf, m.id.c_str(), sizeof(idBuf) - 1);
    std::strncpy(nameBuf, m.name.c_str(), sizeof(nameBuf) - 1);
    std::strncpy(subBuf, m.subtitle.c_str(), sizeof(subBuf) - 1);
    if (ImGui::InputText("Mission ID", idBuf, sizeof(idBuf))) m.id = idBuf;
    if (ImGui::InputText("Display Name", nameBuf, sizeof(nameBuf))) m.name = nameBuf;
    if (ImGui::InputText("Briefing Subtitle", subBuf, sizeof(subBuf))) m.subtitle = subBuf;

    // Linked Scene picker from project.fpsproj.json
    const char* curScene = m.linkedSceneName.empty() ? "<Select Scene>" : m.linkedSceneName.c_str();
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::BeginCombo("Linked Scene", curScene)) {
        for (const auto& sc : m_project.scenes) {
            if (ImGui::Selectable(sc.name.c_str(), m.linkedSceneName == sc.name)) {
                m.linkedSceneName = sc.name;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Open Linked Scene")) {
        for (int si = 0; si < static_cast<int>(m_project.scenes.size()); ++si) {
            if (m_project.scenes[static_cast<size_t>(si)].name == m.linkedSceneName) {
                if (m_missionPreviewActive) {
                    fps::gameplay::CampaignDataManager::RestoreLevelState(m_level, m_missionPreviewRestore);
                    m_missionPreviewActive = false;
                }
                OpenSceneByIndex(si);
                break;
            }
        }
    }

    const bool isSceneLoaded = (m_projectOpen && m_activeSceneIndex >= 0 &&
                                m_activeSceneIndex < static_cast<int>(m_project.scenes.size()) &&
                                m_project.scenes[static_cast<size_t>(m_activeSceneIndex)].name == m.linkedSceneName);
    if (!isSceneLoaded && !m.linkedSceneName.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f),
                           "Open '%s' to pick spawn points, cutscenes, and entities from this scene.", m.linkedSceneName.c_str());
    }

    ImGui::SetNextItemWidth(110.0f);
    ImGui::DragFloat("Par Time (s)", &m.parTimeSec, 1.0f, 10.0f, 900.0f, "%.0f");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f);
    ImGui::DragInt("Req. Stars", &m.requiredStars, 0.2f, 0, 30);

    ImGui::Checkbox("Override Scene Game Mode", &m.overrideGameMode);
    if (m.overrideGameMode) {
        const char* gmNames[] = {"FiringRange", "CoopWaves", "TeamDeathmatch", "FreeForAll", "Domination", "Campaign"};
        int gmIdx = static_cast<int>(m.gameMode.type);
        if (ImGui::Combo("Mission Mode", &gmIdx, gmNames, 6)) {
            m.gameMode.type = static_cast<fps::gameplay::GameModeType>(gmIdx);
        }
    }

    ImGui::Separator();

    // Scene-specific entity pickers (PlayerSpawn, LevelEnd, Intro Cutscene, On-Start Action List)
    auto entityComboByType = [&](const char* label, uint32_t& targetId, fps::scene::EntityType filterType) {
        std::string cur = (targetId == 0) ? "<Scene Default>" : ("#" + std::to_string(targetId));
        if (const auto* fe = m_level.FindEntityById(targetId)) cur = fe->name + " (#" + std::to_string(fe->id) + ")";
        if (ImGui::BeginCombo(label, cur.c_str())) {
            if (ImGui::Selectable("<Scene Default>", targetId == 0)) targetId = 0;
            for (const auto& e : m_level.entities) {
                if (e.type != filterType) continue;
                char eb[128];
                std::snprintf(eb, sizeof(eb), "%s (#%u)##cm_%s_%u", e.name.c_str(), e.id, label, e.id);
                if (ImGui::Selectable(eb, targetId == e.id)) targetId = e.id;
            }
            ImGui::EndCombo();
        }
    };
    entityComboByType("Player Spawn", m.playerSpawnEntityId, fps::scene::EntityType::PlayerSpawn);
    entityComboByType("Extraction (LevelEnd)", m.levelEndEntityId, fps::scene::EntityType::LevelEnd);

    {
        const char* csCur = "<Scene Default>";
        for (const auto& cs : m_level.cutscenes) {
            if (cs.id == m.introCutsceneId) { csCur = cs.name.c_str(); break; }
        }
        if (ImGui::BeginCombo("Intro Cutscene", csCur)) {
            if (ImGui::Selectable("<Scene Default>", m.introCutsceneId == 0)) m.introCutsceneId = 0;
            for (const auto& cs : m_level.cutscenes) {
                char cb[128];
                std::snprintf(cb, sizeof(cb), "%s (#%u)##cmcs%u", cs.name.c_str(), cs.id, cs.id);
                if (ImGui::Selectable(cb, m.introCutsceneId == cs.id)) m.introCutsceneId = cs.id;
            }
            ImGui::EndCombo();
        }
    }
    {
        const char* alCur = "<None>";
        for (const auto& al : m_level.actionLists) {
            if (al.id == m.onStartActionListId) { alCur = al.name.c_str(); break; }
        }
        if (ImGui::BeginCombo("On-Start Action List", alCur)) {
            if (ImGui::Selectable("<None>", m.onStartActionListId == 0)) m.onStartActionListId = 0;
            for (const auto& al : m_level.actionLists) {
                char ab[128];
                std::snprintf(ab, sizeof(ab), "%s (#%u)##cmal%u", al.name.c_str(), al.id, al.id);
                if (ImGui::Selectable(ab, m.onStartActionListId == al.id)) m.onStartActionListId = al.id;
            }
            ImGui::EndCombo();
        }
    }

    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.56f, 0.28f, 1.0f));
    if (ImGui::Button("Play This Mission (PIE)")) {
        EnterPieForMission(m_selectedCampaignMissionIdx);
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::Button("Preview Mission Isolation in Viewport")) {
        if (!m_missionPreviewActive) {
            m_missionPreviewRestore = fps::gameplay::CampaignDataManager::CaptureRestoreState(m_level);
            m_missionPreviewActive = true;
        } else {
            fps::gameplay::CampaignDataManager::RestoreLevelState(m_level, m_missionPreviewRestore);
        }
        m_campaignData.ApplyMissionToLevel(m, m_level);
        SetStatus("Previewing mission isolation: " + m.name + " (click 'Restore All Scene Entities' before editing others)");
    }

    // Mission-Specific Entities list (multi-select add from viewport/hierarchy!)
    ImGui::Separator();
    ImGui::Text("Mission Entities (%zu) — Enabled ONLY in this mission:", m.missionEntityIds.size());
    if (ImGui::SmallButton("+ Add Selected Entities")) {
        auto addId = [&](uint32_t eid) {
            if (eid != 0 && std::find(m.missionEntityIds.begin(), m.missionEntityIds.end(), eid) == m.missionEntityIds.end()) {
                m.missionEntityIds.push_back(eid);
            }
        };
        for (uint32_t sid : m_selectedEntityIds) addId(sid);
        addId(m_selectedEntityId);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear##clearAct")) m.missionEntityIds.clear();

    int remAct = -1;
    for (int i = 0; i < static_cast<int>(m.missionEntityIds.size()); ++i) {
        const uint32_t eid = m.missionEntityIds[static_cast<size_t>(i)];
        const auto* fe = m_level.FindEntityById(eid);
        ImGui::PushID(10000 + i);
        if (ImGui::SmallButton("X")) remAct = i;
        ImGui::SameLine();
        char elbl[160];
        if (fe) std::snprintf(elbl, sizeof(elbl), "%s [%s] (#%u)", fe->name.c_str(), fps::scene::GetEntityTypeName(fe->type), eid);
        else    std::snprintf(elbl, sizeof(elbl), "Entity #%u", eid);
        if (ImGui::Selectable(elbl, m_selectedEntityId == eid)) {
            m_selectedEntityId = eid;
            m_selectedEntityIds = {eid};
        }
        ImGui::PopID();
    }
    if (remAct >= 0) m.missionEntityIds.erase(m.missionEntityIds.begin() + remAct);

    // Explicitly Disabled Entities list
    ImGui::Separator();
    ImGui::Text("Disabled Entities (%zu) — Hidden/blocked in this mission:", m.disableEntityIds.size());
    if (ImGui::SmallButton("+ Disable Selected Entities")) {
        auto addDis = [&](uint32_t eid) {
            if (eid != 0 && std::find(m.disableEntityIds.begin(), m.disableEntityIds.end(), eid) == m.disableEntityIds.end()) {
                m.disableEntityIds.push_back(eid);
            }
        };
        for (uint32_t sid : m_selectedEntityIds) addDis(sid);
        addDis(m_selectedEntityId);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear##clearDis")) m.disableEntityIds.clear();

    int remDis = -1;
    for (int i = 0; i < static_cast<int>(m.disableEntityIds.size()); ++i) {
        const uint32_t eid = m.disableEntityIds[static_cast<size_t>(i)];
        const auto* fe = m_level.FindEntityById(eid);
        ImGui::PushID(20000 + i);
        if (ImGui::SmallButton("X")) remDis = i;
        ImGui::SameLine();
        char elbl[160];
        if (fe) std::snprintf(elbl, sizeof(elbl), "%s [%s] (#%u)", fe->name.c_str(), fps::scene::GetEntityTypeName(fe->type), eid);
        else    std::snprintf(elbl, sizeof(elbl), "Entity #%u", eid);
        if (ImGui::Selectable(elbl, m_selectedEntityId == eid)) {
            m_selectedEntityId = eid;
            m_selectedEntityIds = {eid};
        }
        ImGui::PopID();
    }
    if (remDis >= 0) m.disableEntityIds.erase(m.disableEntityIds.begin() + remDis);

    ImGui::EndChild();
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
                PushUndoEntry(CaptureEntityListUndo("Spawn 3D Model"));
                fps::scene::LevelEntity e;
                e.id = m_level.AllocateEntityId();
                e.name = sel.name;
                e.type = fps::scene::EntityType::StaticMesh;
                e.modelPath = sel.relPath;
                e.position = ComputeSpawnPositionOnSurface(fps::scene::EntityType::Empty, {1.0f, 1.0f, 1.0f}, 5.0f);
                m_level.entities.push_back(e);
                SnapEntityToGround(m_level.entities.back());
                SelectEntity(e.id, true);
                SetStatus("Spawned model entity on surface: " + sel.relPath);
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
                SaveActiveScene();
                FPS_LOG_INFO("[BlenderImport] Importing '%s' from Asset Browser...", sel.relPath.c_str());
                fps::core::FlushLogFile();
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
                    if (!m_level.bakedLightmapPages.empty()) {
                        m_scene.UploadBakedLightmapPages(m_level.bakedLightmapPages);
                    } else if (m_level.bakedLightmapSize > 0 && !m_level.bakedLightmapRGBA.empty()) {
                        m_scene.UploadBakedLightmap(static_cast<int>(m_level.bakedLightmapSize),
                                                    static_cast<int>(m_level.bakedLightmapSize),
                                                    m_level.bakedLightmapRGBA.data());
                    }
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

    ImGui::TextDisabled("Lighting, shadows & lightmap baking are in Window -> Environment & Skybox.");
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

bool EditorApp::IsEntitySelected(uint32_t entityId) const {
    if (entityId == 0) return false;
    if (m_selectedEntityId == entityId) return true;
    return std::find(m_selectedEntityIds.begin(), m_selectedEntityIds.end(), entityId) != m_selectedEntityIds.end();
}

void EditorApp::SelectEntity(uint32_t entityId, bool scrollHierarchy) {
    m_selectedEntityId = entityId;
    m_selectedEntityIds.clear();
    if (entityId != 0) {
        m_selectedEntityIds.push_back(entityId);
    }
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

void EditorApp::AddToSelection(uint32_t entityId, bool scrollHierarchy) {
    if (entityId == 0) return;
    if (std::find(m_selectedEntityIds.begin(), m_selectedEntityIds.end(), entityId) == m_selectedEntityIds.end()) {
        m_selectedEntityIds.push_back(entityId);
    }
    m_selectedEntityId = entityId;
    m_selectedModelNodeIndex = -1;
    if (scrollHierarchy) {
        m_scrollHierarchyToSelected = true;
    }
}

void EditorApp::ToggleSelection(uint32_t entityId, bool scrollHierarchy) {
    if (entityId == 0) return;
    auto it = std::find(m_selectedEntityIds.begin(), m_selectedEntityIds.end(), entityId);
    if (it != m_selectedEntityIds.end()) {
        m_selectedEntityIds.erase(it);
        if (m_selectedEntityId == entityId) {
            m_selectedEntityId = m_selectedEntityIds.empty() ? 0 : m_selectedEntityIds.back();
        }
    } else {
        m_selectedEntityIds.push_back(entityId);
        m_selectedEntityId = entityId;
    }
    m_selectedModelNodeIndex = -1;
    if (scrollHierarchy && m_selectedEntityId != 0) {
        m_scrollHierarchyToSelected = true;
    }
}

uint32_t EditorApp::DuplicateEntityRecursive(uint32_t entityId, const glm::vec3& rootOffset) {
    if (entityId == 0) return 0;

    // Collect root + all descendants in parent-before-child BFS order
    std::vector<uint32_t> order;
    order.push_back(entityId);
    for (size_t qi = 0; qi < order.size(); ++qi) {
        const uint32_t curParent = order[qi];
        for (const auto& item : m_level.entities) {
            if (item.parentId == curParent) {
                if (std::find(order.begin(), order.end(), item.id) == order.end()) {
                    order.push_back(item.id);
                }
            }
        }
    }

    // Allocate new unique IDs and build old -> new map
    std::unordered_map<uint32_t, uint32_t> idMap;
    uint32_t nextId = m_level.AllocateEntityId();
    for (uint32_t oldId : order) {
        idMap[oldId] = nextId++;
    }

    // Snapshot originals before pushing (avoids vector reallocation invalidation)
    std::vector<fps::scene::LevelEntity> copies;
    copies.reserve(order.size());
    for (uint32_t oldId : order) {
        const auto* orig = m_level.FindEntityById(oldId);
        if (!orig) continue;
        fps::scene::LevelEntity c = *orig;
        c.id = idMap[oldId];
        if (oldId == entityId) {
            c.name += "_copy";
            c.position += rootOffset;
        } else {
            auto pit = idMap.find(orig->parentId);
            if (pit != idMap.end()) {
                c.parentId = pit->second;
            }
        }
        copies.push_back(std::move(c));
    }

    const uint32_t newRootId = copies.empty() ? 0 : copies[0].id;
    for (auto& c : copies) {
        m_level.entities.push_back(std::move(c));
    }
    return newRootId;
}

void EditorApp::RenderSelectionMeshOutline() {
    if (!m_outlineShader.IsValid() || m_viewportWidth <= 0 || m_viewportHeight <= 0) return;
    const auto* e = FindSelectedEntity();
    if (!e || !m_level.IsEntityEffectivelyEnabled(*e) || e->colliderOnly) return;

    const bool hasModel = !e->modelPath.empty();
    const bool isPrimitiveMesh = !hasModel && (e->type == fps::scene::EntityType::StaticMesh || e->type == fps::scene::EntityType::AmmoPickup);
    if (!hasModel && !isPrimitiveMesh) return;

    struct OutlineDraw {
        const fps::renderer::SkinnedMesh* skinnedMesh = nullptr;
        const fps::renderer::Mesh* staticMesh = nullptr;
        glm::mat4 model{1.0f};
        bool useBones = false;
    };

    std::vector<OutlineDraw> draws;
    const glm::mat4 entityWorld = m_level.ComputeEntityWorldMatrix(*e);
    const glm::mat4* bonePtr = nullptr;
    int boneCount = 0;

    if (isPrimitiveMesh) {
        draws.push_back({nullptr, &m_outlineBoxMesh, entityWorld, false});
    } else if (const auto* mdl = m_models.GetOrLoad(e->modelPath, e->modelTexturePath)) {
        const auto& subs = mdl->GetSubMeshes();
        if (mdl->HasSkinning()) {
            if (auto* anim = m_models.GetAnimator(e->id)) {
                bonePtr = anim->GetFinalBoneMatrices().data();
                boneCount = anim->GetBoneCount();
            }
        }
        const bool hasBones = (bonePtr != nullptr && boneCount > 0);

        if (e->modelSubMeshIndex >= 0 && e->modelSubMeshIndex < static_cast<int>(subs.size())) {
            const auto& sub = subs[e->modelSubMeshIndex];
            if (!e->IsMaterialSlotDeleted(sub.materialSlotIndex)) {
                draws.push_back({&sub.mesh, nullptr, entityWorld, hasBones && sub.isSkinned});
            }
        } else {
            const auto& nodes = mdl->GetNodes();
            if (nodes.empty()) {
                for (const auto& sub : subs) {
                    if (!e->IsMaterialSlotDeleted(sub.materialSlotIndex)) {
                        draws.push_back({&sub.mesh, nullptr, entityWorld, hasBones && sub.isSkinned});
                    }
                }
            } else {
                std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                std::vector<uint8_t> nodeVis(nodes.size(), 1);
                for (size_t ni = 0; ni < nodes.size(); ++ni) {
                    const auto& nd = nodes[ni];
                    const auto* ov = e->FindNodeOverride(static_cast<int>(ni));
                    const bool parentVis = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? (nodeVis[nd.parentIndex] != 0) : true;
                    const bool effVis = parentVis && (ov ? ov->visible : true);
                    nodeVis[ni] = effVis ? 1 : 0;

                    glm::mat4 local = nd.localMatrix;
                    if (ov) {
                        glm::mat4 delta(1.0f);
                        delta = glm::translate(delta, ov->positionOffset);
                        delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.y), {0.0f, 1.0f, 0.0f});
                        delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.x), {1.0f, 0.0f, 0.0f});
                        delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.z), {0.0f, 0.0f, 1.0f});
                        delta = glm::scale(delta, ov->scaleMultiplier);
                        local = local * delta;
                    }
                    const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? nodeWorld[nd.parentIndex] : entityWorld;
                    nodeWorld[ni] = pMat * local;

                    if (!effVis || nd.subMeshIndices.empty()) continue;
                    if (nd.isColliderNode && !m_showColliders) continue;
                    if (m_selectedModelNodeIndex >= 0 && static_cast<int>(ni) != m_selectedModelNodeIndex) continue;

                    for (int subIdx : nd.subMeshIndices) {
                        if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
                        const auto& sub = subs[subIdx];
                        if (!nd.isColliderNode && e->IsMaterialSlotDeleted(sub.materialSlotIndex)) continue;
                        const bool skinned = hasBones && sub.isSkinned;
                        draws.push_back({&sub.mesh, nullptr, skinned ? entityWorld : nodeWorld[ni], skinned});
                    }
                }
            }
        }
    }

    if (draws.empty()) return;

    const glm::mat4 viewProj = m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix();
    const glm::vec4 outlineColor = (m_selectedModelNodeIndex >= 0)
        ? glm::vec4{1.0f, 0.88f, 0.22f, 1.0f}
        : glm::vec4{1.0f, 0.68f, 0.14f, 1.0f};

    m_outlineShader.Bind();
    m_outlineShader.SetMat4(m_uOutViewProj, viewProj);
    m_outlineShader.SetVec4(m_uOutColor, outlineColor);
    if (bonePtr && boneCount > 0 && m_uOutBones >= 0) {
        const int uploadCount = std::min(boneCount, fps::assets::kMaxBones);
        glUniformMatrix4fv(m_uOutBones, uploadCount, GL_FALSE, glm::value_ptr(bonePtr[0]));
    }

    auto submitAll = [&](const glm::vec2& ndcOffset) {
        m_outlineShader.SetVec4(m_uOutOffset, {ndcOffset.x, ndcOffset.y, 0.0f, 0.0f});
        for (const auto& d : draws) {
            m_outlineShader.SetMat4(m_uOutModel, d.model);
            m_outlineShader.SetFloat(m_uOutUseBones, d.useBones ? 1.0f : 0.0f);
            if (d.skinnedMesh) {
                d.skinnedMesh->Draw();
            } else if (d.staticMesh) {
                d.staticMesh->Draw();
            }
        }
    };

    // Pass 1: Write exact mesh silhouette into stencil buffer (stencil = 1)
    glEnable(GL_STENCIL_TEST);
    glClearStencil(0);
    glStencilMask(0xFF);
    glClear(GL_STENCIL_BUFFER_BIT);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDepthMask(GL_FALSE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    submitAll({0.0f, 0.0f});

    // Pass 2: Draw constant-pixel-width silhouette outline where stencil != 1
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_NOTEQUAL, 1, 0xFF);
    glStencilMask(0x00);

    const float px = 2.5f;
    const float ox = (px * 2.0f) / static_cast<float>(std::max(m_viewportWidth, 1));
    const float oy = (px * 2.0f) / static_cast<float>(std::max(m_viewportHeight, 1));
    static constexpr float kDirs[8][2] = {
        { 1.0f,  0.0f}, {-1.0f,  0.0f}, { 0.0f,  1.0f}, { 0.0f, -1.0f},
        { 0.7071f,  0.7071f}, {-0.7071f,  0.7071f}, { 0.7071f, -0.7071f}, {-0.7071f, -0.7071f}
    };
    for (int i = 0; i < 8; ++i) {
        submitAll({kDirs[i][0] * ox, kDirs[i][1] * oy});
    }

    // Restore GL state cleanly
    glStencilMask(0xFF);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

void EditorApp::DrawViewportColliderWireframes(const ImVec2& imgPos, const ImVec2& imgSize) {
    if (imgSize.x <= 1.0f || imgSize.y <= 1.0f || m_selectedEntityId == 0) return;

    // Only visualize colliders for the currently selected entity OR its descendants (when a parent is selected)
    auto isSelectedOrDescendant = [&](const fps::scene::LevelEntity& ent) -> bool {
        if (ent.id == m_selectedEntityId) return true;
        uint32_t cur = ent.parentId;
        for (int guard = 0; cur != 0 && guard < 32; ++guard) {
            if (cur == m_selectedEntityId) return true;
            const auto* p = m_level.FindEntityById(cur);
            if (!p) break;
            cur = p->parentId;
        }
        return false;
    };

    const glm::mat4 viewProj = m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(imgPos, ImVec2(imgPos.x + imgSize.x, imgPos.y + imgSize.y), true);

    auto projectPoint = [&](const glm::vec3& worldPt, ImVec2& outScreen) -> bool {
        const glm::vec4 clip = viewProj * glm::vec4(worldPt, 1.0f);
        if (clip.w <= 0.02f) return false;
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        outScreen = ImVec2(
            imgPos.x + (ndc.x * 0.5f + 0.5f) * imgSize.x,
            imgPos.y + (0.5f - ndc.y * 0.5f) * imgSize.y);
        return true;
    };

    auto drawOrientedBoxEdges = [&](const glm::mat4& worldMat, const glm::vec3& bMin, const glm::vec3& bMax, ImU32 color, float thickness) {
        const glm::vec3 corners[8] = {
            {bMin.x, bMin.y, bMin.z}, {bMax.x, bMin.y, bMin.z},
            {bMax.x, bMax.y, bMin.z}, {bMin.x, bMax.y, bMin.z},
            {bMin.x, bMin.y, bMax.z}, {bMax.x, bMin.y, bMax.z},
            {bMax.x, bMax.y, bMax.z}, {bMin.x, bMax.y, bMax.z}
        };
        ImVec2 screen[8];
        bool valid[8];
        for (int i = 0; i < 8; ++i) {
            valid[i] = projectPoint(glm::vec3(worldMat * glm::vec4(corners[i], 1.0f)), screen[i]);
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
                dl->AddLine(screen[a], screen[b], color, thickness);
            }
        }
    };

    auto drawSubMeshWireframe = [&](const glm::mat4& worldMat, const fps::renderer::GpuSubMesh& sub, bool isBox, bool isSelected) {
        const ImU32 col = isSelected ? IM_COL32(150, 255, 160, 255) : IM_COL32(95, 235, 115, 210);
        const float thick = isSelected ? 2.2f : 1.35f;
        if (isBox || sub.collisionPositions.empty() || sub.collisionIndices.size() > 600) {
            drawOrientedBoxEdges(worldMat, sub.aabbMin, sub.aabbMax, col, thick);
            return;
        }
        // Lightweight triangle-edge wireframe for simple UCX/COL convex/mesh colliders
        const size_t posCount = sub.collisionPositions.size();
        for (size_t i = 0; i + 2 < sub.collisionIndices.size(); i += 3) {
            const uint32_t i0 = sub.collisionIndices[i];
            const uint32_t i1 = sub.collisionIndices[i + 1];
            const uint32_t i2 = sub.collisionIndices[i + 2];
            if (i0 >= posCount || i1 >= posCount || i2 >= posCount) continue;
            ImVec2 s0, s1, s2;
            const bool v0 = projectPoint(glm::vec3(worldMat * glm::vec4(sub.collisionPositions[i0], 1.0f)), s0);
            const bool v1 = projectPoint(glm::vec3(worldMat * glm::vec4(sub.collisionPositions[i1], 1.0f)), s1);
            const bool v2 = projectPoint(glm::vec3(worldMat * glm::vec4(sub.collisionPositions[i2], 1.0f)), s2);
            if (v0 && v1) dl->AddLine(s0, s1, col, thick);
            if (v1 && v2) dl->AddLine(s1, s2, col, thick);
            if (v2 && v0) dl->AddLine(s2, s0, col, thick);
        }
    };

    for (const auto& e : m_level.entities) {
        if (!m_level.IsEntityEffectivelyEnabled(e)) continue;
        if (e.type != fps::scene::EntityType::StaticMesh) continue;
        if (!isSelectedOrDescendant(e)) continue;

        const bool isSelected = (e.id == m_selectedEntityId);
        const glm::mat4 world = m_level.ComputeEntityWorldMatrix(e);

        if (e.modelPath.empty()) {
            if (e.colliderOnly || e.colliderMode == fps::scene::ColliderMode::Box) {
                const ImU32 col = isSelected ? IM_COL32(150, 255, 160, 255) : IM_COL32(95, 235, 115, 210);
                drawOrientedBoxEdges(world, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, col, isSelected ? 2.2f : 1.35f);
            }
            continue;
        }

        const auto* mdl = m_models.GetOrLoad(e.modelPath, e.modelTexturePath);
        if (!mdl) continue;
        const auto& subs = mdl->GetSubMeshes();

        if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size())) {
            if (e.colliderOnly || e.colliderMode == fps::scene::ColliderMode::Box) {
                const bool isBox = (e.colliderMode == fps::scene::ColliderMode::Box);
                drawSubMeshWireframe(world, subs[e.modelSubMeshIndex], isBox, isSelected);
            }
        } else {
            const auto& nodes = mdl->GetNodes();
            if (nodes.empty()) {
                if (e.colliderOnly || e.colliderMode == fps::scene::ColliderMode::Box) {
                    const bool isBox = (e.colliderMode == fps::scene::ColliderMode::Box);
                    for (const auto& sub : subs) {
                        drawSubMeshWireframe(world, sub, isBox, isSelected);
                    }
                }
            } else {
                std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                std::vector<uint8_t> nodeVis(nodes.size(), 1);
                for (size_t ni = 0; ni < nodes.size(); ++ni) {
                    const auto& nd = nodes[ni];
                    const auto* ov = e.FindNodeOverride(static_cast<int>(ni));
                    const bool parentVis = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? (nodeVis[nd.parentIndex] != 0) : true;
                    const bool effVis = parentVis && (ov ? ov->visible : true);
                    nodeVis[ni] = effVis ? 1 : 0;

                    glm::mat4 local = nd.localMatrix;
                    if (ov) {
                        glm::mat4 delta(1.0f);
                        delta = glm::translate(delta, ov->positionOffset);
                        delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.y), {0.0f, 1.0f, 0.0f});
                        delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.x), {1.0f, 0.0f, 0.0f});
                        delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.z), {0.0f, 0.0f, 1.0f});
                        delta = glm::scale(delta, ov->scaleMultiplier);
                        local = local * delta;
                    }
                    const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? nodeWorld[nd.parentIndex] : world;
                    nodeWorld[ni] = pMat * local;

                    if (!effVis || nd.subMeshIndices.empty()) continue;
                    const bool drawNodeCol = nd.isColliderNode || e.colliderOnly || (isSelected && e.colliderMode == fps::scene::ColliderMode::Box);
                    if (!drawNodeCol) continue;

                    const bool isBox = nd.isBoxColliderNode || (e.colliderMode == fps::scene::ColliderMode::Box);
                    for (int subIdx : nd.subMeshIndices) {
                        if (subIdx >= 0 && subIdx < static_cast<int>(subs.size())) {
                            drawSubMeshWireframe(nodeWorld[ni], subs[subIdx], isBox, isSelected);
                        }
                    }
                }
            }
        }
    }

    dl->PopClipRect();
}

void EditorApp::DrawViewportSelectionOutline(const ImVec2& imgPos, const ImVec2& imgSize) {
    const auto* e = FindSelectedEntity();
    if (!e || imgSize.x <= 1.0f || imgSize.y <= 1.0f) return;

    // 3D meshes (StaticMesh, AmmoPickup, and any entity with a modelPath) are outlined with a GPU stencil mesh silhouette!
    if (!e->modelPath.empty() ||
        e->type == fps::scene::EntityType::StaticMesh ||
        e->type == fps::scene::EntityType::AmmoPickup) {
        return;
    }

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
    } else {
        if (e->type == fps::scene::EntityType::PlayerSpawn || e->type == fps::scene::EntityType::EnemySpawn) {
            world = glm::translate(world, glm::vec3{0.0f, 0.5f, 0.0f});
        }
        drawOrientedBox(world, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}, outlineCol, 2.2f);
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
    const glm::vec3 camPos = m_editorCamera.GetPosition();

    // Broad-phase AABB test (allowInside=true lets rays starting inside a room/parent AABB still test inner triangles!)
    auto rayIntersectsBoxLocal = [](const glm::vec3& orig, const glm::vec3& dir,
                                    const glm::vec3& bMin, const glm::vec3& bMax,
                                    bool allowInside, float& outT) -> bool {
        float tMin = 0.0f;
        float tMax = 1e6f;
        for (int axis = 0; axis < 3; ++axis) {
            const float o = orig[axis];
            const float d = dir[axis];
            if (std::abs(d) < 1e-7f) {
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
        if (allowInside && tMax > 0.001f) {
            outT = 0.0f;
            return true;
        }
        return false;
    };

    auto testMatrixBox = [&](const glm::mat4& worldMat, const glm::vec3& bMin, const glm::vec3& bMax, float& outWorldDist) -> bool {
        if (std::abs(glm::determinant(worldMat)) < 1e-8f) return false;
        const glm::mat4 invM = glm::inverse(worldMat);
        const glm::vec3 localOrig = glm::vec3(invM * glm::vec4(rayOrigin, 1.0f));
        const glm::vec3 localDir  = glm::vec3(invM * glm::vec4(rayDir, 0.0f));
        float localT = 0.0f;
        if (!rayIntersectsBoxLocal(localOrig, localDir, bMin, bMax, false, localT)) return false;
        const glm::vec3 hitWorld = glm::vec3(worldMat * glm::vec4(localOrig + localDir * localT, 1.0f));
        outWorldDist = glm::length(hitWorld - rayOrigin);
        return true;
    };

    // Exact ray-triangle picking (Moller-Trumbore) for custom meshes so child objects inside/near parent AABBs are always clickable!
    auto testSubMeshExact = [&](const glm::mat4& worldMat, const fps::renderer::GpuSubMesh& sub, float& outWorldDist) -> bool {
        if (std::abs(glm::determinant(worldMat)) < 1e-8f) return false;
        const glm::mat4 invM = glm::inverse(worldMat);
        const glm::vec3 localOrig = glm::vec3(invM * glm::vec4(rayOrigin, 1.0f));
        const glm::vec3 localDir  = glm::vec3(invM * glm::vec4(rayDir, 0.0f));
        const float dirLen = glm::length(localDir);
        if (dirLen < 1e-7f) return false;

        // Broad-phase AABB (allow ray origin inside AABB so indoor/parent-enclosed children are never skipped!)
        float boxT = 0.0f;
        if (!rayIntersectsBoxLocal(localOrig, localDir, sub.aabbMin, sub.aabbMax, true, boxT)) {
            return false;
        }

        if (sub.collisionPositions.empty() || sub.collisionIndices.size() < 3) {
            if (boxT <= 0.001f) return false;
            const glm::vec3 hitWorld = glm::vec3(worldMat * glm::vec4(localOrig + localDir * boxT, 1.0f));
            outWorldDist = glm::length(hitWorld - rayOrigin);
            return true;
        }

        float bestLocalT = 1e9f;
        bool hitAny = false;
        const size_t idxCount = sub.collisionIndices.size();
        const size_t posCount = sub.collisionPositions.size();
        for (size_t i = 0; i + 2 < idxCount; i += 3) {
            const uint32_t i0 = sub.collisionIndices[i];
            const uint32_t i1 = sub.collisionIndices[i + 1];
            const uint32_t i2 = sub.collisionIndices[i + 2];
            if (i0 >= posCount || i1 >= posCount || i2 >= posCount) continue;

            const glm::vec3& v0 = sub.collisionPositions[i0];
            const glm::vec3& v1 = sub.collisionPositions[i1];
            const glm::vec3& v2 = sub.collisionPositions[i2];

            const glm::vec3 e1 = v1 - v0;
            const glm::vec3 e2 = v2 - v0;
            const glm::vec3 pvec = glm::cross(localDir, e2);
            const float det = glm::dot(e1, pvec);
            if (std::abs(det) < 1e-8f) continue;

            const float invDet = 1.0f / det;
            const glm::vec3 tvec = localOrig - v0;
            const float bu = glm::dot(tvec, pvec) * invDet;
            if (bu < 0.0f || bu > 1.0f) continue;

            const glm::vec3 qvec = glm::cross(tvec, e1);
            const float bv = glm::dot(localDir, qvec) * invDet;
            if (bv < 0.0f || bu + bv > 1.0f) continue;

            const float t = glm::dot(e2, qvec) * invDet;
            if (t > 0.001f && t < bestLocalT) {
                bestLocalT = t;
                hitAny = true;
            }
        }
        if (!hitAny) return false;
        const glm::vec3 hitWorld = glm::vec3(worldMat * glm::vec4(localOrig + localDir * bestLocalT, 1.0f));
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
                world = glm::translate(world, glm::vec3{0.0f, 0.5f, 0.0f});
            } else if (e.type == fps::scene::EntityType::Light) {
                const glm::vec3 worldPos = glm::vec3(world[3]);
                world = glm::scale(glm::translate(glm::mat4(1.0f), worldPos), glm::vec3{0.35f});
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
                if (!e.colliderOnly && e.IsMaterialSlotDeleted(sub.materialSlotIndex)) continue;

                // Match ModelManager LOD visibility so hidden LOD child meshes don't intercept clicks
                if (m_enableLodPreview) {
                    float effLodMin = e.lodMinDist;
                    float effLodMax = e.lodMaxDist;
                    const fps::scene::LevelEntity* lodContainer = (e.lodMaxDist > 0.0f) ? &e : nullptr;
                    if (effLodMax <= 0.0f && e.parentId != 0) {
                        uint32_t curId = e.parentId;
                        for (int guard = 0; curId != 0 && guard < 16; ++guard) {
                            const fps::scene::LevelEntity* p = m_level.FindEntityById(curId);
                            if (!p) break;
                            if (p->lodMaxDist > 0.0f) {
                                effLodMin = p->lodMinDist;
                                effLodMax = p->lodMaxDist;
                                lodContainer = p;
                                break;
                            }
                            curId = p->parentId;
                        }
                    }
                    if (effLodMax > 0.0f) {
                        glm::vec3 lodPivot = glm::vec3(world * glm::vec4((sub.aabbMin + sub.aabbMax) * 0.5f, 1.0f));
                        const fps::scene::LevelEntity* anchor = (lodContainer && lodContainer != &e)
                            ? lodContainer
                            : (e.parentId != 0 ? m_level.FindEntityById(e.parentId) : nullptr);
                        if (anchor && anchor->lodLevel >= 0 && anchor->parentId != 0) {
                            if (const fps::scene::LevelEntity* groupRoot = m_level.FindEntityById(anchor->parentId)) {
                                if (groupRoot->parentId != 0) anchor = groupRoot;
                            }
                        }
                        if (anchor && anchor->parentId != 0) {
                            lodPivot = glm::vec3(m_level.ComputeEntityWorldMatrix(*anchor)[3]);
                        }
                        const float lodDist = glm::length(lodPivot - camPos);
                        if (lodDist < effLodMin || lodDist >= effLodMax) continue;
                    }
                }

                float dist = 0.0f;
                if (testSubMeshExact(world, sub, dist) && dist < bestDist) {
                    bestDist = dist;
                    bestEntityId = e.id;
                }
            } else {
                const auto& nodes = mdl->GetNodes();
                if (nodes.empty()) {
                    for (const auto& sub : subs) {
                        if (!e.colliderOnly && e.IsMaterialSlotDeleted(sub.materialSlotIndex)) continue;
                        float dist = 0.0f;
                        if (testSubMeshExact(world, sub, dist) && dist < bestDist) {
                            bestDist = dist;
                            bestEntityId = e.id;
                        }
                    }
                } else {
                    std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                    std::vector<uint8_t> nodeVis(nodes.size(), 1);
                    for (size_t ni = 0; ni < nodes.size(); ++ni) {
                        const auto& nd = nodes[ni];
                        const auto* ov = e.FindNodeOverride(static_cast<int>(ni));
                        const bool parentVis = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                            ? (nodeVis[nd.parentIndex] != 0) : true;
                        const bool effVis = parentVis && (ov ? ov->visible : true);
                        nodeVis[ni] = effVis ? 1 : 0;

                        glm::mat4 local = nd.localMatrix;
                        if (ov) {
                            glm::mat4 delta(1.0f);
                            delta = glm::translate(delta, ov->positionOffset);
                            delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.y), {0.0f, 1.0f, 0.0f});
                            delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.x), {1.0f, 0.0f, 0.0f});
                            delta = glm::rotate(delta, glm::radians(ov->rotationOffsetDeg.z), {0.0f, 0.0f, 1.0f});
                            delta = glm::scale(delta, ov->scaleMultiplier);
                            local = local * delta;
                        }
                        const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                            ? nodeWorld[nd.parentIndex] : world;
                        nodeWorld[ni] = pMat * local;

                        if (!effVis) continue;
                        if (nd.isColliderNode && !m_showColliders) continue;
                        for (int subIdx : nd.subMeshIndices) {
                            if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
                            const auto& sub = subs[subIdx];
                            if (!nd.isColliderNode && !e.colliderOnly && e.IsMaterialSlotDeleted(sub.materialSlotIndex)) continue;
                            float dist = 0.0f;
                            const glm::mat4 mat = sub.isSkinned ? world : nodeWorld[ni];
                            if (testSubMeshExact(mat, sub, dist) && dist < bestDist) {
                                bestDist = dist;
                                bestEntityId = e.id;
                            }
                        }
                    }
                }
            }
        }
    }

    const bool ctrlHeld = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
    if (ctrlHeld) {
        if (bestEntityId != 0) {
            ToggleSelection(bestEntityId, true);
        }
    } else if (bestEntityId != 0) {
        SelectEntity(bestEntityId, true);
    } else {
        SelectEntity(0, false);
    }
}

bool EditorApp::RaycastSceneSurface(const glm::vec3& rayOrigin, const glm::vec3& rayDir, float maxDist,
                                    uint32_t ignoreEntityId, glm::vec3& outHitPos) const {
    const float dirLen = glm::length(rayDir);
    if (dirLen < 1e-6f) return false;
    const glm::vec3 dir = rayDir / dirLen;

    auto isDescendantOf = [&](const fps::scene::LevelEntity& cand, uint32_t rootId) -> bool {
        if (rootId == 0) return false;
        if (cand.id == rootId) return true;
        uint32_t cur = cand.parentId;
        for (int g = 0; cur != 0 && g < 32; ++g) {
            if (cur == rootId) return true;
            const auto* p = m_level.FindEntityById(cur);
            cur = p ? p->parentId : 0;
        }
        return false;
    };

    auto rayIntersectsBoxLocal = [](const glm::vec3& orig, const glm::vec3& ldir,
                                    const glm::vec3& bMin, const glm::vec3& bMax,
                                    bool allowInside, float& outT) -> bool {
        float tMin = 0.0f;
        float tMax = 1e6f;
        for (int axis = 0; axis < 3; ++axis) {
            const float o = orig[axis];
            const float d = ldir[axis];
            if (std::abs(d) < 1e-7f) {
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
        if (tMin > 0.001f) { outT = tMin; return true; }
        if (allowInside && tMax > 0.001f) { outT = 0.0f; return true; }
        return false;
    };

    float bestDist = maxDist;
    bool hitAny = false;
    glm::vec3 bestPos{0.0f};

    auto testBox = [&](const glm::mat4& worldMat, const glm::vec3& bMin, const glm::vec3& bMax) {
        if (std::abs(glm::determinant(worldMat)) < 1e-8f) return;
        const glm::mat4 invM = glm::inverse(worldMat);
        const glm::vec3 lOrig = glm::vec3(invM * glm::vec4(rayOrigin, 1.0f));
        const glm::vec3 lDir  = glm::vec3(invM * glm::vec4(dir, 0.0f));
        float lt = 0.0f;
        if (!rayIntersectsBoxLocal(lOrig, lDir, bMin, bMax, false, lt)) return;
        const glm::vec3 hw = glm::vec3(worldMat * glm::vec4(lOrig + lDir * lt, 1.0f));
        const float d = glm::length(hw - rayOrigin);
        if (d > 0.001f && d < bestDist) {
            bestDist = d;
            bestPos = hw;
            hitAny = true;
        }
    };

    auto testSubMesh = [&](const glm::mat4& worldMat, const fps::renderer::GpuSubMesh& sub) {
        if (std::abs(glm::determinant(worldMat)) < 1e-8f) return;
        const glm::mat4 invM = glm::inverse(worldMat);
        const glm::vec3 lOrig = glm::vec3(invM * glm::vec4(rayOrigin, 1.0f));
        const glm::vec3 lDir  = glm::vec3(invM * glm::vec4(dir, 0.0f));
        if (glm::length(lDir) < 1e-7f) return;

        float boxT = 0.0f;
        if (!rayIntersectsBoxLocal(lOrig, lDir, sub.aabbMin, sub.aabbMax, true, boxT)) return;

        if (sub.collisionPositions.empty() || sub.collisionIndices.size() < 3) {
            if (boxT > 0.001f) {
                const glm::vec3 hw = glm::vec3(worldMat * glm::vec4(lOrig + lDir * boxT, 1.0f));
                const float d = glm::length(hw - rayOrigin);
                if (d > 0.001f && d < bestDist) {
                    bestDist = d;
                    bestPos = hw;
                    hitAny = true;
                }
            }
            return;
        }

        const size_t idxCount = sub.collisionIndices.size();
        const size_t posCount = sub.collisionPositions.size();
        float bestLocalT = 1e9f;
        bool hitTri = false;
        for (size_t i = 0; i + 2 < idxCount; i += 3) {
            const uint32_t i0 = sub.collisionIndices[i];
            const uint32_t i1 = sub.collisionIndices[i + 1];
            const uint32_t i2 = sub.collisionIndices[i + 2];
            if (i0 >= posCount || i1 >= posCount || i2 >= posCount) continue;

            const glm::vec3& v0 = sub.collisionPositions[i0];
            const glm::vec3& v1 = sub.collisionPositions[i1];
            const glm::vec3& v2 = sub.collisionPositions[i2];
            const glm::vec3 e1 = v1 - v0;
            const glm::vec3 e2 = v2 - v0;
            const glm::vec3 pvec = glm::cross(lDir, e2);
            const float det = glm::dot(e1, pvec);
            if (std::abs(det) < 1e-8f) continue;

            const float invDet = 1.0f / det;
            const glm::vec3 tvec = lOrig - v0;
            const float bu = glm::dot(tvec, pvec) * invDet;
            if (bu < 0.0f || bu > 1.0f) continue;
            const glm::vec3 qvec = glm::cross(tvec, e1);
            const float bv = glm::dot(lDir, qvec) * invDet;
            if (bv < 0.0f || bu + bv > 1.0f) continue;
            const float t = glm::dot(e2, qvec) * invDet;
            if (t > 0.001f && t < bestLocalT) {
                bestLocalT = t;
                hitTri = true;
            }
        }
        if (hitTri) {
            const glm::vec3 hw = glm::vec3(worldMat * glm::vec4(lOrig + lDir * bestLocalT, 1.0f));
            const float d = glm::length(hw - rayOrigin);
            if (d > 0.001f && d < bestDist) {
                bestDist = d;
                bestPos = hw;
                hitAny = true;
            }
        }
    };

    for (const auto& e : m_level.entities) {
        if (!m_level.IsEntityEffectivelyEnabled(e)) continue;
        if (e.type != fps::scene::EntityType::StaticMesh) continue;
        if (e.colliderMode == fps::scene::ColliderMode::None) continue;
        if (isDescendantOf(e, ignoreEntityId)) continue;

        const glm::mat4 world = m_level.ComputeEntityWorldMatrix(e);
        if (e.modelPath.empty()) {
            testBox(world, {-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f});
        } else {
            const auto* mdl = const_cast<fps::scene::ModelManager&>(m_models).GetOrLoad(e.modelPath, e.modelTexturePath);
            if (!mdl) continue;
            const auto& subs = mdl->GetSubMeshes();
            const auto& nodes = mdl->GetNodes();
            if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size())) {
                const auto& sub = subs[static_cast<size_t>(e.modelSubMeshIndex)];
                if (e.colliderOnly || !e.IsMaterialSlotDeleted(sub.materialSlotIndex)) {
                    testSubMesh(world, sub);
                }
            } else if (!nodes.empty()) {
                std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                for (size_t ni = 0; ni < nodes.size(); ++ni) {
                    const auto& nd = nodes[ni];
                    const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? nodeWorld[static_cast<size_t>(nd.parentIndex)] : world;
                    nodeWorld[ni] = pMat * nd.localMatrix;
                    for (int si : nd.subMeshIndices) {
                        if (si < 0 || si >= static_cast<int>(subs.size())) continue;
                        if (e.IsMaterialSlotDeleted(subs[static_cast<size_t>(si)].materialSlotIndex)) continue;
                        testSubMesh(nodeWorld[ni], subs[static_cast<size_t>(si)]);
                    }
                }
            } else {
                for (size_t si = 0; si < subs.size(); ++si) {
                    if (e.IsMaterialSlotDeleted(subs[si].materialSlotIndex)) continue;
                    testSubMesh(world, subs[si]);
                }
            }
        }
    }

    if (hitAny) {
        outHitPos = bestPos;
        return true;
    }
    return false;
}

glm::vec3 EditorApp::ComputeSpawnPositionOnSurface(fps::scene::EntityType type,
                                                   const glm::vec3& scale,
                                                   float fallbackDist) const {
    auto getBottomOffset = [&]() -> float {
        switch (type) {
            case fps::scene::EntityType::StaticMesh:
            case fps::scene::EntityType::TriggerVolume:
            case fps::scene::EntityType::ExplosiveBarrel:
            case fps::scene::EntityType::AmmoPickup:
                return std::abs(scale.y) * 0.5f;
            case fps::scene::EntityType::Light:
                return 1.2f;
            default:
                return 0.0f;
        }
    };

    const float yOff = getBottomOffset();
    const glm::vec3 camPos = m_editorCamera.GetPosition();
    const glm::vec3 camFwd = m_editorCamera.GetForward();
    const glm::vec3 viewFallback = camPos + camFwd * fallbackDist;

    // 1. Cast forward along the camera view ray onto any scene collider surface
    glm::vec3 hitPos{0.0f};
    if (RaycastSceneSurface(camPos, camFwd, 45.0f, 0, hitPos)) {
        return hitPos + glm::vec3{0.0f, yOff, 0.0f};
    }

    // 2. If looking above the horizon, cast straight down from the view point to find the ground collider
    if (RaycastSceneSurface(viewFallback + glm::vec3{0.0f, 2.5f, 0.0f}, {0.0f, -1.0f, 0.0f}, 60.0f, 0, hitPos)) {
        return hitPos + glm::vec3{0.0f, yOff, 0.0f};
    }

    // 3. No collider in scene -> place directly in front of the camera view
    return viewFallback;
}

bool EditorApp::SnapEntityToGround(fps::scene::LevelEntity& ent) {
    const glm::mat4 world = m_level.ComputeEntityWorldMatrix(ent);
    const glm::vec3 worldPos = glm::vec3(world[3]);

    float bottomOffset = 0.0f;
    if (!ent.modelPath.empty()) {
        if (const auto* mdl = m_models.GetOrLoad(ent.modelPath, ent.modelTexturePath)) {
            const auto& subs = mdl->GetSubMeshes();
            const auto& nodes = mdl->GetNodes();
            float minWorldY = 1e9f;
            bool foundBounds = false;
            auto accumBox = [&](const glm::mat4& m, const glm::vec3& bMin, const glm::vec3& bMax) {
                for (int cx = 0; cx < 2; ++cx) {
                    for (int cy = 0; cy < 2; ++cy) {
                        for (int cz = 0; cz < 2; ++cz) {
                            const glm::vec3 corner{
                                cx ? bMax.x : bMin.x,
                                cy ? bMax.y : bMin.y,
                                cz ? bMax.z : bMin.z
                            };
                            const glm::vec3 wp = glm::vec3(m * glm::vec4(corner, 1.0f));
                            minWorldY = std::min(minWorldY, wp.y);
                            foundBounds = true;
                        }
                    }
                }
            };
            if (ent.modelSubMeshIndex >= 0 && ent.modelSubMeshIndex < static_cast<int>(subs.size())) {
                const auto& sub = subs[static_cast<size_t>(ent.modelSubMeshIndex)];
                accumBox(world, sub.aabbMin, sub.aabbMax);
            } else if (!nodes.empty()) {
                std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                for (size_t ni = 0; ni < nodes.size(); ++ni) {
                    const auto& nd = nodes[ni];
                    const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? nodeWorld[static_cast<size_t>(nd.parentIndex)] : world;
                    nodeWorld[ni] = pMat * nd.localMatrix;
                    for (int si : nd.subMeshIndices) {
                        if (si >= 0 && si < static_cast<int>(subs.size())) {
                            accumBox(nodeWorld[ni], subs[static_cast<size_t>(si)].aabbMin, subs[static_cast<size_t>(si)].aabbMax);
                        }
                    }
                }
            } else {
                for (const auto& sub : subs) {
                    accumBox(world, sub.aabbMin, sub.aabbMax);
                }
            }
            if (foundBounds) {
                bottomOffset = worldPos.y - minWorldY;
            }
        }
    } else {
        switch (ent.type) {
            case fps::scene::EntityType::StaticMesh:
            case fps::scene::EntityType::TriggerVolume:
            case fps::scene::EntityType::ExplosiveBarrel:
            case fps::scene::EntityType::AmmoPickup:
                bottomOffset = std::abs(ent.scale.y) * 0.5f;
                break;
            case fps::scene::EntityType::Light:
                bottomOffset = 0.35f;
                break;
            default:
                bottomOffset = 0.0f;
                break;
        }
    }

    const glm::vec3 rayStart{worldPos.x, worldPos.y - bottomOffset + 0.50f, worldPos.z};
    glm::vec3 hitPos{0.0f};
    if (!RaycastSceneSurface(rayStart, {0.0f, -1.0f, 0.0f}, 200.0f, ent.id, hitPos)) {
        // Also try casting down from higher above in case object is currently below the floor
        if (!RaycastSceneSurface({worldPos.x, worldPos.y + 8.0f, worldPos.z}, {0.0f, -1.0f, 0.0f}, 200.0f, ent.id, hitPos)) {
            return false;
        }
    }

    const glm::vec3 desiredWorldPos{worldPos.x, hitPos.y + bottomOffset, worldPos.z};
    if (ent.parentId != 0) {
        if (const auto* parent = m_level.FindEntityById(ent.parentId)) {
            const glm::mat4 pWorld = m_level.ComputeEntityWorldMatrix(*parent);
            if (std::abs(glm::determinant(pWorld)) > 1e-8f) {
                ent.position = glm::vec3(glm::inverse(pWorld) * glm::vec4(desiredWorldPos, 1.0f));
                return true;
            }
        }
    }
    ent.position = desiredWorldPos;
    return true;
}

void EditorApp::SnapSelectedEntitiesToGround() {
    std::vector<uint32_t> targets = m_selectedEntityIds.empty()
        ? (m_selectedEntityId != 0 ? std::vector<uint32_t>{m_selectedEntityId} : std::vector<uint32_t>{})
        : m_selectedEntityIds;
    if (targets.empty()) return;

    const auto preUndo = CaptureEntityListUndo("Snap to Ground");
    int snappedCount = 0;
    for (uint32_t id : targets) {
        for (auto& ent : m_level.entities) {
            if (ent.id == id) {
                if (SnapEntityToGround(ent)) {
                    ++snappedCount;
                }
                break;
            }
        }
    }
    if (snappedCount > 0) {
        PushUndoEntry(preUndo);
        SetStatus("Snapped " + std::to_string(snappedCount) + " object(s) to ground.");
    } else {
        SetStatus("No ground collider surface found below selection.");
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
    m_orbitPivot = target;
    m_orbitDistance = focusDist;
    m_editorCamera.SetPosition(target - fwd * focusDist);
    SetStatus("Focused on: " + e->name);
}

void EditorApp::DeleteEntityRecursive(uint32_t entityId) {
    if (entityId == 0) return;

    PushUndoEntry(CaptureEntityListUndo("Delete Entity"));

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

void EditorApp::RenderNavMeshOverlay() {
    if (!m_outlineShader.IsValid() || !m_navMesh.HasDebugOverlay()) return;

    const glm::mat4 viewProj = m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix();
    const glm::mat4 identity(1.0f);

    m_outlineShader.Bind();
    m_outlineShader.SetMat4(m_uOutViewProj, viewProj);
    m_outlineShader.SetMat4(m_uOutModel, identity);
    m_outlineShader.SetVec4(m_uOutOffset, {0.0f, 0.0f, 0.0f, 0.0f});
    m_outlineShader.SetFloat(m_uOutUseBones, 0.0f);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    if (m_navOverlayXRay) {
        glDisable(GL_DEPTH_TEST);
    } else {
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(-2.0f, -2.0f);
    }

    // Translucent cyan walkable surface fill (unlit so shadows/tonemapping never hide it)
    m_outlineShader.SetVec4(m_uOutColor, {0.08f, 0.85f, 1.0f, m_navOverlayXRay ? 0.28f : 0.38f});
    m_navMesh.GetDebugMesh().Draw();

    // Crisp polygon boundary wireframe edges
    if (m_navMesh.HasDebugEdges()) {
        m_outlineShader.SetVec4(m_uOutColor, {0.35f, 0.98f, 1.0f, m_navOverlayXRay ? 0.72f : 0.92f});
        m_navMesh.DrawDebugEdges();
    }

    if (!m_navOverlayXRay) {
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
    glDisable(GL_BLEND);
}

void EditorApp::RenderTriggerVolumesOverlay() {
    if (!m_outlineShader.IsValid()) return;

    const glm::mat4 viewProj = m_editorCamera.GetProjectionMatrix() * m_editorCamera.GetViewMatrix();
    bool bound = false;

    for (const auto& ent : m_level.entities) {
        if (ent.type != fps::scene::EntityType::TriggerVolume || !m_level.IsEntityEffectivelyEnabled(ent)) continue;
        if (!bound) {
            m_outlineShader.Bind();
            m_outlineShader.SetMat4(m_uOutViewProj, viewProj);
            m_outlineShader.SetVec4(m_uOutOffset, {0.0f, 0.0f, 0.0f, 0.0f});
            m_outlineShader.SetFloat(m_uOutUseBones, 0.0f);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDisable(GL_CULL_FACE);
            glDepthMask(GL_FALSE);
            glEnable(GL_DEPTH_TEST);
            bound = true;
        }
        const bool sel = (ent.id == m_selectedEntityId);
        const glm::vec4 fillCol = ent.isObjectiveZone
            ? glm::vec4{0.20f, 0.68f, 1.0f, sel ? 0.34f : 0.20f}
            : glm::vec4{0.78f, 0.35f, 0.98f, sel ? 0.34f : 0.20f};
        m_outlineShader.SetMat4(m_uOutModel, m_level.ComputeEntityWorldMatrix(ent));
        m_outlineShader.SetVec4(m_uOutColor, fillCol);
        m_outlineBoxMesh.Draw();
    }

    if (bound) {
        glDepthMask(GL_TRUE);
        glEnable(GL_CULL_FACE);
        glDisable(GL_BLEND);
    }
}

EditorApp::UndoSnapshot EditorApp::CaptureEntityListUndo(const char* label) const {
    UndoSnapshot s;
    s.kind = UndoKind::EntityList;
    s.label = label ? label : "Edit Scene";
    s.entities = m_level.entities;
    s.selectedEntityId = m_selectedEntityId;
    s.selectedModelNodeIndex = m_selectedModelNodeIndex;
    return s;
}

EditorApp::UndoSnapshot EditorApp::CaptureSingleEntityUndo(const fps::scene::LevelEntity& ent, const char* label) const {
    UndoSnapshot s;
    s.kind = UndoKind::SingleEntity;
    s.label = label ? label : "Edit Entity";
    s.singleEntity = ent;
    s.selectedEntityId = m_selectedEntityId;
    s.selectedModelNodeIndex = m_selectedModelNodeIndex;
    return s;
}

EditorApp::UndoSnapshot EditorApp::CaptureEnvironmentUndo(const char* label) const {
    UndoSnapshot s;
    s.kind = UndoKind::Environment;
    s.label = label ? label : "Edit Environment";
    s.environment = m_level.environment;
    return s;
}

EditorApp::UndoSnapshot EditorApp::CaptureNavSettingsUndo(const char* label) const {
    UndoSnapshot s;
    s.kind = UndoKind::NavSettings;
    s.label = label ? label : "Edit NavMesh Settings";
    s.navSettings = m_navSettings;
    return s;
}

void EditorApp::PushUndoEntry(UndoSnapshot snap) {
    m_undoStack.push_back(std::move(snap));
    if (m_undoStack.size() > kMaxUndoSteps) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
}

void EditorApp::ClearUndoHistory() {
    m_undoStack.clear();
    m_redoStack.clear();
    m_hasPendingUndo = false;
    m_hasGizmoStartSnap = false;
    m_gizmoWasUsing = false;
}

void EditorApp::BeginSingleEntityUndo(const fps::scene::LevelEntity& ent, const char* label) {
    m_pendingUndo = CaptureSingleEntityUndo(ent, label);
    m_hasPendingUndo = true;
}

void EditorApp::BeginEnvUndo(const char* label) {
    m_pendingUndo = CaptureEnvironmentUndo(label);
    m_hasPendingUndo = true;
}

void EditorApp::BeginNavUndo(const char* label) {
    m_pendingUndo = CaptureNavSettingsUndo(label);
    m_hasPendingUndo = true;
}

void EditorApp::CommitPendingUndo() {
    if (!m_hasPendingUndo) return;
    PushUndoEntry(std::move(m_pendingUndo));
    m_hasPendingUndo = false;
}

void EditorApp::CancelPendingUndo() {
    m_hasPendingUndo = false;
}

void EditorApp::ApplyUndoEntry(const UndoSnapshot& snap, bool isUndo) {
    UndoSnapshot inverse;
    inverse.kind = snap.kind;
    inverse.label = snap.label;
    inverse.selectedEntityId = m_selectedEntityId;
    inverse.selectedModelNodeIndex = m_selectedModelNodeIndex;

    if (snap.kind == UndoKind::EntityList) {
        inverse.entities = m_level.entities;
        m_level.entities = snap.entities;
        m_selectedEntityId = snap.selectedEntityId;
        m_selectedModelNodeIndex = snap.selectedModelNodeIndex;
        if (m_selectedEntityId != 0 && !m_level.FindEntityById(m_selectedEntityId)) {
            m_selectedEntityId = m_level.entities.empty() ? 0 : m_level.entities[0].id;
            m_selectedModelNodeIndex = -1;
        }
    } else if (snap.kind == UndoKind::SingleEntity) {
        auto it = std::find_if(m_level.entities.begin(), m_level.entities.end(),
                               [&](const auto& e) { return e.id == snap.singleEntity.id; });
        if (it != m_level.entities.end()) {
            inverse.singleEntity = *it;
            *it = snap.singleEntity;
            m_selectedEntityId = snap.singleEntity.id;
        } else {
            // Entity was missing (shouldn't happen); nothing to restore cleanly
            return;
        }
    } else if (snap.kind == UndoKind::Environment) {
        inverse.environment = m_level.environment;
        m_level.environment = snap.environment;
        ApplyLevelEnvironment();
    } else if (snap.kind == UndoKind::NavSettings) {
        inverse.navSettings = m_navSettings;
        m_navSettings = snap.navSettings;
        m_level.navBakeSettings = m_navSettings;
    }

    if (isUndo) {
        m_redoStack.push_back(std::move(inverse));
        if (m_redoStack.size() > kMaxUndoSteps) m_redoStack.erase(m_redoStack.begin());
        SetStatus("Undo: " + snap.label);
    } else {
        m_undoStack.push_back(std::move(inverse));
        if (m_undoStack.size() > kMaxUndoSteps) m_undoStack.erase(m_undoStack.begin());
        SetStatus("Redo: " + snap.label);
    }
}

void EditorApp::Undo() {
    if (m_undoStack.empty()) {
        SetStatus("Nothing to undo.");
        return;
    }
    UndoSnapshot snap = std::move(m_undoStack.back());
    m_undoStack.pop_back();
    ApplyUndoEntry(snap, true);
}

void EditorApp::Redo() {
    if (m_redoStack.empty()) {
        SetStatus("Nothing to redo.");
        return;
    }
    UndoSnapshot snap = std::move(m_redoStack.back());
    m_redoStack.pop_back();
    ApplyUndoEntry(snap, false);
}

void EditorApp::MergeDuplicateMaterials() {
    namespace fs = std::filesystem;
    SaveActiveScene();
    FPS_LOG_INFO("[Materials] MergeDuplicateMaterials started");
    fps::core::FlushLogFile();
    RefreshAssetDiscovery();

    struct MatEntry {
        std::string relPath;
        std::string normRel;
        std::string fullPath;
        std::string stemKey;
        int texCount = 0;
        int refCount = 0;
    };

    auto normPath = [](std::string p) {
        std::replace(p.begin(), p.end(), '\\', '/');
        return ToLowerStr(p);
    };

    auto sanitizeStemKey = [](const std::string& raw) {
        std::string out;
        out.reserve(raw.size());
        for (unsigned char c : raw) {
            if (std::isalnum(c) || c == '_' || c == '-') {
                out.push_back(static_cast<char>(std::tolower(c)));
            } else if (c == ' ' || c == '.' || c == ':') {
                out.push_back('_');
            }
        }
        return out;
    };

    // Count how many entities in the active scene reference each material path
    std::unordered_map<std::string, int> pathRefCounts;
    for (const auto& e : m_level.entities) {
        if (!e.materialPath.empty()) ++pathRefCounts[normPath(e.materialPath)];
        for (const auto& sm : e.materialSlotOverrides) {
            if (!sm.empty() && sm != fps::scene::LevelEntity::kDeletedMaterialSlot) {
                ++pathRefCounts[normPath(sm)];
            }
        }
    }

    // Group materials by normalized stem name (e.g. Assets/Materials/base/TrimSheet_1.mat.json
    // and Assets/Materials/block_A/TrimSheet_1.mat.json -> merged into ONE shared material!)
    std::unordered_map<std::string, std::vector<MatEntry>> groupsByStem;
    for (const auto& item : m_browserAssets) {
        if (item.category != "Materials") continue;
        fps::renderer::MaterialAsset ma;
        if (!fps::renderer::LoadMaterialJson(item.fullPath, ma)) continue;

        const std::string fname = fs::path(item.fullPath).filename().string();
        const std::string suffix = ".mat.json";
        std::string stem = fname;
        if (fname.size() > suffix.size()) {
            stem = fname.substr(0, fname.size() - suffix.size());
        }
        const std::string stemKey = sanitizeStemKey(stem);
        const std::string nRel = normPath(item.relPath);
        int texCount = 0;
        if (!ma.albedoPath.empty()) ++texCount;
        if (!ma.normalPath.empty()) ++texCount;
        if (!ma.ormPath.empty()) ++texCount;
        if (!ma.emissivePath.empty()) ++texCount;

        groupsByStem[stemKey].push_back({item.relPath, nRel, item.fullPath, stemKey, texCount, pathRefCounts[nRel]});
    }

    std::unordered_map<std::string, std::string> remapNormToKeeper;
    std::unordered_map<std::string, std::string> stemToKeeper;
    int removedFiles = 0;
    int mergedGroups = 0;

    for (auto& [stemKey, entries] : groupsByStem) {
        // Prefer the material with the most textures configured, then most scene references, then shortest path
        std::sort(entries.begin(), entries.end(), [](const MatEntry& a, const MatEntry& b) {
            if (a.texCount != b.texCount) return a.texCount > b.texCount;
            if (a.refCount != b.refCount) return a.refCount > b.refCount;
            if (a.relPath.size() != b.relPath.size()) return a.relPath.size() < b.relPath.size();
            return a.relPath < b.relPath;
        });

        const std::string& keeperRel = entries[0].relPath;
        stemToKeeper[stemKey] = keeperRel;

        if (entries.size() < 2) continue;
        ++mergedGroups;

        for (size_t i = 1; i < entries.size(); ++i) {
            remapNormToKeeper[entries[i].normRel] = keeperRel;
            std::error_code ec;
            if (fs::remove(entries[i].fullPath, ec)) {
                ++removedFiles;
            }
        }
    }

    auto remapLevel = [&](fps::scene::LevelData& lvl, bool bindUnpackedSlots) -> int {
        int updated = 0;
        for (auto& e : lvl.entities) {
            if (!e.materialPath.empty()) {
                if (auto it = remapNormToKeeper.find(normPath(e.materialPath)); it != remapNormToKeeper.end()) {
                    e.materialPath = it->second;
                    ++updated;
                }
            }
            for (auto& slotMat : e.materialSlotOverrides) {
                if (!slotMat.empty() && slotMat != fps::scene::LevelEntity::kDeletedMaterialSlot) {
                    if (auto sit = remapNormToKeeper.find(normPath(slotMat)); sit != remapNormToKeeper.end()) {
                        slotMat = sit->second;
                        ++updated;
                    }
                }
            }
            // Also bind non-unpacked model entities to the shared keeper material for matching slots
            // so editing ONE material updates all meshes sharing it!
            if (bindUnpackedSlots && !e.modelPath.empty() && e.modelSubMeshIndex < 0 && !e.colliderOnly) {
                if (const auto* mdl = m_models.GetOrLoad(e.modelPath, e.modelTexturePath)) {
                    const auto& meshMats = mdl->GetMaterials();
                    for (size_t mi = 0; mi < meshMats.size(); ++mi) {
                        if (e.IsMaterialSlotDeleted(static_cast<int>(mi))) continue;
                        const std::string sk = sanitizeStemKey(meshMats[mi].name);
                        auto kit = stemToKeeper.find(sk);
                        if (kit == stemToKeeper.end()) continue;
                        if (e.materialSlotOverrides.size() <= mi) {
                            e.materialSlotOverrides.resize(mi + 1);
                        }
                        if (e.materialSlotOverrides[mi].empty()) {
                            e.materialSlotOverrides[mi] = kit->second;
                            ++updated;
                        }
                    }
                }
            }
        }
        for (auto& w : lvl.weapons) {
            if (!w.viewmodel.materialPath.empty()) {
                if (auto it = remapNormToKeeper.find(normPath(w.viewmodel.materialPath)); it != remapNormToKeeper.end()) {
                    w.viewmodel.materialPath = it->second;
                }
            }
        }
        return updated;
    };

    const int updatedEntities = remapLevel(m_level, true);

    // Also update any other saved scenes in the project so they don't reference deleted material files
    int updatedOtherScenes = 0;
    if (!remapNormToKeeper.empty()) {
        for (int si = 0; si < static_cast<int>(m_project.scenes.size()); ++si) {
            if (si == m_activeSceneIndex) continue;
            const std::string& sp = m_project.scenes[static_cast<size_t>(si)].jsonPath;
            if (sp.empty()) continue;
            fps::scene::LevelData otherLvl;
            if (fps::scene::LoadLevelJson(sp, otherLvl)) {
                if (remapLevel(otherLvl, false) > 0) {
                    fps::scene::SaveLevelJson(sp, otherLvl);
                    ++updatedOtherScenes;
                }
            }
        }
    }

    if (!m_activeMaterialPath.empty()) {
        if (auto it = remapNormToKeeper.find(normPath(m_activeMaterialPath)); it != remapNormToKeeper.end()) {
            m_activeMaterialPath = it->second;
        }
    }

    // Remove any empty subfolders left behind under Assets/Materials/
    {
        std::error_code ec;
        const fs::path matsRoot = fs::path(m_assetsRoot) / "Materials";
        if (fs::exists(matsRoot, ec) && fs::is_directory(matsRoot, ec)) {
            for (const auto& entry : fs::directory_iterator(matsRoot, ec)) {
                if (entry.is_directory(ec) && fs::is_empty(entry.path(), ec)) {
                    fs::remove(entry.path(), ec);
                }
            }
        }
    }

    m_materials.Clear();
    RefreshAssetDiscovery();
    if (mergedGroups == 0 && updatedEntities == 0) {
        SetStatus("No duplicate materials found.");
    } else {
        SetStatus("Merged " + std::to_string(removedFiles) + " duplicate materials across " +
                  std::to_string(mergedGroups) + " groups (updated " + std::to_string(updatedEntities) +
                  " entities" + (updatedOtherScenes > 0 ? (", " + std::to_string(updatedOtherScenes) + " other scenes") : "") + ").");
    }
}

void EditorApp::SetStatus(const std::string& msg) {
    m_statusMessage = msg;
    m_statusTimer = 5.0f;
    FPS_LOG_INFO("[Editor] %s", msg.c_str());
}

void EditorApp::ReloadEnemyEditorAssets(bool reloadFromJson) {
    auto resolveEdPath = [&](const std::string& rel) -> std::string {
        if (rel.empty()) return {};
        if (std::filesystem::exists(rel)) return rel;
        if (rel.rfind("Assets/", 0) == 0) {
            const std::string p = m_assetsRoot + rel.substr(6);
            if (std::filesystem::exists(p)) return p;
        }
        const std::string p2 = m_assetsRoot + "/" + rel;
        if (std::filesystem::exists(p2)) return p2;
        return rel;
    };

    if (reloadFromJson) {
        const std::string fullJson = resolveEdPath(m_enemyConfigPath);
        if (!fps::scene::LoadEnemyCharacterConfigJson(fullJson, m_enemyEditCfg)) {
            SetStatus("Could not load enemy config: " + fullJson);
        }
    }

    m_enemyPrevCharMat.Destroy();
    m_enemyPrevCharModel.Destroy();
    m_enemyPrevSrcModel.Destroy();
    m_enemyPrevWepMat.Destroy();
    m_enemyPrevWepModel.Destroy();
    m_enemyPrevHasCharMat = false;
    m_enemyPrevHasSrcModel = false;
    m_enemyPrevHasWepModel = false;
    m_enemyPrevHasWepMat = false;
    m_enemyDiscoveredClips.clear();
    m_enemySrcBoneNames.clear();
    m_enemyAutoSrcMap.Clear();
    m_enemyAutoDstMap.Clear();
    m_enemyEffSrcMap.Clear();
    m_enemyEffDstMap.Clear();
    m_enemyPrevAttachBoneIdx = -1;

    auto findBoneIdx = [](const fps::assets::Skeleton& skel, const std::string& name) -> int {
        for (int i = 0; i < static_cast<int>(skel.bones.size()); ++i) {
            if (skel.bones[i].name == name) return i;
        }
        return -1;
    };
    auto applyRigOverrides = [&](const fps::assets::Skeleton& skel,
                                 const std::array<std::string, fps::assets::kHumanoidBoneCount>& ov,
                                 fps::assets::HumanoidRigMap& ioMap) {
        for (size_t s = 0; s < fps::assets::kHumanoidBoneCount; ++s) {
            if (ov[s].empty()) continue;
            if (ov[s] == "__NONE__") {
                ioMap.boneIndices[s] = -1;
            } else {
                const int idx = findBoneIdx(skel, ov[s]);
                if (idx >= 0) ioMap.boneIndices[s] = idx;
            }
        }
    };

    if (!m_enemyEditCfg.modelPath.empty()) {
        const std::string fullModel = resolveEdPath(m_enemyEditCfg.modelPath);
        if (m_enemyPrevCharModel.LoadFromFile(fullModel, m_assetsRoot)) {
            auto& dstSkel = m_enemyPrevCharModel.GetMutableSkeleton();
            dstSkel.clips.clear();
            m_enemyAutoDstMap.AutoMap(dstSkel);
            fps::assets::HumanoidRigMap dstMap = m_enemyAutoDstMap;
            applyRigOverrides(dstSkel, m_enemyEditCfg.targetRigOverrides, dstMap);
            m_enemyEffDstMap = dstMap;

            fps::assets::RetargetOptions retargetOpts{};
            retargetOpts.lockRootXZ = m_enemyEditCfg.lockRootXZ;
            retargetOpts.sourceYawOffsetDeg = m_enemyEditCfg.sourceYawOffsetDeg;
            retargetOpts.armRestAngleDeg = m_enemyEditCfg.armRestAngleDeg;
            retargetOpts.upperArmRestRotDeg = m_enemyEditCfg.upperArmRestRotDeg;
            retargetOpts.lowerArmRestRotDeg = m_enemyEditCfg.lowerArmRestRotDeg;
            retargetOpts.handRestRotDeg = m_enemyEditCfg.handRestRotDeg;

            for (const std::string& srcPath : m_enemyEditCfg.animationSources) {
                const std::string fullAnim = resolveEdPath(srcPath);
                fps::assets::ModelAsset animData;
                if (!fps::assets::LoadModelFromFile(fullAnim, animData)) continue;
                fps::assets::HumanoidRigMap srcMap;
                srcMap.AutoMap(animData.skeleton);
                if (m_enemySrcBoneNames.empty()) {
                    m_enemyAutoSrcMap = srcMap;
                    for (const auto& b : animData.skeleton.bones) {
                        m_enemySrcBoneNames.push_back(b.name);
                    }
                    if (!m_enemyPrevHasSrcModel && m_enemyPrevSrcModel.LoadFromFile(fullAnim, m_assetsRoot)) {
                        m_enemyPrevHasSrcModel = true;
                        fps::assets::SkeletonPose srcBindPose;
                        srcBindPose.SetBindPose(m_enemyPrevSrcModel.GetSkeleton());
                        fps::assets::AnimationBlender::ComputeSkinningMatrices(
                            m_enemyPrevSrcModel.GetSkeleton(), srcBindPose,
                            m_enemyPrevSrcSkinMats, &m_enemyPrevSrcGlobalMats);
                    }
                }
                applyRigOverrides(animData.skeleton, m_enemyEditCfg.sourceRigOverrides, srcMap);
                if (m_enemyEffSrcMap.CountMapped() == 0) {
                    m_enemyEffSrcMap = srcMap;
                }

                auto isWantedClip = [&](const std::string& cn) -> bool {
                    if (cn.empty()) return false;
                    const auto& c = m_enemyEditCfg;
                    return cn == c.clipIdle || cn == c.clipIdleRelaxed ||
                           cn == c.clipWalk || cn == c.clipWalkBwd || cn == c.clipWalkLeft || cn == c.clipWalkRight ||
                           cn == c.clipRun  || cn == c.clipRunBwd  || cn == c.clipRunLeft  || cn == c.clipRunRight  ||
                           cn == c.clipSprint ||
                           cn == c.clipCrouchIdle || cn == c.clipCrouchWalk ||
                           cn == c.clipIdleToCrouch || cn == c.clipCrouchToIdle ||
                           cn == c.clipCoverPeekLeft || cn == c.clipCoverPeekRight || cn == c.clipCoverPeekUp ||
                           cn == c.clipVault ||
                           cn == c.clipFire || cn == c.clipReload || cn == c.clipThrowGrenade || cn == c.clipMelee ||
                           cn == c.clipHitReactCenter || cn == c.clipHitReactLeft || cn == c.clipHitReactRight ||
                           cn == c.clipDeath || cn == c.clipDeathAlt;
                };

                for (int ci = 0; ci < static_cast<int>(animData.skeleton.clips.size()); ++ci) {
                    const std::string& cname = animData.skeleton.clips[ci].name;
                    if (std::find(m_enemyDiscoveredClips.begin(), m_enemyDiscoveredClips.end(), cname) == m_enemyDiscoveredClips.end()) {
                        m_enemyDiscoveredClips.push_back(cname);
                    }
                    // Retarget only clips referenced by our state machine config (keeps reload fast!)
                    if (!isWantedClip(cname)) continue;
                    bool alreadyHave = false;
                    for (const auto& existing : dstSkel.clips) {
                        if (existing.name == cname) { alreadyHave = true; break; }
                    }
                    if (alreadyHave) continue;
                    fps::assets::AnimationClip retargeted;
                    if (fps::assets::AnimationRetargeter::RetargetClip(
                            animData.skeleton, srcMap, dstSkel, dstMap,
                            ci, retargeted, cname, retargetOpts)) {
                        dstSkel.clips.push_back(std::move(retargeted));
                    }
                }
            }

            m_enemyPrevPose.SetBindPose(dstSkel);
            for (int bi = 0; bi < static_cast<int>(dstSkel.bones.size()); ++bi) {
                if (dstSkel.bones[bi].name == m_enemyEditCfg.weaponAttachBone) {
                    m_enemyPrevAttachBoneIdx = bi;
                    break;
                }
            }
            if (m_enemyPrevAttachBoneIdx < 0) {
                m_enemyPrevAttachBoneIdx = dstMap.boneIndices[static_cast<size_t>(fps::assets::HumanoidBone::RightHand)];
            }

            // Configure live preview AnimStateMachine
            auto findDstClip = [&](const std::string& name) -> int {
                if (name.empty()) return -1;
                for (int ci = 0; ci < static_cast<int>(dstSkel.clips.size()); ++ci) {
                    if (dstSkel.clips[ci].name == name) return ci;
                }
                return -1;
            };
            m_enemyPrevSm = fps::assets::AnimStateMachine{};
            const auto& c = m_enemyEditCfg;
            const int cIdle = findDstClip(c.clipIdle);
            const int cWalk = findDstClip(c.clipWalk);
            const int cRun  = findDstClip(c.clipRun);
            if (cIdle >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Idle, cIdle, true, 1.0f, 0.18f);
            if (int i = findDstClip(c.clipIdleRelaxed);    i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::IdleRelaxed,    i, true,  1.0f, 0.22f);
            if (cWalk >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Walk, cWalk, true, 1.0f, 0.16f);
            if (cRun >= 0)  m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Run,  cRun,  true, 1.0f, 0.14f);
            if (int i = findDstClip(c.clipSprint);         i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Sprint,         i, true,  1.0f, 0.14f);
            if (int i = findDstClip(c.clipCrouchIdle);     i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::CrouchIdle,     i, true,  1.0f, 0.16f);
            if (int i = findDstClip(c.clipCrouchWalk);     i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::CrouchWalk,     i, true,  1.0f, 0.16f);
            if (int i = findDstClip(c.clipIdleToCrouch);   i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::IdleToCrouch,   i, false, 1.25f, 0.10f);
            if (int i = findDstClip(c.clipCrouchToIdle);   i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::CrouchToIdle,   i, false, 1.25f, 0.10f);
            if (int i = findDstClip(c.clipCoverPeekLeft);  i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::CoverPeekLeft,  i, true,  1.0f, 0.14f);
            if (int i = findDstClip(c.clipCoverPeekRight); i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::CoverPeekRight, i, true,  1.0f, 0.14f);
            if (int i = findDstClip(c.clipCoverPeekUp);    i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::CoverPeekUp,    i, true,  1.0f, 0.14f);
            if (int i = findDstClip(c.clipVault);          i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Vault,          i, false, 1.1f, 0.10f);
            if (int i = findDstClip(c.clipFire);           i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Fire,           i, true,  1.2f, 0.08f);
            if (int i = findDstClip(c.clipReload);         i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Reload,         i, false, 1.0f, 0.14f);
            if (int i = findDstClip(c.clipThrowGrenade);   i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::ThrowGrenade,   i, false, 1.0f, 0.12f);
            if (int i = findDstClip(c.clipMelee);          i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Melee,          i, false, 1.15f, 0.08f);
            if (int i = findDstClip(c.clipHitReactCenter); i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::HitReactCenter, i, false, 1.15f, 0.04f);
            if (int i = findDstClip(c.clipHitReactLeft);   i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::HitReactLeft,   i, false, 1.15f, 0.04f);
            if (int i = findDstClip(c.clipHitReactRight);  i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::HitReactRight,  i, false, 1.15f, 0.04f);
            if (int i = findDstClip(c.clipDeath);          i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::Death,          i, false, 1.0f, 0.10f);
            if (int i = findDstClip(c.clipDeathAlt);       i >= 0) m_enemyPrevSm.ConfigureState(fps::assets::AnimStateId::DeathAlt,       i, false, 1.0f, 0.10f);

            m_enemyPrevSm.SetWalkDirectionalClips({cWalk, findDstClip(c.clipWalkBwd), findDstClip(c.clipWalkLeft), findDstClip(c.clipWalkRight)});
            m_enemyPrevSm.SetRunDirectionalClips({cRun, findDstClip(c.clipRunBwd), findDstClip(c.clipRunLeft), findDstClip(c.clipRunRight)});

            int maskBoneIdx = -1;
            for (int bi = 0; bi < static_cast<int>(dstSkel.bones.size()); ++bi) {
                if (dstSkel.bones[bi].name == m_enemyEditCfg.upperBodyMaskBone) { maskBoneIdx = bi; break; }
            }
            if (maskBoneIdx < 0) maskBoneIdx = dstMap.boneIndices[static_cast<size_t>(fps::assets::HumanoidBone::Spine)];
            if (maskBoneIdx >= 0) m_enemyPrevSm.SetUpperBodyMask(dstSkel, maskBoneIdx);
            m_enemyPrevSm.SetAimOffsetBones(
                dstMap.boneIndices[static_cast<size_t>(fps::assets::HumanoidBone::Spine)],
                dstMap.boneIndices[static_cast<size_t>(fps::assets::HumanoidBone::Chest)],
                dstMap.boneIndices[static_cast<size_t>(fps::assets::HumanoidBone::Head)]);
        }
    }

    if (!m_enemyEditCfg.materialPath.empty()) {
        const std::string fullMat = resolveEdPath(m_enemyEditCfg.materialPath);
        if (fps::renderer::LoadMaterialJson(fullMat, m_enemyPrevCharMat.asset)) {
            m_enemyPrevCharMat.ReloadTextures(m_assetsRoot);
            m_enemyPrevHasCharMat = true;
        }
    }

    if (!m_enemyEditCfg.weaponModelPath.empty()) {
        const std::string fullWep = resolveEdPath(m_enemyEditCfg.weaponModelPath);
        if (m_enemyPrevWepModel.LoadFromFile(fullWep, m_assetsRoot)) {
            m_enemyPrevHasWepModel = true;
            if (!m_enemyEditCfg.weaponMaterialPath.empty()) {
                const std::string fullWepMat = resolveEdPath(m_enemyEditCfg.weaponMaterialPath);
                if (fps::renderer::LoadMaterialJson(fullWepMat, m_enemyPrevWepMat.asset)) {
                    m_enemyPrevWepMat.ReloadTextures(m_assetsRoot);
                    m_enemyPrevHasWepMat = true;
                }
            }
        }
    }

    m_enemyEditorLoaded = true;
}

void EditorApp::RenderEnemyEditorPreview(float dt) {
    if (!m_enemyEditorLoaded) {
        ReloadEnemyEditorAssets(true);
    }

    const int pw = std::clamp(m_enemyPrevWidth, 256, 1600);
    const int ph = std::clamp(m_enemyPrevHeight, 256, 1600);
    if (!m_enemyPreviewFbo.Resize(pw, ph)) return;

    const auto& skel = m_enemyPrevCharModel.GetSkeleton();

    // Pick clip for preview state (0=BindPose, 1=Idle, 2=Walk, 3=Run, 4=Fire, 5=Reload, 6=Death)
    int activeClip = -1;
    if (m_enemyPrevStateIdx > 0 && !skel.clips.empty()) {
        const std::string* targetName = nullptr;
        switch (m_enemyPrevStateIdx) {
            case 1: targetName = &m_enemyEditCfg.clipIdle; break;
            case 2: targetName = &m_enemyEditCfg.clipWalk; break;
            case 3: targetName = &m_enemyEditCfg.clipRun; break;
            case 4: targetName = &m_enemyEditCfg.clipFire; break;
            case 5: targetName = &m_enemyEditCfg.clipReload; break;
            case 6: targetName = &m_enemyEditCfg.clipDeath; break;
            default: break;
        }
        if (targetName && !targetName->empty()) {
            for (int ci = 0; ci < static_cast<int>(skel.clips.size()); ++ci) {
                if (skel.clips[ci].name == *targetName) { activeClip = ci; break; }
            }
        }
    }

    if (skel.HasBones()) {
        if (m_enemyCompareBindPoses || (!m_enemyPrevUseStateMachine && m_enemyPrevStateIdx == 0)) {
            fps::assets::RetargetOptions prevOpts{};
            prevOpts.lockRootXZ = m_enemyEditCfg.lockRootXZ;
            prevOpts.sourceYawOffsetDeg = m_enemyEditCfg.sourceYawOffsetDeg;
            prevOpts.armRestAngleDeg = m_enemyEditCfg.armRestAngleDeg;
            prevOpts.upperArmRestRotDeg = m_enemyEditCfg.upperArmRestRotDeg;
            prevOpts.lowerArmRestRotDeg = m_enemyEditCfg.lowerArmRestRotDeg;
            prevOpts.handRestRotDeg = m_enemyEditCfg.handRestRotDeg;
            fps::assets::AnimationRetargeter::BuildAdjustedBindPose(skel, m_enemyEffDstMap, prevOpts, m_enemyPrevPose);
        } else if (m_enemyPrevUseStateMachine) {
            const float stepDt = m_enemyPrevPlaying ? (dt * m_enemyPrevAnimSpeed) : 0.0f;
            m_enemyPrevSm.Update(skel, stepDt, m_enemyPrevSmParams, m_enemyPrevPose);
            const uint32_t ev = m_enemyPrevSm.ConsumeEvents();
            if (ev & fps::assets::AnimEvent_ReloadComplete) m_enemyPrevLastEvent = "ReloadComplete";
            else if (ev & fps::assets::AnimEvent_GrenadeRelease) m_enemyPrevLastEvent = "GrenadeRelease";
            else if (ev & fps::assets::AnimEvent_MeleeImpact) m_enemyPrevLastEvent = "MeleeImpact";
            else if (ev & fps::assets::AnimEvent_VaultComplete) m_enemyPrevLastEvent = "VaultComplete";
            else if (ev & fps::assets::AnimEvent_DeathComplete) m_enemyPrevLastEvent = "DeathComplete";
            else if (ev & fps::assets::AnimEvent_Footstep) m_enemyPrevLastEvent = "Footstep";
        } else if (activeClip >= 0) {
            const float dur = std::max(skel.clips[activeClip].duration, 0.001f);
            if (m_enemyPrevPlaying) {
                m_enemyPrevAnimTime += dt * m_enemyPrevAnimSpeed;
                if (m_enemyPrevStateIdx == 6) {
                    if (m_enemyPrevAnimTime > dur) m_enemyPrevAnimTime = dur;
                } else {
                    m_enemyPrevAnimTime = std::fmod(m_enemyPrevAnimTime, dur);
                    if (m_enemyPrevAnimTime < 0.0f) m_enemyPrevAnimTime += dur;
                }
            }
            fps::assets::AnimationBlender::SampleClipPose(skel, activeClip, m_enemyPrevAnimTime, m_enemyPrevPose);
        } else {
            m_enemyPrevPose.SetBindPose(skel);
        }
        fps::assets::AnimationBlender::ComputeSkinningMatrices(skel, m_enemyPrevPose, m_enemyPrevSkinMats, &m_enemyPrevGlobalMats);
    }

    // Character world transform
    glm::mat4 charWorld = glm::translate(glm::mat4(1.0f), glm::vec3{0.0f, m_enemyEditCfg.yOffset, 0.0f});
    charWorld = glm::rotate(charWorld, glm::radians(m_enemyEditCfg.yawOffsetDeg), glm::vec3{0.0f, 1.0f, 0.0f});
    charWorld = glm::scale(charWorld, glm::vec3{m_enemyEditCfg.scale});
    m_enemyPrevCharWorld = charWorld;

    // Source reference rig world transform (for Bind Pose Comparison: Overlay or Side-by-Side)
    const float srcOffsetX = m_enemyCompareOverlay ? 0.0f : 1.15f;
    glm::mat4 srcWorld = glm::translate(glm::mat4(1.0f), glm::vec3{srcOffsetX, 0.0f, 0.0f});
    srcWorld = glm::rotate(srcWorld, glm::radians(m_enemyEditCfg.yawOffsetDeg + m_enemyEditCfg.sourceYawOffsetDeg), glm::vec3{0.0f, 1.0f, 0.0f});
    m_enemyPrevSrcWorld = srcWorld;

    // Compute orthonormalized hand socket & weapon world matrix
    auto orthonormalize = [](const glm::mat4& m) -> glm::mat4 {
        glm::vec3 x = glm::vec3(m[0]), y = glm::vec3(m[1]), z = glm::vec3(m[2]);
        const float lx = glm::length(x), ly = glm::length(y), lz = glm::length(z);
        x = (lx > 1e-6f) ? (x / lx) : glm::vec3{1, 0, 0};
        y = (ly > 1e-6f) ? (y / ly) : glm::vec3{0, 1, 0};
        z = (lz > 1e-6f) ? (z / lz) : glm::vec3{0, 0, 1};
        glm::mat4 out(1.0f);
        out[0] = glm::vec4(x, 0.0f);
        out[1] = glm::vec4(y, 0.0f);
        out[2] = glm::vec4(z, 0.0f);
        out[3] = m[3];
        return out;
    };

    if (m_enemyPrevAttachBoneIdx >= 0 && m_enemyPrevAttachBoneIdx < static_cast<int>(skel.bones.size())) {
        m_enemyPrevHandSocketWorld = orthonormalize(charWorld * m_enemyPrevGlobalMats[m_enemyPrevAttachBoneIdx]);
    } else {
        m_enemyPrevHandSocketWorld = glm::translate(glm::mat4(1.0f), glm::vec3{0.25f, 1.25f, 0.25f});
    }

    glm::mat4 wepLocal = glm::translate(glm::mat4(1.0f), m_enemyEditCfg.weaponLocalPos);
    wepLocal = glm::rotate(wepLocal, glm::radians(m_enemyEditCfg.weaponLocalRotDeg.y), glm::vec3{0, 1, 0});
    wepLocal = glm::rotate(wepLocal, glm::radians(m_enemyEditCfg.weaponLocalRotDeg.x), glm::vec3{1, 0, 0});
    wepLocal = glm::rotate(wepLocal, glm::radians(m_enemyEditCfg.weaponLocalRotDeg.z), glm::vec3{0, 0, 1});
    wepLocal = glm::scale(wepLocal, m_enemyEditCfg.weaponLocalScale);
    m_enemyPrevWeaponWorld = m_enemyPrevHandSocketWorld * wepLocal;

    m_enemyPreviewFbo.Bind();
    m_renderer.SetViewport(pw, ph);
    m_renderer.BeginFrame();

    const float cp = std::cos(m_enemyPrevPitch);
    const glm::vec3 camTarget{m_enemyPrevPan.x, m_enemyPrevPan.y, 0.0f};
    const glm::vec3 camPos = camTarget + glm::vec3{
        std::sin(m_enemyPrevYaw) * cp * m_enemyPrevDist,
        std::sin(m_enemyPrevPitch) * m_enemyPrevDist,
        std::cos(m_enemyPrevYaw) * cp * m_enemyPrevDist
    };
    m_enemyPreviewCam.SetPosition(camPos);
    const glm::vec3 toTarget = glm::normalize(camTarget - camPos);
    m_enemyPreviewCam.SetYawPitch(std::atan2(toTarget.x, -toTarget.z), std::asin(std::clamp(toTarget.y, -0.99f, 0.99f)));
    m_enemyPreviewCam.SetPerspective(45.0f, static_cast<float>(pw) / static_cast<float>(ph), 0.05f, 60.0f);

    const bool prevShadows = m_renderer.IsShadowsEnabled();
    const bool prevSky = m_renderer.IsSkyboxEnabled();
    m_renderer.SetShadowsEnabled(false);
    m_renderer.SetSkyboxEnabled(false);

    // 3-point studio lighting so character & weapon read clearly regardless of level lighting
    {
        fps::renderer::SceneLight key{};
        key.position = {2.2f, 2.8f, 2.6f};
        key.color = {1.0f, 0.97f, 0.92f};
        key.intensity = 3.2f;
        key.range = 14.0f;
        m_renderer.SubmitLight(key);

        fps::renderer::SceneLight fill{};
        fill.position = {-2.4f, 1.8f, 2.0f};
        fill.color = {0.78f, 0.86f, 1.0f};
        fill.intensity = 1.8f;
        fill.range = 14.0f;
        m_renderer.SubmitLight(fill);

        fps::renderer::SceneLight rim{};
        rim.position = {-1.2f, 2.4f, -2.6f};
        rim.color = {0.70f, 0.85f, 1.0f};
        rim.intensity = 2.2f;
        rim.range = 14.0f;
        m_renderer.SubmitLight(rim);
    }

    // Neutral studio ambient probe so PBR/MobileDiffuse materials are never pitch-black in preview
    fps::renderer::AmbientCubeProbe studioProbe{};
    studioProbe.valid = true;
    studioProbe.faces[0] = {0.58f, 0.58f, 0.62f}; // +X
    studioProbe.faces[1] = {0.48f, 0.50f, 0.56f}; // -X
    studioProbe.faces[2] = {0.72f, 0.74f, 0.78f}; // +Y (sky)
    studioProbe.faces[3] = {0.32f, 0.32f, 0.35f}; // -Y (ground bounce)
    studioProbe.faces[4] = {0.62f, 0.60f, 0.60f}; // +Z (front)
    studioProbe.faces[5] = {0.46f, 0.48f, 0.54f}; // -Z (back)
    studioProbe.skyVisibility = 1.0f;

    // Reference ground plane at Y = 0
    if (m_enemyPrevShowGround) {
        glm::mat4 floorM = glm::translate(glm::mat4(1.0f), glm::vec3{0.0f, -0.025f, 0.0f});
        floorM = glm::scale(floorM, glm::vec3{4.0f, 0.05f, 4.0f});
        m_renderer.Submit({
            .mesh = &m_outlineBoxMesh,
            .texture = &m_matPreviewWhiteTex,
            .model = floorM,
            .tint = {0.20f, 0.22f, 0.25f, 1.0f},
            .boundingRadius = 10.0f
        });
        // +Z Forward indicator bar on ground
        glm::mat4 fwdM = glm::translate(glm::mat4(1.0f), glm::vec3{0.0f, 0.005f, 0.65f});
        fwdM = glm::scale(fwdM, glm::vec3{0.06f, 0.01f, 1.3f});
        m_renderer.Submit({
            .mesh = &m_outlineBoxMesh,
            .texture = &m_matPreviewWhiteTex,
            .model = fwdM,
            .tint = {0.25f, 0.72f, 0.95f, 1.0f},
            .boundingRadius = 5.0f
        });
    }

    // Character skinned submeshes
    if (!m_enemyPrevCharModel.GetSubMeshes().empty()) {
        const int boneCount = std::min(m_enemyPrevPose.boneCount, fps::assets::kMaxBones);
        const auto& subs = m_enemyPrevCharModel.GetSubMeshes();
        for (int si = 0; si < static_cast<int>(subs.size()); ++si) {
            if (m_enemyEditCfg.skipUnskinnedSubmeshes && !subs[si].isSkinned) continue;
            m_renderer.SubmitSkinned({
                .modelAsset = &m_enemyPrevCharModel,
                .model = charWorld,
                .tint = {1.0f, 1.0f, 1.0f, 1.0f},
                .boneMatrices = m_enemyPrevSkinMats.data(),
                .boneCount = boneCount,
                .subMeshIndex = si,
                .materialOverride = m_enemyPrevHasCharMat ? &m_enemyPrevCharMat : nullptr,
                .lightProbe = studioProbe
            });
        }
    }

    // Hand-attached weapon (hide when comparing bind poses so arms are unobstructed)
    if (m_enemyPrevHasWepModel && !m_enemyCompareBindPoses) {
        m_renderer.SubmitSkinned({
            .modelAsset = &m_enemyPrevWepModel,
            .model = m_enemyPrevWeaponWorld,
            .tint = {1.0f, 1.0f, 1.0f, 1.0f},
            .materialOverride = m_enemyPrevHasWepMat ? &m_enemyPrevWepMat : nullptr,
            .lightProbe = studioProbe
        });
    }

    // Source reference rig mesh when comparing Bind Poses (cyan tint)
    if (m_enemyCompareBindPoses && m_enemyPrevHasSrcModel) {
        const int srcBones = std::min(static_cast<int>(m_enemyPrevSrcModel.GetSkeleton().bones.size()), fps::assets::kMaxBones);
        m_renderer.SubmitSkinned({
            .modelAsset = &m_enemyPrevSrcModel,
            .model = m_enemyPrevSrcWorld,
            .tint = {0.25f, 0.85f, 1.0f, 1.0f},
            .boneMatrices = m_enemyPrevSrcSkinMats.data(),
            .boneCount = srcBones
        });
    }

    // Muzzle point marker cube (bright orange)
    if (!m_enemyCompareBindPoses) {
        const glm::vec3 muzzleW = glm::vec3(m_enemyPrevWeaponWorld * glm::vec4(m_enemyEditCfg.weaponMuzzleLocalPos, 1.0f));
        glm::mat4 mm = glm::translate(glm::mat4(1.0f), muzzleW);
        mm = glm::scale(mm, glm::vec3{0.045f});
        m_renderer.Submit({
            .mesh = &m_outlineBoxMesh,
            .texture = &m_matPreviewWhiteTex,
            .model = mm,
            .tint = {1.0f, 0.55f, 0.10f, 1.0f},
            .boundingRadius = 1.0f
        });
    }

    m_renderer.Flush(m_enemyPreviewCam, 60.0f);
    m_renderer.SetShadowsEnabled(prevShadows);
    m_renderer.SetSkyboxEnabled(prevSky);
    fps::renderer::Framebuffer::Unbind();
}

void EditorApp::DrawEnemyEditorPanel() {
    if (!ImGui::Begin("Enemy Character Editor", &m_showEnemyEditor)) {
        ImGui::End();
        return;
    }

    if (!m_enemyEditorLoaded) {
        ReloadEnemyEditorAssets(true);
    }

    // Top Save / Reload / Apply bar
    ImGui::SetNextItemWidth(280.0f);
    ImGui::InputText("##EnemyCfgPath", m_enemyConfigPath, sizeof(m_enemyConfigPath));
    ImGui::SameLine();
    if (ImGui::Button("Reload JSON")) {
        ReloadEnemyEditorAssets(true);
        SetStatus("Reloaded enemy config.");
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.28f, 1.0f));
    if (ImGui::Button("Save & Apply to PIE")) {
        std::string savePath = m_enemyConfigPath;
        if (savePath.rfind("Assets/", 0) == 0) savePath = m_assetsRoot + savePath.substr(6);
        if (fps::scene::SaveEnemyCharacterConfigJson(savePath, m_enemyEditCfg)) {
            SaveEditorState();
            m_pieCombat.ApplyEnemyCharacterConfig(m_enemyEditCfg, m_assetsRoot);
            SetStatus("Saved & applied enemy character config: " + savePath);
        } else {
            SetStatus("Failed to save enemy config: " + savePath);
        }
    }
    ImGui::PopStyleColor();
    ImGui::Separator();

    // Left Pane: 3D Preview Viewport + ImGuizmo + Orbit Controls
    const float leftW = std::max(380.0f, ImGui::GetContentRegionAvail().x * 0.50f);
    ImGui::BeginChild("##EnemyPrevPane", ImVec2(leftW, 0.0f), true,
                      ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove);

    ImGui::TextDisabled("RMB: Orbit | MMB / Shift+RMB: Pan | Wheel: Zoom | LMB: Gizmo | Blue = +Z");
    ImGui::Text("Gizmo:");
    ImGui::SameLine();
    if (ImGui::RadioButton("None", m_enemyGizmoTarget == 0)) m_enemyGizmoTarget = 0;
    ImGui::SameLine();
    if (ImGui::RadioButton("Weapon Socket", m_enemyGizmoTarget == 1)) m_enemyGizmoTarget = 1;
    ImGui::SameLine();
    if (ImGui::RadioButton("Muzzle Point", m_enemyGizmoTarget == 2)) m_enemyGizmoTarget = 2;

    if (m_enemyGizmoTarget == 1) {
        if (ImGui::RadioButton("Move", m_enemyGizmoOp == ImGuizmo::TRANSLATE)) m_enemyGizmoOp = ImGuizmo::TRANSLATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Rotate", m_enemyGizmoOp == ImGuizmo::ROTATE)) m_enemyGizmoOp = ImGuizmo::ROTATE;
        ImGui::SameLine();
        if (ImGui::RadioButton("Scale", m_enemyGizmoOp == ImGuizmo::SCALE)) m_enemyGizmoOp = ImGuizmo::SCALE;
        ImGui::SameLine();
    }
    ImGui::Checkbox("Ground", &m_enemyPrevShowGround);
    ImGui::SameLine();
    ImGui::Checkbox("Hitboxes", &m_enemyPrevShowHitboxes);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, m_enemyCompareBindPoses ? ImVec4(0.16f, 0.58f, 0.72f, 1.0f) : ImVec4(0.24f, 0.27f, 0.32f, 1.0f));
    if (ImGui::Button(m_enemyCompareBindPoses ? "Exit Bind Pose Compare" : "Compare Bind Poses")) {
        m_enemyCompareBindPoses = !m_enemyCompareBindPoses;
        if (!m_enemyCompareBindPoses) {
            ReloadEnemyEditorAssets(false);
        }
    }
    ImGui::PopStyleColor();
    if (m_enemyCompareBindPoses) {
        ImGui::SameLine();
        ImGui::Checkbox("Overlay", &m_enemyCompareOverlay);
        ImGui::SameLine();
        ImGui::Checkbox("Bones", &m_enemyShowSkeletonOverlay);
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 imgSize(std::max(240.0f, avail.x), std::max(240.0f, avail.y - 4.0f));
    m_enemyPrevWidth = static_cast<int>(imgSize.x);
    m_enemyPrevHeight = static_cast<int>(imgSize.y);
    const ImVec2 imgPos = ImGui::GetCursorScreenPos();
    ImGui::Image(
        static_cast<ImTextureID>(static_cast<uintptr_t>(m_enemyPreviewFbo.GetColorTextureId())),
        imgSize, ImVec2(0, 1), ImVec2(1, 0));
    const bool previewHovered = ImGui::IsItemHovered();

    // Optional 2D wireframe hitbox overlay projected onto preview viewport
    const glm::mat4 viewMat = m_enemyPreviewCam.GetViewMatrix();
    const glm::mat4 projMat = m_enemyPreviewCam.GetProjectionMatrix();
    const glm::mat4 vpMat = projMat * viewMat;

    if (m_enemyPrevShowHitboxes) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(imgPos, ImVec2(imgPos.x + imgSize.x, imgPos.y + imgSize.y), true);
        auto projectPt = [&](const glm::vec3& wp, ImVec2& out) -> bool {
            const glm::vec4 clip = vpMat * glm::vec4(wp, 1.0f);
            if (clip.w <= 0.01f) return false;
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            out.x = imgPos.x + (ndc.x * 0.5f + 0.5f) * imgSize.x;
            out.y = imgPos.y + (0.5f - ndc.y * 0.5f) * imgSize.y;
            return true;
        };
        auto drawOrientedWireBox = [&](const glm::vec3& c, const glm::quat& rot, const glm::vec3& sz, ImU32 col) {
            const glm::vec3 h = sz * 0.5f;
            const glm::mat3 rMat = glm::mat3_cast(rot);
            glm::vec3 corners[8] = {
                c + rMat * glm::vec3{-h.x, -h.y, -h.z}, c + rMat * glm::vec3{h.x, -h.y, -h.z},
                c + rMat * glm::vec3{ h.x,  h.y, -h.z}, c + rMat * glm::vec3{-h.x, h.y, -h.z},
                c + rMat * glm::vec3{-h.x, -h.y,  h.z}, c + rMat * glm::vec3{h.x, -h.y,  h.z},
                c + rMat * glm::vec3{ h.x,  h.y,  h.z}, c + rMat * glm::vec3{-h.x, h.y,  h.z}
            };
            static constexpr int edges[12][2] = {
                {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
            };
            for (const auto& e : edges) {
                ImVec2 a, b;
                if (projectPt(corners[e[0]], a) && projectPt(corners[e[1]], b)) {
                    dl->AddLine(a, b, col, 1.4f);
                }
            }
        };

        const int prevBoneCount = static_cast<int>(m_enemyPrevCharModel.GetSkeleton().bones.size());
        auto getPrevBonePos = [&](fps::assets::HumanoidBone slot, glm::vec3& outP) -> bool {
            const int idx = m_enemyEffDstMap.boneIndices[static_cast<size_t>(slot)];
            if (idx < 0 || idx >= prevBoneCount) return false;
            outP = glm::vec3((m_enemyPrevCharWorld * m_enemyPrevGlobalMats[idx])[3]);
            return true;
        };
        auto buildSegRot = [](const glm::vec3& fromP, const glm::vec3& toP) -> glm::quat {
            glm::vec3 up = toP - fromP;
            const float len = glm::length(up);
            if (len < 1e-4f) return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
            up /= len;
            glm::vec3 fwd{0.0f, 0.0f, 1.0f};
            if (std::fabs(glm::dot(up, fwd)) > 0.96f) fwd = {1.0f, 0.0f, 0.0f};
            const glm::vec3 right = glm::normalize(glm::cross(up, fwd));
            const glm::vec3 orthoFwd = glm::normalize(glm::cross(right, up));
            glm::mat3 b(1.0f);
            b[0] = right; b[1] = up; b[2] = orthoFwd;
            return glm::normalize(glm::quat_cast(b));
        };
        auto drawLimbHitbox = [&](fps::assets::HumanoidBone slotA, fps::assets::HumanoidBone slotB,
                                  fps::assets::HumanoidBone fallbackB, const glm::vec3& fallbackCenter,
                                  const glm::vec3& sz, ImU32 col, bool isHead = false) {
            glm::vec3 pA{0.0f}, pB{0.0f};
            const bool hasA = getPrevBonePos(slotA, pA);
            bool hasB = getPrevBonePos(slotB, pB);
            if (!hasB && fallbackB != fps::assets::HumanoidBone::Count) hasB = getPrevBonePos(fallbackB, pB);
            if (isHead && hasB) {
                const glm::vec3 neckP = hasA ? pA : (pB - glm::vec3{0.0f, 0.14f, 0.0f});
                glm::vec3 up = pB - neckP;
                const float l = glm::length(up);
                up = (l > 1e-4f) ? (up / l) : glm::vec3{0.0f, 1.0f, 0.0f};
                drawOrientedWireBox(pB + up * 0.08f, buildSegRot(neckP, pB), sz, col);
            } else if (hasA && hasB) {
                drawOrientedWireBox((pA + pB) * 0.5f, buildSegRot(pA, pB), sz, col);
            } else {
                drawOrientedWireBox(fallbackCenter, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, sz, col);
            }
        };

        using HB = fps::assets::HumanoidBone;
        drawLimbHitbox(HB::Neck,      HB::Head,          HB::Count,        {0.0f, 1.62f, 0.0f},  {0.26f, 0.28f, 0.26f}, IM_COL32(255, 90, 80, 220),  true);  // Head
        drawLimbHitbox(HB::Hips,      HB::Chest,         HB::Spine,        {0.0f, 1.15f, 0.0f},  {0.50f, 0.62f, 0.26f}, IM_COL32(80, 210, 255, 190), false); // Torso
        drawLimbHitbox(HB::LeftHand,  HB::LeftUpperArm,  HB::LeftLowerArm, {-0.36f, 1.12f, 0.0f},{0.16f, 0.58f, 0.18f}, IM_COL32(130, 230, 140, 175),false); // Left Arm
        drawLimbHitbox(HB::RightHand, HB::RightUpperArm, HB::RightLowerArm,{ 0.36f, 1.12f, 0.0f},{0.16f, 0.58f, 0.18f}, IM_COL32(130, 230, 140, 175),false); // Right Arm
        drawLimbHitbox(HB::LeftFoot,  HB::LeftUpperLeg,  HB::LeftLowerLeg, {-0.14f, 0.42f, 0.0f},{0.18f, 0.84f, 0.20f}, IM_COL32(130, 230, 140, 175),false); // Left Leg
        drawLimbHitbox(HB::RightFoot, HB::RightUpperLeg, HB::RightLowerLeg,{ 0.14f, 0.42f, 0.0f},{0.18f, 0.84f, 0.20f}, IM_COL32(130, 230, 140, 175),false); // Right Leg
        dl->PopClipRect();
    }

    // 3D Skeleton bone overlay in Bind Pose Comparison mode (Cyan = Source Rig, Yellow = Target Rig)
    if (m_enemyCompareBindPoses && m_enemyShowSkeletonOverlay) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(imgPos, ImVec2(imgPos.x + imgSize.x, imgPos.y + imgSize.y), true);
        auto projectPt = [&](const glm::vec3& wp, ImVec2& out) -> bool {
            const glm::vec4 clip = vpMat * glm::vec4(wp, 1.0f);
            if (clip.w <= 0.01f) return false;
            const glm::vec3 ndc = glm::vec3(clip) / clip.w;
            out.x = imgPos.x + (ndc.x * 0.5f + 0.5f) * imgSize.x;
            out.y = imgPos.y + (0.5f - ndc.y * 0.5f) * imgSize.y;
            return true;
        };
        auto drawHumanoidSkeleton = [&](const std::array<glm::mat4, fps::assets::kMaxBones>& globs,
                                        const glm::mat4& worldM,
                                        const fps::assets::HumanoidRigMap& map,
                                        int boneCount,
                                        ImU32 lineCol, ImU32 dotCol) {
            using HB = fps::assets::HumanoidBone;
            static constexpr HB pairs[][2] = {
                {HB::Hips, HB::Spine}, {HB::Spine, HB::Chest}, {HB::Chest, HB::Neck}, {HB::Neck, HB::Head},
                {HB::Chest, HB::LeftShoulder}, {HB::LeftShoulder, HB::LeftUpperArm},
                {HB::LeftUpperArm, HB::LeftLowerArm}, {HB::LeftLowerArm, HB::LeftHand},
                {HB::Chest, HB::RightShoulder}, {HB::RightShoulder, HB::RightUpperArm},
                {HB::RightUpperArm, HB::RightLowerArm}, {HB::RightLowerArm, HB::RightHand},
                {HB::Hips, HB::LeftUpperLeg}, {HB::LeftUpperLeg, HB::LeftLowerLeg}, {HB::LeftLowerLeg, HB::LeftFoot},
                {HB::Hips, HB::RightUpperLeg}, {HB::RightUpperLeg, HB::RightLowerLeg}, {HB::RightLowerLeg, HB::RightFoot}
            };
            for (const auto& pr : pairs) {
                const int ia = map.boneIndices[static_cast<size_t>(pr[0])];
                const int ib = map.boneIndices[static_cast<size_t>(pr[1])];
                if (ia < 0 || ib < 0 || ia >= boneCount || ib >= boneCount) continue;
                const glm::vec3 pa = glm::vec3(worldM * globs[ia][3]);
                const glm::vec3 pb = glm::vec3(worldM * globs[ib][3]);
                ImVec2 sa, sb;
                if (projectPt(pa, sa) && projectPt(pb, sb)) {
                    dl->AddLine(sa, sb, lineCol, 2.5f);
                    dl->AddCircleFilled(sa, 3.5f, dotCol);
                    dl->AddCircleFilled(sb, 3.5f, dotCol);
                }
            }
        };
        if (m_enemyPrevHasSrcModel) {
            drawHumanoidSkeleton(m_enemyPrevSrcGlobalMats, m_enemyPrevSrcWorld, m_enemyEffSrcMap,
                                 static_cast<int>(m_enemyPrevSrcModel.GetSkeleton().bones.size()),
                                 IM_COL32(60, 225, 255, 240), IM_COL32(180, 248, 255, 255));
        }
        drawHumanoidSkeleton(m_enemyPrevGlobalMats, m_enemyPrevCharWorld, m_enemyEffDstMap,
                             static_cast<int>(m_enemyPrevCharModel.GetSkeleton().bones.size()),
                             IM_COL32(255, 220, 60, 240), IM_COL32(255, 245, 160, 255));
        dl->AddText(ImVec2(imgPos.x + 8.0f, imgPos.y + 8.0f), IM_COL32(60, 225, 255, 255), "CYAN = Source Anim Bind Pose");
        dl->AddText(ImVec2(imgPos.x + 8.0f, imgPos.y + 24.0f), IM_COL32(255, 220, 60, 255), "YELLOW = Target Adjusted Bind Pose");
        dl->PopClipRect();
    }

    // Interactive ImGuizmo for Weapon Socket or Muzzle Point (LMB dedicated to gizmo)
    if (m_enemyGizmoTarget != 0) {
        ImGuizmo::SetID(4301);
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(imgPos.x, imgPos.y, imgSize.x, imgSize.y);

        if (m_enemyGizmoTarget == 1) {
            glm::mat4 gizmoMat = m_enemyPrevWeaponWorld;
            const ImGuizmo::MODE gMode = (m_enemyGizmoOp == ImGuizmo::TRANSLATE) ? ImGuizmo::WORLD : ImGuizmo::LOCAL;
            if (ImGuizmo::Manipulate(glm::value_ptr(viewMat), glm::value_ptr(projMat),
                                     m_enemyGizmoOp, gMode, glm::value_ptr(gizmoMat))) {
                const glm::mat4 invSocket = glm::inverse(m_enemyPrevHandSocketWorld);
                const glm::mat4 localM = invSocket * gizmoMat;
                if (m_enemyGizmoOp == ImGuizmo::TRANSLATE) {
                    m_enemyEditCfg.weaponLocalPos = glm::vec3(localM[3]);
                } else if (m_enemyGizmoOp == ImGuizmo::SCALE) {
                    m_enemyEditCfg.weaponLocalScale = {
                        std::max(0.01f, glm::length(glm::vec3(localM[0]))),
                        std::max(0.01f, glm::length(glm::vec3(localM[1]))),
                        std::max(0.01f, glm::length(glm::vec3(localM[2])))
                    };
                } else if (m_enemyGizmoOp == ImGuizmo::ROTATE) {
                    // Extract YXZ Euler angles matching wepLocal = R_y * R_x * R_z
                    glm::vec3 c0 = glm::normalize(glm::vec3(localM[0]));
                    glm::vec3 c1 = glm::normalize(glm::vec3(localM[1]));
                    glm::vec3 c2 = glm::normalize(glm::vec3(localM[2]));
                    const float sinX = std::clamp(-c2.y, -1.0f, 1.0f);
                    const float rx = std::asin(sinX);
                    float ry = 0.0f, rz = 0.0f;
                    if (std::fabs(std::cos(rx)) > 1e-4f) {
                        ry = std::atan2(c2.x, c2.z);
                        rz = std::atan2(c0.y, c1.y);
                    } else {
                        ry = std::atan2(-c0.z, c0.x);
                        rz = 0.0f;
                    }
                    m_enemyEditCfg.weaponLocalRotDeg = {glm::degrees(rx), glm::degrees(ry), glm::degrees(rz)};
                }
            }
        } else if (m_enemyGizmoTarget == 2) {
            const glm::vec3 muzzleW = glm::vec3(m_enemyPrevWeaponWorld * glm::vec4(m_enemyEditCfg.weaponMuzzleLocalPos, 1.0f));
            glm::mat4 gizmoMat = glm::translate(glm::mat4(1.0f), muzzleW);
            if (ImGuizmo::Manipulate(glm::value_ptr(viewMat), glm::value_ptr(projMat),
                                     ImGuizmo::TRANSLATE, ImGuizmo::WORLD, glm::value_ptr(gizmoMat))) {
                const glm::vec3 newW = glm::vec3(gizmoMat[3]);
                m_enemyEditCfg.weaponMuzzleLocalPos = glm::vec3(glm::inverse(m_enemyPrevWeaponWorld) * glm::vec4(newW, 1.0f));
            }
        }
        ImGuizmo::SetID(0);
    }

    // Orbit / Pan / Zoom controls on preview (no InvisibleButton so ImGuizmo::CanActivate() stays unblocked!)
    if (previewHovered && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing()) {
        const ImGuiIO& io = ImGui::GetIO();
        if (std::abs(io.MouseWheel) > 0.001f) {
            m_enemyPrevDist = std::clamp(m_enemyPrevDist - io.MouseWheel * 0.25f, 0.6f, 12.0f);
        }
        const bool shiftHeld = io.KeyShift;
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right) && !shiftHeld) {
            m_enemyPrevYaw -= io.MouseDelta.x * 0.010f;
            m_enemyPrevPitch = std::clamp(m_enemyPrevPitch + io.MouseDelta.y * 0.010f, -1.35f, 1.35f);
        } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
                   (ImGui::IsMouseDragging(ImGuiMouseButton_Right) && shiftHeld)) {
            m_enemyPrevPan.x -= io.MouseDelta.x * 0.004f * m_enemyPrevDist;
            m_enemyPrevPan.y += io.MouseDelta.y * 0.004f * m_enemyPrevDist;
        }
    }

    ImGui::EndChild();
    ImGui::SameLine();

    // Right Pane: Tabbed Inspector (Model, Animations, Weapon Socket, AI & Shooting)
    ImGui::BeginChild("##EnemyInspPane", ImVec2(0.0f, 0.0f), true);
    if (ImGui::BeginTabBar("##EnemyEditorTabs")) {

        // TAB 1: Model & Transform
        if (ImGui::BeginTabItem("Model")) {
            if (ImGui::BeginCombo("Character Model", m_enemyEditCfg.modelPath.empty() ? "<None>" : m_enemyEditCfg.modelPath.c_str())) {
                for (const auto& mp : m_discoveredModels) {
                    if (ImGui::Selectable(mp.c_str(), mp == m_enemyEditCfg.modelPath)) {
                        m_enemyEditCfg.modelPath = mp;
                        ReloadEnemyEditorAssets(false);
                    }
                }
                ImGui::EndCombo();
            }

            if (ImGui::BeginCombo("Character Material", m_enemyEditCfg.materialPath.empty() ? "<Embedded>" : m_enemyEditCfg.materialPath.c_str())) {
                if (ImGui::Selectable("<Embedded>", m_enemyEditCfg.materialPath.empty())) {
                    m_enemyEditCfg.materialPath.clear();
                    ReloadEnemyEditorAssets(false);
                }
                for (const auto& entry : m_browserAssets) {
                    if (entry.category != "Materials") continue;
                    if (ImGui::Selectable(entry.relPath.c_str(), entry.relPath == m_enemyEditCfg.materialPath)) {
                        m_enemyEditCfg.materialPath = entry.relPath;
                        ReloadEnemyEditorAssets(false);
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::Separator();
            ImGui::DragFloat("Scale", &m_enemyEditCfg.scale, 0.002f, 0.005f, 5.0f, "%.4f");
            ImGui::DragFloat("Y Offset (Ground)", &m_enemyEditCfg.yOffset, 0.01f, -5.0f, 5.0f, "%.3f");
            ImGui::SliderFloat("Yaw Offset (deg)", &m_enemyEditCfg.yawOffsetDeg, -180.0f, 180.0f, "%.1f");
            ImGui::Checkbox("Skip Unskinned Submeshes (e.g. Cube.020)", &m_enemyEditCfg.skipUnskinnedSubmeshes);
            if (ImGui::Checkbox("Lock Root Motion XZ (In-Place)", &m_enemyEditCfg.lockRootXZ)) {
                ReloadEnemyEditorAssets(false);
            }

            if (ImGui::Button("Auto-Fit Height (1.80m)")) {
                float minY = 1e9f, maxY = -1e9f;
                for (const auto& sub : m_enemyPrevCharModel.GetSubMeshes()) {
                    if (m_enemyEditCfg.skipUnskinnedSubmeshes && !sub.isSkinned) continue;
                    minY = std::min(minY, sub.aabbMin.y);
                    maxY = std::max(maxY, sub.aabbMax.y);
                }
                if (maxY > minY + 1e-4f) {
                    m_enemyEditCfg.scale = 1.80f / (maxY - minY);
                    m_enemyEditCfg.yOffset = -minY * m_enemyEditCfg.scale;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset Camera")) {
                m_enemyPrevYaw = 0.35f;
                m_enemyPrevPitch = 0.16f;
                m_enemyPrevDist = 3.2f;
                m_enemyPrevPan = {0.0f, 0.95f};
            }

            const auto& skel = m_enemyPrevCharModel.GetSkeleton();
            ImGui::Separator();
            ImGui::TextDisabled("Submeshes: %zu | Bones: %zu | Retargeted Clips: %zu",
                                m_enemyPrevCharModel.GetSubMeshes().size(),
                                skel.bones.size(), skel.clips.size());
            ImGui::EndTabItem();
        }

        // TAB 2: Animations & State Machine
        if (ImGui::BeginTabItem("Animations")) {
            const auto& skel = m_enemyPrevCharModel.GetSkeleton();
            ImGui::Checkbox("Live State Machine Simulator", &m_enemyPrevUseStateMachine);
            ImGui::SameLine();
            if (ImGui::Button(m_enemyPrevPlaying ? "Pause" : "Play")) {
                m_enemyPrevPlaying = !m_enemyPrevPlaying;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90.0f);
            ImGui::SliderFloat("Speed", &m_enemyPrevAnimSpeed, 0.1f, 2.5f, "%.2fx");

            if (m_enemyPrevUseStateMachine) {
                // Live State Machine Telemetry
                ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.0f, 1.0f),
                                   "Base: %s (blend %.0f%%) | Upper: %s (%.0f%%) | Flinch: %.0f%%",
                                   fps::assets::GetAnimStateName(m_enemyPrevSm.GetCurrentState()),
                                   m_enemyPrevSm.GetBlendAlpha() * 100.0f,
                                   fps::assets::GetAnimStateName(m_enemyPrevSm.GetUpperActionState()),
                                   m_enemyPrevSm.GetUpperActionWeight() * 100.0f,
                                   m_enemyPrevSm.GetHitReactWeight() * 100.0f);
                if (!m_enemyPrevLastEvent.empty()) {
                    ImGui::TextDisabled("Last AnimEvent: %s", m_enemyPrevLastEvent.c_str());
                }

                // Locomotion & Posture Controls
                auto& p = m_enemyPrevSmParams;
                ImGui::SliderFloat("Move Fwd / Bwd", &p.moveForward, -1.0f, 1.0f, "%.2f");
                ImGui::SliderFloat("Move Left / Right", &p.moveRight, -1.0f, 1.0f, "%.2f");
                const float vecMag = std::clamp(std::sqrt(p.moveForward * p.moveForward + p.moveRight * p.moveRight), 0.0f, 1.0f);
                if (ImGui::SliderFloat("Speed Norm", &p.speed, 0.0f, 1.0f, "%.2f")) {
                    // User manually scrubbed speed
                } else if (vecMag > 0.05f && p.speed < 0.05f) {
                    p.speed = vecMag * 0.5f;
                }
                float aimPitchDeg = glm::degrees(p.aimPitchRad);
                float aimYawDeg = glm::degrees(p.aimYawRad);
                if (ImGui::SliderFloat("Aim Pitch (deg)", &aimPitchDeg, -35.0f, 35.0f, "%.0f")) {
                    p.aimPitchRad = glm::radians(aimPitchDeg);
                }
                if (ImGui::SliderFloat("Aim Yaw (deg)", &aimYawDeg, -45.0f, 45.0f, "%.0f")) {
                    p.aimYawRad = glm::radians(aimYawDeg);
                }

                ImGui::Checkbox("Alert", &p.alert);
                ImGui::SameLine();
                ImGui::Checkbox("Crouch", &p.crouching);
                ImGui::SameLine();
                ImGui::Checkbox("Sprint", &p.sprinting);
                ImGui::SameLine();
                ImGui::Checkbox("In Cover", &p.inCover);

                int peekIdx = static_cast<int>(p.coverPeek);
                const char* peekNames[] = {"None", "Peek Left", "Peek Right", "Peek Up"};
                ImGui::SetNextItemWidth(130.0f);
                if (ImGui::Combo("Cover Peek", &peekIdx, peekNames, 4)) {
                    p.coverPeek = static_cast<fps::assets::CoverPeekDir>(peekIdx);
                }
                ImGui::SameLine();
                ImGui::Checkbox("Firing", &p.firing);
                ImGui::SameLine();
                ImGui::Checkbox("Dead", &p.dead);

                // One-shot Action Triggers
                if (ImGui::Button("Reload"))     m_enemyPrevSm.TriggerReload();
                ImGui::SameLine();
                if (ImGui::Button("Grenade"))    m_enemyPrevSm.TriggerGrenadeThrow();
                ImGui::SameLine();
                if (ImGui::Button("Melee"))      m_enemyPrevSm.TriggerMelee();
                ImGui::SameLine();
                if (ImGui::Button("Vault"))      m_enemyPrevSm.TriggerVault();

                if (ImGui::Button("Hit L"))      m_enemyPrevSm.TriggerHitReact(-1);
                ImGui::SameLine();
                if (ImGui::Button("Hit C"))      m_enemyPrevSm.TriggerHitReact(0);
                ImGui::SameLine();
                if (ImGui::Button("Hit R"))      m_enemyPrevSm.TriggerHitReact(1);
                ImGui::SameLine();
                if (ImGui::Button("Death Alt"))  { m_enemyPrevSm.TriggerDeath(1); p.dead = true; }
                ImGui::SameLine();
                if (ImGui::Button("Reset SM"))   { m_enemyPrevSm.Reset(); p = fps::assets::AnimParams{}; m_enemyPrevLastEvent.clear(); }
            } else {
                const char* stateNames[] = {"Bind Pose", "Idle", "Walk", "Run", "Fire", "Reload", "Death"};
                ImGui::Combo("Preview State", &m_enemyPrevStateIdx, stateNames, 7);
                if (ImGui::Button("Restart")) {
                    m_enemyPrevAnimTime = 0.0f;
                }
                float curDur = 1.0f;
                if (m_enemyPrevStateIdx > 0) {
                    const std::string* tn = nullptr;
                    if (m_enemyPrevStateIdx == 1) tn = &m_enemyEditCfg.clipIdle;
                    else if (m_enemyPrevStateIdx == 2) tn = &m_enemyEditCfg.clipWalk;
                    else if (m_enemyPrevStateIdx == 3) tn = &m_enemyEditCfg.clipRun;
                    else if (m_enemyPrevStateIdx == 4) tn = &m_enemyEditCfg.clipFire;
                    else if (m_enemyPrevStateIdx == 5) tn = &m_enemyEditCfg.clipReload;
                    else if (m_enemyPrevStateIdx == 6) tn = &m_enemyEditCfg.clipDeath;
                    if (tn) {
                        for (const auto& c : skel.clips) {
                            if (c.name == *tn) { curDur = std::max(c.duration, 0.01f); break; }
                        }
                    }
                }
                ImGui::SliderFloat("Time (s)", &m_enemyPrevAnimTime, 0.0f, curDur, "%.2f s");
            }

            ImGui::Separator();
            ImGui::Text("Clip-to-State Mapping:");
            auto drawClipPicker = [&](const char* label, std::string& clipName) {
                if (ImGui::BeginCombo(label, clipName.empty() ? "<None>" : clipName.c_str())) {
                    if (ImGui::Selectable("<None>", clipName.empty())) {
                        clipName.clear();
                        ReloadEnemyEditorAssets(false);
                    }
                    for (const auto& cn : m_enemyDiscoveredClips) {
                        if (ImGui::Selectable(cn.c_str(), cn == clipName)) {
                            clipName = cn;
                            ReloadEnemyEditorAssets(false);
                        }
                    }
                    ImGui::EndCombo();
                }
            };

            if (ImGui::CollapsingHeader("Locomotion (4-Way Walk/Run & Sprint)", ImGuiTreeNodeFlags_DefaultOpen)) {
                drawClipPicker("Idle (Alert)",   m_enemyEditCfg.clipIdle);
                drawClipPicker("Idle (Relaxed)", m_enemyEditCfg.clipIdleRelaxed);
                drawClipPicker("Walk Fwd",       m_enemyEditCfg.clipWalk);
                drawClipPicker("Walk Bwd",       m_enemyEditCfg.clipWalkBwd);
                drawClipPicker("Walk Left",      m_enemyEditCfg.clipWalkLeft);
                drawClipPicker("Walk Right",     m_enemyEditCfg.clipWalkRight);
                drawClipPicker("Run Fwd",        m_enemyEditCfg.clipRun);
                drawClipPicker("Run Bwd",        m_enemyEditCfg.clipRunBwd);
                drawClipPicker("Run Left",       m_enemyEditCfg.clipRunLeft);
                drawClipPicker("Run Right",      m_enemyEditCfg.clipRunRight);
                drawClipPicker("Sprint",         m_enemyEditCfg.clipSprint);
            }
            if (ImGui::CollapsingHeader("Crouch, Cover & Traversal")) {
                drawClipPicker("Crouch Idle",      m_enemyEditCfg.clipCrouchIdle);
                drawClipPicker("Crouch Walk",      m_enemyEditCfg.clipCrouchWalk);
                drawClipPicker("Idle -> Crouch",   m_enemyEditCfg.clipIdleToCrouch);
                drawClipPicker("Crouch -> Idle",   m_enemyEditCfg.clipCrouchToIdle);
                drawClipPicker("Cover Peek Left",  m_enemyEditCfg.clipCoverPeekLeft);
                drawClipPicker("Cover Peek Right", m_enemyEditCfg.clipCoverPeekRight);
                drawClipPicker("Cover Peek Up",    m_enemyEditCfg.clipCoverPeekUp);
                drawClipPicker("Vault (1m Cover)", m_enemyEditCfg.clipVault);
            }
            if (ImGui::CollapsingHeader("Combat Actions (Upper-Body Masked)")) {
                drawClipPicker("Fire Clip",     m_enemyEditCfg.clipFire);
                drawClipPicker("Reload Clip",   m_enemyEditCfg.clipReload);
                drawClipPicker("Throw Grenade", m_enemyEditCfg.clipThrowGrenade);
                drawClipPicker("Melee Bash",    m_enemyEditCfg.clipMelee);
                if (ImGui::BeginCombo("Upper-Body Mask Bone", m_enemyEditCfg.upperBodyMaskBone.empty() ? "<Auto>" : m_enemyEditCfg.upperBodyMaskBone.c_str())) {
                    for (const auto& b : skel.bones) {
                        if (ImGui::Selectable(b.name.c_str(), b.name == m_enemyEditCfg.upperBodyMaskBone)) {
                            m_enemyEditCfg.upperBodyMaskBone = b.name;
                            ReloadEnemyEditorAssets(false);
                        }
                    }
                    ImGui::EndCombo();
                }
            }
            if (ImGui::CollapsingHeader("Hit Reactions & Death Variants")) {
                drawClipPicker("Hit React Center", m_enemyEditCfg.clipHitReactCenter);
                drawClipPicker("Hit React Left",   m_enemyEditCfg.clipHitReactLeft);
                drawClipPicker("Hit React Right",  m_enemyEditCfg.clipHitReactRight);
                drawClipPicker("Death Clip",       m_enemyEditCfg.clipDeath);
                drawClipPicker("Death Alt Clip",   m_enemyEditCfg.clipDeathAlt);
            }

            ImGui::Separator();
            ImGui::Text("Animation Source FBX Files (%zu):", m_enemyEditCfg.animationSources.size());
            for (size_t i = 0; i < m_enemyEditCfg.animationSources.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::BulletText("%s", m_enemyEditCfg.animationSources[i].c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("X")) {
                    m_enemyEditCfg.animationSources.erase(m_enemyEditCfg.animationSources.begin() + static_cast<ptrdiff_t>(i));
                    ReloadEnemyEditorAssets(false);
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            if (ImGui::BeginCombo("+ Add Anim Source FBX", "<Select Model>")) {
                for (const auto& mp : m_discoveredModels) {
                    if (ImGui::Selectable(mp.c_str(), false)) {
                        if (std::find(m_enemyEditCfg.animationSources.begin(), m_enemyEditCfg.animationSources.end(), mp) == m_enemyEditCfg.animationSources.end()) {
                            m_enemyEditCfg.animationSources.push_back(mp);
                            ReloadEnemyEditorAssets(false);
                        }
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::EndTabItem();
        }

        // TAB 3: Rig / Bone Mapping (Manual + Auto + Bind Pose Alignment)
        if (ImGui::BeginTabItem("Rig Mapping")) {
            ImGui::Text("Bind Pose Alignment (Match Yellow Target -> Cyan Source):");
            if (ImGui::Button(m_enemyCompareBindPoses ? "Exit Bind Pose Compare & Apply" : "Visualize Source vs Target Bind Pose", ImVec2(-1.0f, 26.0f))) {
                m_enemyCompareBindPoses = !m_enemyCompareBindPoses;
                if (!m_enemyCompareBindPoses) {
                    ReloadEnemyEditorAssets(false);
                }
            }

            bool needRetarget = false;
            if (ImGui::SliderFloat("Source Facing Yaw (deg)", &m_enemyEditCfg.sourceYawOffsetDeg, -180.0f, 180.0f, "%.0f")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SmallButton("0°"))    { m_enemyEditCfg.sourceYawOffsetDeg = 0.0f;    if (!m_enemyCompareBindPoses) needRetarget = true; } ImGui::SameLine();
            if (ImGui::SmallButton("90°"))   { m_enemyEditCfg.sourceYawOffsetDeg = 90.0f;   if (!m_enemyCompareBindPoses) needRetarget = true; } ImGui::SameLine();
            if (ImGui::SmallButton("-90°"))  { m_enemyEditCfg.sourceYawOffsetDeg = -90.0f;  if (!m_enemyCompareBindPoses) needRetarget = true; } ImGui::SameLine();
            if (ImGui::SmallButton("180°"))  { m_enemyEditCfg.sourceYawOffsetDeg = 180.0f;  if (!m_enemyCompareBindPoses) needRetarget = true; }

            ImGui::Separator();
            ImGui::Text("Upper Arms Bind Adjustment (Symmetric L/R):");
            float upperUpDown = m_enemyEditCfg.upperArmRestRotDeg.z + m_enemyEditCfg.armRestAngleDeg;
            if (ImGui::SliderFloat("Upper Arm Up/Down (Z)", &upperUpDown, -90.0f, 90.0f, "%.1f deg")) {
                m_enemyEditCfg.armRestAngleDeg = 0.0f;
                m_enemyEditCfg.upperArmRestRotDeg.z = upperUpDown;
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SliderFloat("Upper Arm Fwd/Back (Y)", &m_enemyEditCfg.upperArmRestRotDeg.y, -90.0f, 90.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SliderFloat("Upper Arm Twist (X)", &m_enemyEditCfg.upperArmRestRotDeg.x, -180.0f, 180.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }

            ImGui::Text("Lower Arms / Forearms Bind Adjustment (Symmetric L/R):");
            if (ImGui::SliderFloat("Forearm Up/Down (Z)", &m_enemyEditCfg.lowerArmRestRotDeg.z, -90.0f, 90.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SliderFloat("Forearm Fwd/Back (Y)", &m_enemyEditCfg.lowerArmRestRotDeg.y, -90.0f, 90.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SliderFloat("Forearm Twist (X)", &m_enemyEditCfg.lowerArmRestRotDeg.x, -180.0f, 180.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }

            ImGui::Text("Hands / Wrists Bind Adjustment (Symmetric L/R):");
            if (ImGui::SliderFloat("Hand Up/Down (Z)", &m_enemyEditCfg.handRestRotDeg.z, -90.0f, 90.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SliderFloat("Hand Fwd/Back (Y)", &m_enemyEditCfg.handRestRotDeg.y, -90.0f, 90.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SliderFloat("Hand Twist (X)", &m_enemyEditCfg.handRestRotDeg.x, -180.0f, 180.0f, "%.1f deg")) {
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            if (ImGui::SmallButton("Reset Arm & Hand Adjustments")) {
                m_enemyEditCfg.armRestAngleDeg = 0.0f;
                m_enemyEditCfg.upperArmRestRotDeg = {0.0f, 0.0f, 0.0f};
                m_enemyEditCfg.lowerArmRestRotDeg = {0.0f, 0.0f, 0.0f};
                m_enemyEditCfg.handRestRotDeg = {0.0f, 0.0f, 0.0f};
                if (!m_enemyCompareBindPoses) needRetarget = true;
            }
            ImGui::Separator();

            if (ImGui::Button("Auto-Map Both")) {
                for (auto& s : m_enemyEditCfg.sourceRigOverrides) s.clear();
                for (auto& s : m_enemyEditCfg.targetRigOverrides) s.clear();
                needRetarget = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Swap L <-> R")) {
                auto swapPair = [&](fps::assets::HumanoidBone a, fps::assets::HumanoidBone b) {
                    const size_t ia = static_cast<size_t>(a);
                    const size_t ib = static_cast<size_t>(b);
                    const auto& dstSkel = m_enemyPrevCharModel.GetSkeleton();
                    auto getEffective = [&](size_t idx) -> std::string {
                        if (!m_enemyEditCfg.targetRigOverrides[idx].empty()) return m_enemyEditCfg.targetRigOverrides[idx];
                        const int bi = m_enemyAutoDstMap.boneIndices[idx];
                        return (bi >= 0 && bi < static_cast<int>(dstSkel.bones.size())) ? dstSkel.bones[bi].name : "__NONE__";
                    };
                    const std::string va = getEffective(ia);
                    const std::string vb = getEffective(ib);
                    m_enemyEditCfg.targetRigOverrides[ia] = vb;
                    m_enemyEditCfg.targetRigOverrides[ib] = va;
                };
                swapPair(fps::assets::HumanoidBone::LeftShoulder, fps::assets::HumanoidBone::RightShoulder);
                swapPair(fps::assets::HumanoidBone::LeftUpperArm, fps::assets::HumanoidBone::RightUpperArm);
                swapPair(fps::assets::HumanoidBone::LeftLowerArm, fps::assets::HumanoidBone::RightLowerArm);
                swapPair(fps::assets::HumanoidBone::LeftHand,     fps::assets::HumanoidBone::RightHand);
                swapPair(fps::assets::HumanoidBone::LeftUpperLeg, fps::assets::HumanoidBone::RightUpperLeg);
                swapPair(fps::assets::HumanoidBone::LeftLowerLeg, fps::assets::HumanoidBone::RightLowerLeg);
                swapPair(fps::assets::HumanoidBone::LeftFoot,     fps::assets::HumanoidBone::RightFoot);
                needRetarget = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Re-Retarget Now")) {
                needRetarget = true;
            }

            ImGui::Separator();
            const auto& dstSkel = m_enemyPrevCharModel.GetSkeleton();
            if (ImGui::BeginTable("##RigMapTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 0.0f))) {
                ImGui::TableSetupColumn("Humanoid Slot", ImGuiTableColumnFlags_WidthFixed, 115.0f);
                ImGui::TableSetupColumn("Anim Source Bone", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Character Target Bone", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();

                for (size_t s = 0; s < fps::assets::kHumanoidBoneCount; ++s) {
                    const char* slotName = fps::assets::GetHumanoidBoneName(static_cast<fps::assets::HumanoidBone>(s));
                    ImGui::TableNextRow();
                    ImGui::PushID(static_cast<int>(s));

                    // Effective source / target names
                    const int autoSrcIdx = m_enemyAutoSrcMap.boneIndices[s];
                    const std::string autoSrcName = (autoSrcIdx >= 0 && autoSrcIdx < static_cast<int>(m_enemySrcBoneNames.size()))
                        ? m_enemySrcBoneNames[autoSrcIdx] : "<None>";
                    const std::string& srcOv = m_enemyEditCfg.sourceRigOverrides[s];
                    const bool srcMapped = (srcOv != "__NONE__") && (!srcOv.empty() || autoSrcIdx >= 0);

                    const int autoDstIdx = m_enemyAutoDstMap.boneIndices[s];
                    const std::string autoDstName = (autoDstIdx >= 0 && autoDstIdx < static_cast<int>(dstSkel.bones.size()))
                        ? dstSkel.bones[autoDstIdx].name : "<None>";
                    const std::string& dstOv = m_enemyEditCfg.targetRigOverrides[s];
                    const bool dstMapped = (dstOv != "__NONE__") && (!dstOv.empty() || autoDstIdx >= 0);

                    ImGui::TableSetColumnIndex(0);
                    const ImVec4 col = (srcMapped && dstMapped) ? ImVec4(0.45f, 0.92f, 0.55f, 1.0f)
                        : ((srcMapped || dstMapped) ? ImVec4(0.95f, 0.78f, 0.30f, 1.0f) : ImVec4(0.55f, 0.55f, 0.58f, 1.0f));
                    ImGui::TextColored(col, "%s", slotName);

                    ImGui::TableSetColumnIndex(1);
                    const std::string srcLabel = srcOv.empty() ? ("Auto: " + autoSrcName)
                        : (srcOv == "__NONE__" ? "<Unmapped>" : srcOv);
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::BeginCombo("##SrcBone", srcLabel.c_str())) {
                        if (ImGui::Selectable(("Auto (" + autoSrcName + ")").c_str(), srcOv.empty())) {
                            m_enemyEditCfg.sourceRigOverrides[s].clear();
                            needRetarget = true;
                        }
                        if (ImGui::Selectable("<Unmapped>", srcOv == "__NONE__")) {
                            m_enemyEditCfg.sourceRigOverrides[s] = "__NONE__";
                            needRetarget = true;
                        }
                        for (const auto& bn : m_enemySrcBoneNames) {
                            if (ImGui::Selectable(bn.c_str(), srcOv == bn)) {
                                m_enemyEditCfg.sourceRigOverrides[s] = bn;
                                needRetarget = true;
                            }
                        }
                        ImGui::EndCombo();
                    }

                    ImGui::TableSetColumnIndex(2);
                    const std::string dstLabel = dstOv.empty() ? ("Auto: " + autoDstName)
                        : (dstOv == "__NONE__" ? "<Unmapped>" : dstOv);
                    ImGui::SetNextItemWidth(-1.0f);
                    if (ImGui::BeginCombo("##DstBone", dstLabel.c_str())) {
                        if (ImGui::Selectable(("Auto (" + autoDstName + ")").c_str(), dstOv.empty())) {
                            m_enemyEditCfg.targetRigOverrides[s].clear();
                            needRetarget = true;
                        }
                        if (ImGui::Selectable("<Unmapped>", dstOv == "__NONE__")) {
                            m_enemyEditCfg.targetRigOverrides[s] = "__NONE__";
                            needRetarget = true;
                        }
                        for (const auto& b : dstSkel.bones) {
                            if (ImGui::Selectable(b.name.c_str(), dstOv == b.name)) {
                                m_enemyEditCfg.targetRigOverrides[s] = b.name;
                                needRetarget = true;
                            }
                        }
                        ImGui::EndCombo();
                    }

                    ImGui::PopID();
                }
                ImGui::EndTable();
            }

            if (needRetarget) {
                ReloadEnemyEditorAssets(false);
            }
            ImGui::EndTabItem();
        }

        // TAB 4: Weapon & Hand Socket
        if (ImGui::BeginTabItem("Weapon Socket")) {
            if (ImGui::BeginCombo("Weapon Model", m_enemyEditCfg.weaponModelPath.empty() ? "<None>" : m_enemyEditCfg.weaponModelPath.c_str())) {
                if (ImGui::Selectable("<None>", m_enemyEditCfg.weaponModelPath.empty())) {
                    m_enemyEditCfg.weaponModelPath.clear();
                    ReloadEnemyEditorAssets(false);
                }
                for (const auto& mp : m_discoveredModels) {
                    if (ImGui::Selectable(mp.c_str(), mp == m_enemyEditCfg.weaponModelPath)) {
                        m_enemyEditCfg.weaponModelPath = mp;
                        ReloadEnemyEditorAssets(false);
                    }
                }
                ImGui::EndCombo();
            }

            if (ImGui::BeginCombo("Weapon Material", m_enemyEditCfg.weaponMaterialPath.empty() ? "<Embedded>" : m_enemyEditCfg.weaponMaterialPath.c_str())) {
                if (ImGui::Selectable("<Embedded>", m_enemyEditCfg.weaponMaterialPath.empty())) {
                    m_enemyEditCfg.weaponMaterialPath.clear();
                    ReloadEnemyEditorAssets(false);
                }
                for (const auto& entry : m_browserAssets) {
                    if (entry.category != "Materials") continue;
                    if (ImGui::Selectable(entry.relPath.c_str(), entry.relPath == m_enemyEditCfg.weaponMaterialPath)) {
                        m_enemyEditCfg.weaponMaterialPath = entry.relPath;
                        ReloadEnemyEditorAssets(false);
                    }
                }
                ImGui::EndCombo();
            }

            const auto& skel = m_enemyPrevCharModel.GetSkeleton();
            if (ImGui::BeginCombo("Attach Bone", m_enemyEditCfg.weaponAttachBone.empty() ? "<Auto>" : m_enemyEditCfg.weaponAttachBone.c_str())) {
                for (int bi = 0; bi < static_cast<int>(skel.bones.size()); ++bi) {
                    if (ImGui::Selectable(skel.bones[bi].name.c_str(), skel.bones[bi].name == m_enemyEditCfg.weaponAttachBone)) {
                        m_enemyEditCfg.weaponAttachBone = skel.bones[bi].name;
                        m_enemyPrevAttachBoneIdx = bi;
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::Separator();
            ImGui::TextDisabled("Drag the 3D Gizmo in the preview or fine-tune below:");
            ImGui::DragFloat3("Socket Pos (m)", glm::value_ptr(m_enemyEditCfg.weaponLocalPos), 0.005f, -2.0f, 2.0f, "%.3f");
            ImGui::DragFloat3("Socket Rot (deg)", glm::value_ptr(m_enemyEditCfg.weaponLocalRotDeg), 0.5f, -180.0f, 180.0f, "%.1f");
            ImGui::DragFloat3("Socket Scale", glm::value_ptr(m_enemyEditCfg.weaponLocalScale), 0.005f, 0.01f, 5.0f, "%.3f");
            ImGui::Separator();
            ImGui::DragFloat3("Muzzle Local Pos", glm::value_ptr(m_enemyEditCfg.weaponMuzzleLocalPos), 0.02f, -10.0f, 10.0f, "%.3f");
            ImGui::EndTabItem();
        }

        // TAB 4: AI, Health & Shooting
        if (ImGui::BeginTabItem("AI & Combat")) {
            ImGui::Text("Health & Respawn");
            ImGui::DragFloat("Max Health", &m_enemyEditCfg.maxHealth, 2.0f, 10.0f, 2000.0f, "%.0f");
            ImGui::DragFloat("Respawn Delay (s)", &m_enemyEditCfg.respawnDelay, 0.1f, 0.5f, 60.0f, "%.1f");
            ImGui::DragFloat("Death Anim Duration (s)", &m_enemyEditCfg.deathAnimDuration, 0.1f, 0.0f, 10.0f, "%.1f");

            ImGui::Separator();
            ImGui::Text("AI Movement & Awareness");
            ImGui::DragFloat("Patrol Speed (m/s)", &m_enemyEditCfg.patrolSpeed, 0.1f, 0.2f, 12.0f, "%.2f");
            ImGui::DragFloat("Engage Speed (m/s)", &m_enemyEditCfg.engageSpeed, 0.1f, 0.2f, 12.0f, "%.2f");
            ImGui::DragFloat("Cover Speed (m/s)", &m_enemyEditCfg.coverSpeed, 0.1f, 0.2f, 12.0f, "%.2f");
            ImGui::DragFloat("Sight Range (m)", &m_enemyEditCfg.sightRange, 0.5f, 2.0f, 120.0f, "%.1f");
            ImGui::SliderFloat("Seek Cover HP %", &m_enemyEditCfg.coverHealthThreshold, 0.0f, 0.95f, "%.2f");

            ImGui::Separator();
            ImGui::Text("Shooting Settings");
            ImGui::DragFloat("Fire Cooldown Min (s)", &m_enemyEditCfg.fireCooldownMin, 0.05f, 0.1f, 10.0f, "%.2f");
            ImGui::DragFloat("Fire Cooldown Max (s)", &m_enemyEditCfg.fireCooldownMax, 0.05f, 0.1f, 10.0f, "%.2f");
            if (m_enemyEditCfg.fireCooldownMax < m_enemyEditCfg.fireCooldownMin) {
                m_enemyEditCfg.fireCooldownMax = m_enemyEditCfg.fireCooldownMin;
            }
            ImGui::DragFloat("Damage Per Shot", &m_enemyEditCfg.damagePerShot, 0.5f, 0.0f, 200.0f, "%.1f");
            ImGui::SliderFloat("Accuracy (Hit Chance)", &m_enemyEditCfg.hitChance, 0.0f, 1.0f, "%.2f");
            ImGui::SliderFloat("Shot Spread", &m_enemyEditCfg.shotSpread, 0.0f, 0.25f, "%.3f");

            ImGui::Separator();
            ImGui::Text("Cover Combat, Bursts & Squad Tactics");
            ImGui::DragInt("Magazine Size", &m_enemyEditCfg.magSize, 1, 1, 200);
            ImGui::DragInt("Burst Min Rounds", &m_enemyEditCfg.burstMin, 1, 1, 20);
            ImGui::DragInt("Burst Max Rounds", &m_enemyEditCfg.burstMax, 1, 1, 20);
            if (m_enemyEditCfg.burstMax < m_enemyEditCfg.burstMin) m_enemyEditCfg.burstMax = m_enemyEditCfg.burstMin;
            ImGui::DragFloat("Burst Shot Interval (s)", &m_enemyEditCfg.burstShotInterval, 0.01f, 0.05f, 1.0f, "%.2f");
            ImGui::DragFloat("Cover Hide Min (s)", &m_enemyEditCfg.coverHideMin, 0.05f, 0.2f, 8.0f, "%.2f");
            ImGui::DragFloat("Cover Hide Max (s)", &m_enemyEditCfg.coverHideMax, 0.05f, 0.2f, 10.0f, "%.2f");
            if (m_enemyEditCfg.coverHideMax < m_enemyEditCfg.coverHideMin) m_enemyEditCfg.coverHideMax = m_enemyEditCfg.coverHideMin;
            ImGui::DragFloat("Cover Peek Min (s)", &m_enemyEditCfg.coverPeekMin, 0.05f, 0.3f, 8.0f, "%.2f");
            ImGui::DragFloat("Cover Peek Max (s)", &m_enemyEditCfg.coverPeekMax, 0.05f, 0.3f, 10.0f, "%.2f");
            if (m_enemyEditCfg.coverPeekMax < m_enemyEditCfg.coverPeekMin) m_enemyEditCfg.coverPeekMax = m_enemyEditCfg.coverPeekMin;
            ImGui::SliderFloat("Suppression Threshold", &m_enemyEditCfg.suppressionThreshold, 0.1f, 1.0f, "%.2f");
            ImGui::DragFloat("Preferred Range Min (m)", &m_enemyEditCfg.preferredRangeMin, 0.5f, 2.0f, 40.0f, "%.1f");
            ImGui::DragFloat("Preferred Range Max (m)", &m_enemyEditCfg.preferredRangeMax, 0.5f, 4.0f, 80.0f, "%.1f");
            if (m_enemyEditCfg.preferredRangeMax < m_enemyEditCfg.preferredRangeMin) m_enemyEditCfg.preferredRangeMax = m_enemyEditCfg.preferredRangeMin;
            ImGui::DragFloat("Squad Alert Radius (m)", &m_enemyEditCfg.squadAlertRadius, 0.5f, 2.0f, 60.0f, "%.1f");
            ImGui::DragFloat("Melee Range (m)", &m_enemyEditCfg.meleeRange, 0.05f, 0.8f, 4.0f, "%.2f");
            ImGui::DragFloat("Melee Damage", &m_enemyEditCfg.meleeDamage, 1.0f, 0.0f, 150.0f, "%.0f");
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }
    ImGui::EndChild();

    ImGui::End();
}

} // namespace fps::editor
