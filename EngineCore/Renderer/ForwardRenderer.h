#pragma once

#include "Platform/InputState.h"
#include "Renderer/Frustum.h"
#include "Renderer/Shader.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <vector>

namespace fps::renderer {

class Camera;
struct GpuMaterial;
class Mesh;
class Model;
class Texture;

struct DrawCommand {
    const Mesh* mesh = nullptr;
    const Texture* texture = nullptr;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    const Texture* lightmap = nullptr; // Non-null for baked static level geometry
    const GpuMaterial* material = nullptr; // Optional PBR-lite material
    float boundingRadius = 0.0f;       // <= 0 auto-estimated from model scale
};

struct SkinnedDrawCommand {
    const Model* modelAsset = nullptr;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    const glm::mat4* boneMatrices = nullptr;
    int boneCount = 0;
    int subMeshIndex = -1; // -1 draws all submeshes; >= 0 draws only that specific submesh
    const GpuMaterial* materialOverride = nullptr; // Optional per-entity .mat.json PBR material override
};

struct RenderStats {
    uint32_t submittedWorld = 0;
    uint32_t culledWorld = 0;
    uint32_t shadowDrawCalls = 0;
    uint32_t worldDrawCalls = 0;
    uint32_t viewmodelDrawCalls = 0;
};

struct HudParams {
    float spreadDegrees = 1.0f;
    float adsAlpha = 0.0f;
    bool isSniperScope = false;
    float hitmarkerAlpha = 0.0f;
    bool hitmarkerHeadshot = false;
    int ammoInMag = 0;
    int magSize = 1;
    bool reloading = false;
    float reloadProgress = 0.0f;
    float playerHealthFrac = 1.0f;
    float damageFlashAlpha = 0.0f;
    bool aimAssistLocked = false;
    bool drawLegacyBars = false;
};

class ForwardRenderer {
public:
    bool Initialize();
    void Shutdown();

    void SetViewport(int width, int height);
    void SetDirectionalLight(const glm::vec3& direction, const glm::vec3& color);
    void SetShadowsEnabled(bool enabled) { m_shadowsEnabled = enabled; }
    [[nodiscard]] bool IsShadowsEnabled() const { return m_shadowsEnabled; }
    void SetLightmapWorldBounds(const glm::vec4& boundsXZ) { m_lightmapBounds = boundsXZ; }
    [[nodiscard]] const glm::vec3& GetDirectionalLightDir() const { return m_lightDir; }
    [[nodiscard]] const glm::vec3& GetDirectionalLightColor() const { return m_lightColor; }

    void BeginFrame();
    void Submit(const DrawCommand& cmd);
    void SubmitSkinned(const SkinnedDrawCommand& cmd);
    void SubmitViewmodel(const DrawCommand& cmd);
    void SubmitViewmodelSkinned(const SkinnedDrawCommand& cmd);

    // Dual-pass flush with frustum culling, baked lightmaps, and GPU-instanced draw-call batching
    void Flush(const Camera& camera, float viewmodelFovDegrees = 60.0f);

    // Lightweight 2D screen-space HUD (crosshair, hitmarker, ammo, health)
    void RenderHud(const HudParams& hud);

    // Translucent mobile Touch HUD overlay (floating joystick + action buttons)
    void RenderTouchHud(const platform::TouchHudState& touchHud);

    [[nodiscard]] const RenderStats& GetLastFrameStats() const { return m_stats; }

private:
    struct InstanceData {
        glm::mat4 model{1.0f};
        glm::vec4 tint{1.0f};
    };

    void DrawHudRect(float cxNdc, float cyNdc, float wNdc, float hNdc, const glm::vec4& color);
    bool InitializeShadowMap();
    void DestroyShadowMap();
    glm::mat4 RenderShadowPass(const Camera& camera);
    uint32_t FlushShadowQueue(std::vector<DrawCommand>& queue);
    uint32_t FlushBatchedQueue(std::vector<DrawCommand>& queue);

    static constexpr size_t kMaxInstancesPerBatch = 512;
#if defined(FPS_USE_GLES3)
    static constexpr int kShadowMapSize = 1024;
#else
    static constexpr int kShadowMapSize = 2048;
#endif

    Shader m_litShader;
    int32_t m_uViewProj = -1;
    int32_t m_uLightSpaceMat = -1;
    int32_t m_uCameraPos = -1;
    int32_t m_uLightDir = -1;
    int32_t m_uLightColor = -1;
    int32_t m_uAlbedo = -1;
    int32_t m_uLightmap = -1;
    int32_t m_uNormalMap = -1;
    int32_t m_uOrmMap = -1;
    int32_t m_uEmissiveMap = -1;
    int32_t m_uShadowMap = -1;
    int32_t m_uUseLightmap = -1;
    int32_t m_uUseShadows = -1;
    int32_t m_uLightmapBounds = -1;
    int32_t m_uPbrParams = -1;
    int32_t m_uPbrFlags = -1;
    int32_t m_uEmissiveColor = -1;

    Shader m_skinnedShader;
    int32_t m_uSkinViewProj = -1;
    int32_t m_uSkinLightSpaceMat = -1;
    int32_t m_uSkinModel = -1;
    int32_t m_uSkinCameraPos = -1;
    int32_t m_uSkinLightDir = -1;
    int32_t m_uSkinLightColor = -1;
    int32_t m_uSkinTint = -1;
    int32_t m_uSkinAlbedo = -1;
    int32_t m_uSkinNormalMap = -1;
    int32_t m_uSkinOrmMap = -1;
    int32_t m_uSkinEmissiveMap = -1;
    int32_t m_uSkinShadowMap = -1;
    int32_t m_uSkinUseShadows = -1;
    int32_t m_uSkinPbrParams = -1;
    int32_t m_uSkinPbrFlags = -1;
    int32_t m_uSkinEmissiveColor = -1;
    int32_t m_uSkinUseBones = -1;
    int32_t m_uSkinBones = -1;

    // Directional shadow map resources
    Shader m_shadowShader;
    int32_t m_uShadowLightSpaceMat = -1;
    Shader m_shadowSkinnedShader;
    int32_t m_uShadowSkinLightSpaceMat = -1;
    int32_t m_uShadowSkinModel = -1;
    int32_t m_uShadowSkinUseBones = -1;
    int32_t m_uShadowSkinBones = -1;
    uint32_t m_shadowFbo = 0;
    uint32_t m_shadowDepthTex = 0;
    bool m_shadowsEnabled = true;
    glm::vec4 m_lightmapBounds{0.0f, 0.0f, 0.0f, 0.0f};

    uint32_t m_instanceVbo = 0;
    std::vector<InstanceData> m_instanceScratch;

    Shader m_hudShader;
    int32_t m_uHudRect = -1;
    int32_t m_uHudColor = -1;
    uint32_t m_hudVao = 0;
    uint32_t m_hudVbo = 0;

    int m_viewportWidth = 1280;
    int m_viewportHeight = 720;

    glm::vec3 m_lightDir = glm::normalize(glm::vec3{-0.45f, -0.85f, -0.35f});
    glm::vec3 m_lightColor{1.0f, 0.97f, 0.92f};

    Frustum m_frustum;
    RenderStats m_stats{};

    std::vector<DrawCommand> m_drawQueue;
    std::vector<DrawCommand> m_visibleQueue;
    std::vector<SkinnedDrawCommand> m_skinnedQueue;
    std::vector<DrawCommand> m_viewmodelQueue;
    std::vector<SkinnedDrawCommand> m_viewmodelSkinnedQueue;
};

} // namespace fps::renderer
