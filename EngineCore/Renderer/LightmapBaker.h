#pragma once

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <vector>

namespace fps::scene {
struct LevelData;
}

namespace fps::renderer {

struct LightmapBakeSettings {
    int resolution = 128;          // Power-of-two (64, 128, 256)
    int aoSamples = 16;            // Hemisphere AO ray count per texel
    float aoRadius = 3.5f;         // Max occlusion distance for AO rays (meters)
    int sunSamples = 4;            // Soft directional shadow jitter samples
    float sunSoftness = 0.06f;     // Directional jitter radius
    float directStrength = 0.72f;  // Contribution of baked sun visibility
    float ambientStrength = 0.42f; // Contribution of sky/ground hemisphere AO
    bool blurPass = true;          // 3x3 Gaussian denoise pass
};

struct LightmapBakeResult {
    int width = 0;
    int height = 0;
    // xy = minXZ, zw = invSizeXZ (worldPos.xz -> [0..1] lightmap UV)
    glm::vec4 worldBoundsXZ{0.0f, 0.0f, 0.0f, 0.0f};
    std::vector<uint8_t> rgbaPixels;
    float bakeTimeMs = 0.0f;
};

class LightmapBaker {
public:
    static LightmapBakeResult Bake(const scene::LevelData& level,
                                   const glm::vec3& lightDir,
                                   const glm::vec3& lightColor,
                                   const LightmapBakeSettings& settings = {});
};

} // namespace fps::renderer
