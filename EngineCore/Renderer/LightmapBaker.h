#pragma once

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::scene {
struct LevelData;
class ModelManager;
}

namespace fps::renderer {

class MaterialManager;
struct GpuSubMesh;

enum class LightmapBakeBackend : uint8_t {
    GPU = 0, // Hardware-accelerated OpenGL FBO UV2 baker (fast, GPU AO, custom meshes, multi-page)
    CPU = 1  // Offline CPU raytraced AO + shadows (world-space XZ)
};

enum class OverlapUVPolicy : uint8_t {
    AutoFixOverlaps     = 0, // Keep valid non-overlapping UV2; auto-unwrap if missing or overlapping
    AlwaysRegenerateUV2 = 1, // Always generate fresh non-overlapping box-projected UV2
    KeepExistingUV2     = 2  // Never modify UVs (use Blender/external TEXCOORD_1 as-is)
};

struct LightmapBakeSettings {
    LightmapBakeBackend backend = LightmapBakeBackend::GPU;
    float texelsPerMeter = 4.0f;     // Lightmap Resolution (texels per world meter); drives auto sizing & splitting
    int resolution = 1024;           // CPU fallback resolution (clamped to maxLightmapSize)
    int maxLightmapSize = 2048;      // Max width/height per lightmap image (128..4096)
    bool allowSplitLightmaps = true; // If meshes exceed maxLightmapSize, spill into 2nd, 3rd, ... lightmaps
    bool bakeCustomMeshes = true;    // Include custom .gltf/.glb/.fbx meshes in lightmap bake
    bool autoGenerateUV2 = true;     // Automatically unwrap missing lightmap UV2
    bool useXatlas = false;          // Use xatlas chart generation & packing for UV2 (enable in Editor before baking)
    OverlapUVPolicy overlapPolicy = OverlapUVPolicy::AutoFixOverlaps;
    int chartPaddingPx = 2;          // Texel padding between UV charts & atlas tiles
    int dilationPx = 4;              // Seam dilation iterations to remove dark UV borders
    bool bakeAo = true;              // Enable Ambient Occlusion baking (works on BOTH GPU and CPU!)
    int aoSamples = 12;              // Hemisphere AO directions (GPU: 4..24 depth passes; CPU: 4..64 rays)
    float aoRadius = 4.0f;           // Max occlusion distance for AO (meters)
    float aoStrength = 0.75f;        // Intensity of AO darkening (0 = none, 1 = full)
    int sunSamples = 4;              // CPU soft directional shadow jitter samples
    float sunSoftness = 0.06f;       // CPU directional jitter radius
    float directStrength = 0.80f;    // Contribution of baked directional sun
    float ambientStrength = 0.50f;   // Contribution of sky/ground hemisphere ambient
    bool blurPass = true;            // 3x3 Gaussian denoise pass
};

struct LightmapPageResult {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgbaPixels;
};

struct LightmapBakeResult {
    int width = 0;
    int height = 0;
    // xy = minXZ, zw = invSizeXZ (worldPos.xz -> [0..1] lightmap UV for CPU XZ fallback)
    glm::vec4 worldBoundsXZ{0.0f, 0.0f, 0.0f, 0.0f};
    std::vector<uint8_t> rgbaPixels;         // Page 0 pixels (legacy mirror)
    std::vector<LightmapPageResult> pages;   // All baked lightmap pages (1..N)
    float bakeTimeMs = 0.0f;
    bool usedGpu = false;
    int bakedMeshCount = 0;
    int autoUnwrappedCount = 0;
    int overlappedUvCount = 0;
    int bakedLightCount = 0;
};

struct LightProbeBakeSettings {
    float spacingXZ = 2.5f;   // Horizontal probe spacing (meters)
    float spacingY = 2.0f;    // Vertical probe spacing (meters)
    int samplesPerProbe = 48; // Fibonacci sphere rays per probe
    float skyIntensity = 1.0f;
    float bounceIntensity = 1.0f;
};

struct LightProbeBakeResult {
    int probeCount = 0;
    int countX = 0;
    int countY = 0;
    int countZ = 0;
    float bakeTimeMs = 0.0f;
    bool sampledLightmaps = false;
};

class LightmapBaker {
public:
    static bool HasOverlappingOrOutOfBoundsUV2(const GpuSubMesh& sub);
    static bool AutoGenerateLightmapUV2(GpuSubMesh& sub, float chartPaddingFrac = 0.015f, bool useXatlas = false);

    static LightmapBakeResult Bake(scene::LevelData& level,
                                   const glm::vec3& lightDir,
                                   const glm::vec3& lightColor,
                                   const LightmapBakeSettings& settings = {},
                                   scene::ModelManager* models = nullptr,
                                   MaterialManager* materials = nullptr);

    static LightmapBakeResult Bake(const scene::LevelData& level,
                                   const glm::vec3& lightDir,
                                   const glm::vec3& lightColor,
                                   const LightmapBakeSettings& settings = {});

    // Bakes a 3D LightProbeGrid (6-face Ambient Cube + skyVisibility) across the playable volume.
    // Automatically samples loaded built-in OR external Blender/Cycles lightmaps when present!
    static LightProbeBakeResult BakeLightProbes(scene::LevelData& level,
                                                scene::ModelManager* models = nullptr,
                                                const LightProbeBakeSettings& settings = {});

    // Loads an external lightmap image (.png / .jpg / .hdr from Blender Cycles etc.) into level.bakedLightmapPages[pageIndex].
    static bool LoadExternalLightmapPage(scene::LevelData& level,
                                         int pageIndex,
                                         const std::string& resolvedImagePath);

    // Persists & restores auto-generated/xatlas UV2 mesh charts so GameRuntime & Editor load in milliseconds with zero runtime unwrapping.
    static bool SaveUv2Cache(const scene::LevelData& level,
                             scene::ModelManager* models,
                             const std::string& cachePath);
    static int LoadUv2Cache(scene::ModelManager* models,
                            const std::string& cachePath);
};

} // namespace fps::renderer
