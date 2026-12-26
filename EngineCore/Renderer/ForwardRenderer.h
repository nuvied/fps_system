#pragma once

#include "Platform/InputState.h"
#include "Renderer/Frustum.h"
#include "Renderer/Shader.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::renderer {

class Camera;
struct GpuMaterial;
class Mesh;
class Model;
class SkinnedMesh;
class Texture;

struct DrawCommand {
    const Mesh* mesh = nullptr;
    const Texture* texture = nullptr;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    const Texture* lightmap = nullptr; // Non-null for baked static level geometry
    const GpuMaterial* material = nullptr; // Optional PBR-lite material
    float boundingRadius = 0.0f;       // <= 0 auto-estimated from model scale
    bool castShadow = true;            // False for editor-only markers, debug spheres, etc.
};

struct AmbientCubeProbe {
    glm::vec3 faces[6] = {
        {0.35f, 0.37f, 0.40f}, {0.35f, 0.37f, 0.40f},
        {0.45f, 0.48f, 0.54f}, {0.20f, 0.22f, 0.25f},
        {0.35f, 0.37f, 0.40f}, {0.35f, 0.37f, 0.40f}
    };
    float skyVisibility = 1.0f;
    bool valid = false;
};

struct SkinnedDrawCommand {
    const Model* modelAsset = nullptr;
    glm::mat4 model{1.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    const glm::mat4* boneMatrices = nullptr;
    int boneCount = 0;
    int subMeshIndex = -1; // -1 draws all submeshes; >= 0 draws only that specific submesh
    const GpuMaterial* materialOverride = nullptr; // Optional per-entity .mat.json PBR material override
    const Texture* lightmap = nullptr; // Optional baked UV2 lightmap texture
    glm::vec4 lightmapScaleOffset{0.0f, 0.0f, 0.0f, 0.0f}; // xy = scale, zw = offset in lightmap atlas
    AmbientCubeProbe lightProbe{}; // Optional 3D Light Probe sample for dynamic/un-lightmapped meshes
};

struct SceneLight {
    glm::vec3 position{0.0f, 2.0f, 0.0f};
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; // Normalized world direction (Spot only)
    glm::vec3 color{1.0f, 0.86f, 0.65f};
    float intensity = 3.0f;
    float range = 14.0f;
    float cosInner = -2.0f; // < -1.5 = Point light; >= -1.0 = Spot inner cosine
    float cosOuter = -2.0f; // Spot outer cosine
    bool vertexOnly = false; // true = evaluated in vertex shader; false = per-pixel PBR
    bool dynamicOnly = false; // true = Mixed light (already baked into lightmaps; realtime on dynamic/viewmodel only)
};

struct VfxDrawCommand {
    const Texture* texture = nullptr;
    glm::vec3 position{0.0f};
    glm::vec3 right{1.0f, 0.0f, 0.0f}; // Used when billboard == false
    glm::vec3 up{0.0f, 1.0f, 0.0f};    // Used when billboard == false
    glm::vec2 size{0.2f, 0.2f};
    float rollRad = 0.0f;              // Used when billboard == true
    glm::vec4 tint{1.0f};
    glm::vec4 uvRect{0.0f, 0.0f, 1.0f, 1.0f}; // xy = uvMin, zw = uvSize
    bool billboard = true;
    bool additive = false;
    bool isViewmodel = false;
};

struct RenderStats {
    uint32_t submittedWorld = 0;
    uint32_t culledWorld = 0;
    uint32_t shadowDrawCalls = 0;
    uint32_t worldDrawCalls = 0;
    uint32_t viewmodelDrawCalls = 0;
};

struct EnvironmentConfig {
    bool usePanorama = false;
    std::string panoramaPath; // Resolved filesystem path to equirectangular .png/.jpg/.hdr
    glm::vec3 skyZenithColor{0.16f, 0.34f, 0.68f};
    glm::vec3 skyHorizonColor{0.58f, 0.72f, 0.88f};
    glm::vec3 groundColor{0.18f, 0.19f, 0.21f};
    glm::vec3 sunDirection{-0.45f, -0.85f, -0.35f};
    glm::vec3 sunColor{1.0f, 0.97f, 0.92f};
    float sunIntensity = 1.0f;
    float ambientIntensity = 1.0f;
    float reflectionIntensity = 0.85f;
    float skyExposure = 1.0f;
    float skyRotationDeg = 0.0f;
    bool fogEnabled = false;
    glm::vec3 fogColor{0.58f, 0.72f, 0.88f};
    float fogStart = 25.0f;
    float fogEnd = 120.0f;
    bool tonemapEnabled = true;
    float tonemapExposure = 1.12f;
    float colorSaturation = 1.06f;
    float colorTemperature = 1.0f;
    float shadowNearDistance = 25.0f;
    float shadowFarDistance = 95.0f;
    int shadowNearResolution = 2048;
    int shadowFarResolution = 1024;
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
    void SetEnvironment(const EnvironmentConfig& env);
    void SetViewmodelProbe(const AmbientCubeProbe& probe) { m_viewmodelProbe = probe; }
    void SetSkyboxEnabled(bool enabled) { m_skyboxEnabled = enabled; }
    [[nodiscard]] bool IsSkyboxEnabled() const { return m_skyboxEnabled; }
    void SetShadowsEnabled(bool enabled) { m_shadowsEnabled = enabled; }
    [[nodiscard]] bool IsShadowsEnabled() const { return m_shadowsEnabled; }
    void SetRenderScale(float scale);
    [[nodiscard]] float GetRenderScale() const { return m_renderScale; }
    void SetLightmapWorldBounds(const glm::vec4& boundsXZ) { m_lightmapBounds = boundsXZ; }
    [[nodiscard]] const glm::vec3& GetDirectionalLightDir() const { return m_lightDir; }
    [[nodiscard]] const glm::vec3& GetDirectionalLightColor() const { return m_lightColor; }

    void BeginFrame();
    void Submit(const DrawCommand& cmd);
    void SubmitSkinned(const SkinnedDrawCommand& cmd);
    void SubmitViewmodel(const DrawCommand& cmd);
    void SubmitViewmodelSkinned(const SkinnedDrawCommand& cmd);
    void SubmitLight(const SceneLight& light);
    void SubmitVfx(const VfxDrawCommand& cmd);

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
    struct ModelInstanceData {
        glm::mat4 model{1.0f};
        glm::vec4 tint{1.0f};
        glm::vec4 lightmapST{1.0f, 1.0f, 0.0f, 0.0f};
    };
    struct StaticModelBatchItem {
        const SkinnedMesh* mesh = nullptr;
        const GpuMaterial* ovMat = nullptr;
        const Texture* albedoTex = nullptr;
        const Texture* lightmapTex = nullptr;
        bool useLightmap = false;
        bool doubleSided = false;
        bool isCutout = false;
        bool mobileDiffuse = false;
        bool isFoliage = false;
        bool needsAlphaPass = false;
        float distSq = 0.0f;
        ModelInstanceData inst{};
    };

    struct ShadowCascadeResult {
        glm::mat4 nearMat{1.0f};
        glm::mat4 farMat{1.0f};
    };

    void DrawHudRect(float cxNdc, float cyNdc, float wNdc, float hNdc, const glm::vec4& color);
    bool InitializeShadowMap();
    bool EnsureShadowMaps(int nearRes, int farRes);
    void DestroyShadowMap();
    bool InitializeSkyboxAndEnv();
    void DestroySkyboxAndEnv();
    void RebuildEnvCubemap();
    void RenderSkybox(const Camera& camera);
    void UploadBoneMatrices(const glm::mat4* matrices, int count);
    bool EnsureScaleFbo(int width, int height);
    void DestroyScaleFbo();
    glm::mat4 RenderShadowCascade(const Camera& camera, uint32_t fbo, int mapSize, float extent);
    ShadowCascadeResult RenderShadowPass(const Camera& camera);
    uint32_t FlushShadowQueue(std::vector<DrawCommand>& queue);
    uint32_t FlushBatchedQueue(std::vector<DrawCommand>& queue);

    static constexpr size_t kMaxInstancesPerBatch = 512;
    static constexpr int kMaxVertexLights = 16;
    static constexpr int kMaxPixelLights = 16;
#if defined(FPS_USE_GLES3)
    static constexpr int kShadowMapSize = 512;
#else
    static constexpr int kShadowMapSize = 2048;
#endif

    Shader m_litShader;
    int32_t m_uViewProj = -1;
    int32_t m_uLightSpaceMat = -1;
    int32_t m_uLightSpaceMatFar = -1;
    int32_t m_uCameraPos = -1;
    int32_t m_uLightDir = -1;
    int32_t m_uLightColor = -1;
    int32_t m_uAlbedo = -1;
    int32_t m_uLightmap = -1;
    int32_t m_uNormalMap = -1;
    int32_t m_uOrmMap = -1;
    int32_t m_uEmissiveMap = -1;
    int32_t m_uShadowMap = -1;
    int32_t m_uShadowMapFar = -1;
    int32_t m_uShadowCascadeParams = -1;
    int32_t m_uUseLightmap = -1;
    int32_t m_uUseShadows = -1;
    int32_t m_uLightmapBounds = -1;
    int32_t m_uPbrParams = -1;
    int32_t m_uPbrFlags = -1;
    int32_t m_uEmissiveColor = -1;
    int32_t m_uVLightCount = -1;
    int32_t m_uVLightPosRange = -1;
    int32_t m_uVLightColorInner = -1;
    int32_t m_uVLightDirOuter = -1;
    int32_t m_uPLightCount = -1;
    int32_t m_uPLightPosRange = -1;
    int32_t m_uPLightColorInner = -1;
    int32_t m_uPLightDirOuter = -1;
    int32_t m_uEnvMap = -1;
    int32_t m_uEnvSkyColor = -1;
    int32_t m_uEnvHorizonColor = -1;
    int32_t m_uEnvGroundColor = -1;
    int32_t m_uFogParams = -1;
    int32_t m_uFogRange = -1;
    int32_t m_uInvViewRot = -1;
    int32_t m_uUseProbe = -1;
    int32_t m_uProbeFaces = -1;
    int32_t m_uProbeSkyVis = -1;
    int32_t m_uTonemapParams = -1;

    Shader m_skinnedShader;
    int32_t m_uSkinViewProj = -1;
    int32_t m_uSkinLightSpaceMat = -1;
    int32_t m_uSkinLightSpaceMatFar = -1;
    int32_t m_uSkinModel = -1;
    int32_t m_uSkinCameraPos = -1;
    int32_t m_uSkinLightDir = -1;
    int32_t m_uSkinLightColor = -1;
    int32_t m_uSkinTint = -1;
    int32_t m_uSkinAlbedo = -1;
    int32_t m_uSkinLightmap = -1;
    int32_t m_uSkinUseLightmap = -1;
    int32_t m_uSkinLightmapST = -1;
    int32_t m_uSkinNormalMap = -1;
    int32_t m_uSkinOrmMap = -1;
    int32_t m_uSkinEmissiveMap = -1;
    int32_t m_uSkinShadowMap = -1;
    int32_t m_uSkinShadowMapFar = -1;
    int32_t m_uSkinShadowCascadeParams = -1;
    int32_t m_uSkinUseShadows = -1;
    int32_t m_uSkinPbrParams = -1;
    int32_t m_uSkinPbrFlags = -1;
    int32_t m_uSkinEmissiveColor = -1;
    int32_t m_uSkinUseBones = -1;
    int32_t m_uSkinUseInstancing = -1;
    static constexpr int kBoneUboRingSize = 16;
    uint32_t m_boneUbos[kBoneUboRingSize]{};
    int m_boneUboRingIdx = 0;
    int32_t m_uSkinVLightCount = -1;
    int32_t m_uSkinVLightPosRange = -1;
    int32_t m_uSkinVLightColorInner = -1;
    int32_t m_uSkinVLightDirOuter = -1;
    int32_t m_uSkinPLightCount = -1;
    int32_t m_uSkinPLightPosRange = -1;
    int32_t m_uSkinPLightColorInner = -1;
    int32_t m_uSkinPLightDirOuter = -1;
    int32_t m_uSkinEnvMap = -1;
    int32_t m_uSkinEnvSkyColor = -1;
    int32_t m_uSkinEnvHorizonColor = -1;
    int32_t m_uSkinEnvGroundColor = -1;
    int32_t m_uSkinFogParams = -1;
    int32_t m_uSkinFogRange = -1;
    int32_t m_uSkinInvViewRot = -1;
    int32_t m_uSkinUseProbe = -1;
    int32_t m_uSkinProbeFaces = -1;
    int32_t m_uSkinProbeSkyVis = -1;
    int32_t m_uSkinTonemapParams = -1;

    // Dedicated Mobile-Friendly Diffuse + Lightmap shaders (No Normal/Spec/IBL, Early-Z friendly)
    struct MobileDiffuseUniforms {
        int32_t viewProj = -1;
        int32_t lightSpaceMat = -1;
        int32_t lightSpaceMatFar = -1;
        int32_t cameraPos = -1;
        int32_t lightDir = -1;
        int32_t lightColor = -1;
        int32_t albedo = -1;
        int32_t lightmap = -1;
        int32_t shadowMap = -1;
        int32_t shadowMapFar = -1;
        int32_t shadowCascadeParams = -1;
        int32_t useShadows = -1;
        int32_t useLightmap = -1;
        int32_t lightmapBounds = -1;
        int32_t uvTiling = -1;
        int32_t alphaCutoff = -1;
        int32_t emissiveColor = -1;
        int32_t envSkyColor = -1;
        int32_t envHorizonColor = -1;
        int32_t envGroundColor = -1;
        int32_t fogParams = -1;
        int32_t fogRange = -1;
        int32_t fogColor = -1;
        int32_t tonemapParams = -1;
        int32_t vLightCount = -1;
        int32_t vLightPosRange = -1;
        int32_t vLightColorInner = -1;
        int32_t vLightDirOuter = -1;
    };
    Shader m_mobileDiffuseShader;       // Opaque static glTF/FBX (zero discard -> hardware Early-Z)
    MobileDiffuseUniforms m_uMobDiff{};
    Shader m_mobileDiffuseAlphaShader;  // Cutout / LOD-fading static glTF/FBX (no normal/spec/IBL)
    MobileDiffuseUniforms m_uMobDiffAlpha{};
    Shader m_litMobileDiffuseShader;    // Primitive Mesh / Material Preview MobileDiffuse
    MobileDiffuseUniforms m_uLitMobDiff{};

    // Dedicated Foliage / Tree Leaves shader (Double-sided cutout, wind sway, wrapped diffuse + SSS translucency)
    struct FoliageUniforms {
        int32_t viewProj = -1;
        int32_t lightSpaceMat = -1;
        int32_t lightSpaceMatFar = -1;
        int32_t cameraPos = -1;
        int32_t lightDir = -1;
        int32_t lightColor = -1;
        int32_t albedo = -1;
        int32_t lightmap = -1;
        int32_t shadowMap = -1;
        int32_t shadowMapFar = -1;
        int32_t shadowCascadeParams = -1;
        int32_t useShadows = -1;
        int32_t useLightmap = -1;
        int32_t uvTiling = -1;
        int32_t alphaCutoff = -1;
        int32_t emissiveColor = -1;
        int32_t envSkyColor = -1;
        int32_t envHorizonColor = -1;
        int32_t envGroundColor = -1;
        int32_t fogParams = -1;
        int32_t fogRange = -1;
        int32_t fogColor = -1;
        int32_t tonemapParams = -1;
        int32_t time = -1;
        int32_t unlit = -1;
        int32_t uvGradient = -1;
        int32_t vLightCount = -1;
        int32_t vLightPosRange = -1;
        int32_t vLightColorInner = -1;
        int32_t vLightDirOuter = -1;
    };
    Shader m_foliageShader;
    FoliageUniforms m_uFoliage{};
    float m_elapsedTime = 0.0f;
    int64_t m_lastTimeTicks = 0;

    // Directional shadow map resources
    Shader m_shadowShader;
    int32_t m_uShadowLightSpaceMat = -1;
    Shader m_shadowCutoutShader;
    int32_t m_uShadowCutLightSpaceMat = -1;
    int32_t m_uShadowCutAlbedo = -1;
    int32_t m_uShadowCutUvTiling = -1;
    int32_t m_uShadowCutAlphaCutoff = -1;
    int32_t m_uShadowCutTime = -1;
    int32_t m_uShadowCutWindStrength = -1;
    Shader m_shadowSkinnedShader;
    int32_t m_uShadowSkinLightSpaceMat = -1;
    int32_t m_uShadowSkinModel = -1;
    int32_t m_uShadowSkinUseBones = -1;
    Shader m_shadowCutoutSkinnedShader;
    int32_t m_uShadowCutSkinLightSpaceMat = -1;
    int32_t m_uShadowCutSkinModel = -1;
    int32_t m_uShadowCutSkinUseBones = -1;
    int32_t m_uShadowCutSkinAlbedo = -1;
    int32_t m_uShadowCutSkinUvTiling = -1;
    int32_t m_uShadowCutSkinAlphaCutoff = -1;
    int32_t m_uShadowCutSkinTime = -1;
    int32_t m_uShadowCutSkinWindStrength = -1;
    uint32_t m_shadowFbo = 0;
    uint32_t m_shadowDepthTex = 0;
    uint32_t m_shadowFarFbo = 0;
    uint32_t m_shadowFarDepthTex = 0;
    int m_shadowNearRes = 0;
    int m_shadowFarRes = 0;
    bool m_shadowsEnabled = true;
    glm::vec4 m_lightmapBounds{0.0f, 0.0f, 0.0f, 0.0f};

    uint32_t m_instanceVbo = 0;
    std::vector<InstanceData> m_instanceScratch;
    uint32_t m_modelInstanceVbo = 0;
    std::vector<ModelInstanceData> m_modelInstanceScratch;
    std::vector<StaticModelBatchItem> m_staticModelBatchScratch;

    Shader m_hudShader;
    int32_t m_uHudRect = -1;
    int32_t m_uHudColor = -1;
    uint32_t m_hudVao = 0;
    uint32_t m_hudVbo = 0;

    // Unlit textured billboard / flipbook / decal VFX shader (reuses m_hudVao unit quad)
    Shader m_vfxShader;
    int32_t m_uVfxViewProj = -1;
    int32_t m_uVfxPos = -1;
    int32_t m_uVfxRight = -1;
    int32_t m_uVfxUp = -1;
    int32_t m_uVfxUvRect = -1;
    int32_t m_uVfxTint = -1;
    int32_t m_uVfxTex = -1;
    int32_t m_uVfxAdditive = -1;

    // Skybox + Mipmapped Cubemap IBL resources
    Shader m_skyboxShader;
    int32_t m_uSkyViewProj = -1;
    int32_t m_uSkyEnvMap = -1;
    uint32_t m_skyboxVao = 0;
    uint32_t m_skyboxVbo = 0;
    uint32_t m_envCubemap = 0;
    float m_envMaxMip = 7.0f;
    bool m_skyboxEnabled = true;
    bool m_envDirty = true;
    EnvironmentConfig m_env{};
    AmbientCubeProbe m_viewmodelProbe{};

    int m_viewportWidth = 1280;
    int m_viewportHeight = 720;
    float m_renderScale = 1.0f;
    uint32_t m_scaleFbo = 0;
    uint32_t m_scaleColorTex = 0;
    uint32_t m_scaleDepthRbo = 0;
    int m_scaleFboW = 0;
    int m_scaleFboH = 0;

    glm::vec3 m_lightDir = glm::normalize(glm::vec3{-0.45f, -0.85f, -0.35f});
    glm::vec3 m_lightColor{1.0f, 0.97f, 0.92f};

    Frustum m_frustum;
    RenderStats m_stats{};

    std::vector<DrawCommand> m_drawQueue;
    std::vector<DrawCommand> m_visibleQueue;
    std::vector<SkinnedDrawCommand> m_skinnedQueue;
    std::vector<std::pair<uint64_t, uint32_t>> m_skinnedSortScratch;
    std::vector<DrawCommand> m_viewmodelQueue;
    std::vector<SkinnedDrawCommand> m_viewmodelSkinnedQueue;
    std::vector<SceneLight> m_vertexLights;
    std::vector<SceneLight> m_pixelLights;
    std::vector<VfxDrawCommand> m_vfxWorldQueue;
    std::vector<VfxDrawCommand> m_vfxViewmodelQueue;
};

} // namespace fps::renderer
