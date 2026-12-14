#include "Renderer/LightmapBaker.h"
#include "Scene/LevelData.h"
#include "Core/Log.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

namespace fps::renderer {

namespace {

struct BakeBox {
    glm::mat4 invModel{1.0f};
    glm::vec3 aabbMin{0.0f};
    glm::vec3 aabbMax{0.0f};
    bool isFloorLike = false;
};

// Ray vs unit box [-0.5, 0.5]^3 in local box space
bool RayIntersectsUnitBox(const glm::vec3& orig, const glm::vec3& dir, float maxT, float& outT) {
    float tMin = 0.0f;
    float tMax = maxT;

    for (int axis = 0; axis < 3; ++axis) {
        const float o = orig[axis];
        const float d = dir[axis];
        if (std::abs(d) < 1e-6f) {
            if (o < -0.5f || o > 0.5f) {
                return false;
            }
        } else {
            const float invD = 1.0f / d;
            float t1 = (-0.5f - o) * invD;
            float t2 = ( 0.5f - o) * invD;
            if (t1 > t2) std::swap(t1, t2);
            tMin = std::max(tMin, t1);
            tMax = std::min(tMax, t2);
            if (tMin > tMax) {
                return false;
            }
        }
    }

    if (tMin > 1e-4f && tMin <= maxT) {
        outT = tMin;
        return true;
    }
    return false;
}

bool RayIntersectsAABB(const glm::vec3& orig, const glm::vec3& invDir, const glm::vec3& bMin, const glm::vec3& bMax, float maxT) {
    const glm::vec3 t0 = (bMin - orig) * invDir;
    const glm::vec3 t1 = (bMax - orig) * invDir;
    const glm::vec3 tSmall = glm::min(t0, t1);
    const glm::vec3 tBig   = glm::max(t0, t1);
    const float tMin = std::max({tSmall.x, tSmall.y, tSmall.z, 0.0f});
    const float tMax = std::min({tBig.x, tBig.y, tBig.z, maxT});
    return tMin <= tMax;
}

bool TraceAnyHit(const std::vector<BakeBox>& boxes,
                 const glm::vec3& worldOrig,
                 const glm::vec3& worldDir,
                 float maxDist) {
    const glm::vec3 invDir{
        std::abs(worldDir.x) > 1e-6f ? 1.0f / worldDir.x : 1e6f,
        std::abs(worldDir.y) > 1e-6f ? 1.0f / worldDir.y : 1e6f,
        std::abs(worldDir.z) > 1e-6f ? 1.0f / worldDir.z : 1e6f
    };

    for (const BakeBox& b : boxes) {
        if (!RayIntersectsAABB(worldOrig, invDir, b.aabbMin, b.aabbMax, maxDist)) {
            continue;
        }
        const glm::vec3 localOrig = glm::vec3(b.invModel * glm::vec4(worldOrig, 1.0f));
        const glm::vec3 localDir  = glm::vec3(b.invModel * glm::vec4(worldDir, 0.0f));
        float hitT = 0.0f;
        if (RayIntersectsUnitBox(localOrig, localDir, maxDist, hitT)) {
            return true;
        }
    }
    return false;
}

float FindSurfaceHeight(const std::vector<BakeBox>& boxes, float wx, float wz, float startY) {
    const glm::vec3 rayOrig{wx, startY, wz};
    const glm::vec3 rayDir{0.0f, -1.0f, 0.0f};
    const glm::vec3 invDir{1e6f, -1.0f, 1e6f};
    float bestY = 0.02f;
    float bestT = 1e6f;

    for (const BakeBox& b : boxes) {
        if (!b.isFloorLike) continue;
        if (!RayIntersectsAABB(rayOrig, invDir, b.aabbMin, b.aabbMax, bestT)) {
            continue;
        }
        const glm::vec3 localOrig = glm::vec3(b.invModel * glm::vec4(rayOrig, 1.0f));
        const glm::vec3 localDir  = glm::vec3(b.invModel * glm::vec4(rayDir, 0.0f));
        float hitT = 0.0f;
        if (RayIntersectsUnitBox(localOrig, localDir, bestT, hitT)) {
            bestT = hitT;
            bestY = startY - hitT;
        }
    }
    return bestY;
}

glm::vec3 FibonacciHemisphere(int index, int total) {
    constexpr float kGoldenAngle = 2.39996323f;
    const float u = (static_cast<float>(index) + 0.5f) / static_cast<float>(std::max(total, 1));
    const float y = std::clamp(u, 0.08f, 0.99f);
    const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
    const float theta = static_cast<float>(index) * kGoldenAngle;
    return glm::vec3{std::cos(theta) * r, y, std::sin(theta) * r};
}

} // namespace

LightmapBakeResult LightmapBaker::Bake(const scene::LevelData& level,
                                       const glm::vec3& lightDir,
                                       const glm::vec3& lightColor,
                                       const LightmapBakeSettings& settings) {
    const auto tStart = std::chrono::steady_clock::now();

    LightmapBakeResult result;
    const int res = std::clamp(settings.resolution, 32, 512);
    result.width = res;
    result.height = res;
    result.rgbaPixels.resize(static_cast<size_t>(res) * static_cast<size_t>(res) * 4u, 255);

    // Collect static mesh boxes for raytracing
    std::vector<BakeBox> boxes;
    boxes.reserve(level.entities.size());

    glm::vec2 minXZ{ std::numeric_limits<float>::max()};
    glm::vec2 maxXZ{-std::numeric_limits<float>::max()};
    float maxY = 4.0f;

    for (const scene::LevelEntity& e : level.entities) {
        if (e.type != scene::EntityType::StaticMesh) {
            continue;
        }
        const glm::mat4 model = e.ComputeModelMatrix();
        BakeBox box;
        box.invModel = glm::inverse(model);
        box.isFloorLike = (e.scale.y <= 0.6f && (e.scale.x >= 4.0f || e.scale.z >= 4.0f));

        glm::vec3 bMin{ std::numeric_limits<float>::max()};
        glm::vec3 bMax{-std::numeric_limits<float>::max()};
        for (int cx = -1; cx <= 1; cx += 2) {
            for (int cy = -1; cy <= 1; cy += 2) {
                for (int cz = -1; cz <= 1; cz += 2) {
                    const glm::vec3 corner = glm::vec3(model * glm::vec4(0.5f * cx, 0.5f * cy, 0.5f * cz, 1.0f));
                    bMin = glm::min(bMin, corner);
                    bMax = glm::max(bMax, corner);
                }
            }
        }
        box.aabbMin = bMin;
        box.aabbMax = bMax;
        boxes.push_back(box);

        minXZ.x = std::min(minXZ.x, bMin.x);
        minXZ.y = std::min(minXZ.y, bMin.z);
        maxXZ.x = std::max(maxXZ.x, bMax.x);
        maxXZ.y = std::max(maxXZ.y, bMax.z);
        maxY = std::max(maxY, bMax.y);
    }

    if (boxes.empty() || minXZ.x >= maxXZ.x || minXZ.y >= maxXZ.y) {
        minXZ = {-25.0f, -25.0f};
        maxXZ = { 25.0f,  25.0f};
    } else {
        minXZ -= glm::vec2{1.0f, 1.0f};
        maxXZ += glm::vec2{1.0f, 1.0f};
    }

    const glm::vec2 sizeXZ = glm::max(maxXZ - minXZ, glm::vec2{1.0f, 1.0f});
    result.worldBoundsXZ = glm::vec4{minXZ.x, minXZ.y, 1.0f / sizeXZ.x, 1.0f / sizeXZ.y};

    // Build orthonormal basis around sun direction (pointing toward sun)
    const glm::vec3 toSun = glm::normalize(-lightDir);
    const glm::vec3 upRef = (std::abs(toSun.y) < 0.95f) ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{1.0f, 0.0f, 0.0f};
    const glm::vec3 sunRight = glm::normalize(glm::cross(upRef, toSun));
    const glm::vec3 sunUp = glm::normalize(glm::cross(toSun, sunRight));

    // Precompute AO hemisphere directions
    const int aoCount = std::clamp(settings.aoSamples, 4, 64);
    std::vector<glm::vec3> aoDirs(static_cast<size_t>(aoCount));
    for (int i = 0; i < aoCount; ++i) {
        aoDirs[static_cast<size_t>(i)] = FibonacciHemisphere(i, aoCount);
    }

    // Precompute soft sun jitter offsets
    const int sunCount = std::clamp(settings.sunSamples, 1, 8);
    std::vector<glm::vec3> sunDirs(static_cast<size_t>(sunCount));
    for (int s = 0; s < sunCount; ++s) {
        if (sunCount == 1) {
            sunDirs[0] = toSun;
        } else {
            const float angle = (static_cast<float>(s) / static_cast<float>(sunCount)) * 6.2831853f;
            const glm::vec3 offset = (sunRight * std::cos(angle) + sunUp * std::sin(angle)) * settings.sunSoftness;
            sunDirs[static_cast<size_t>(s)] = glm::normalize(toSun + offset);
        }
    }

    // Floating-point irradiance buffer for optional Gaussian blur
    std::vector<glm::vec3> accum(static_cast<size_t>(res) * static_cast<size_t>(res), glm::vec3{1.0f});

    const glm::vec3 skyBounce{0.46f, 0.52f, 0.62f};
    const glm::vec3 warmBounce{0.58f, 0.52f, 0.45f};
    const float sunRayDist = 60.0f;

    for (int y = 0; y < res; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(res);
        const float wz = minXZ.y + v * sizeXZ.y;

        for (int x = 0; x < res; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(res);
            const float wx = minXZ.x + u * sizeXZ.x;

            const float surfaceY = FindSurfaceHeight(boxes, wx, wz, maxY + 2.0f);
            const glm::vec3 samplePos{wx, surfaceY + 0.06f, wz};

            // 1. Directional sun shadow visibility
            int litSun = 0;
            for (const glm::vec3& sd : sunDirs) {
                if (!TraceAnyHit(boxes, samplePos, sd, sunRayDist)) {
                    ++litSun;
                }
            }
            const float sunVis = static_cast<float>(litSun) / static_cast<float>(sunCount);

            // 2. Hemisphere Ambient Occlusion
            int unoccludedAo = 0;
            for (const glm::vec3& ad : aoDirs) {
                if (!TraceAnyHit(boxes, samplePos, ad, settings.aoRadius)) {
                    ++unoccludedAo;
                }
            }
            const float ao = static_cast<float>(unoccludedAo) / static_cast<float>(aoCount);

            const glm::vec3 ambientCol = glm::mix(warmBounce * 0.45f, skyBounce, ao) * (0.35f + 0.65f * ao) * settings.ambientStrength;
            const glm::vec3 directCol = lightColor * sunVis * settings.directStrength;
            accum[static_cast<size_t>(y) * static_cast<size_t>(res) + static_cast<size_t>(x)] = ambientCol + directCol;
        }
    }

    // Optional 3x3 Gaussian blur to smooth shadow edges
    if (settings.blurPass) {
        std::vector<glm::vec3> blurred(accum.size());
        constexpr float kWeights[3][3] = {
            {1.0f / 16.0f, 2.0f / 16.0f, 1.0f / 16.0f},
            {2.0f / 16.0f, 4.0f / 16.0f, 2.0f / 16.0f},
            {1.0f / 16.0f, 2.0f / 16.0f, 1.0f / 16.0f}
        };
        for (int y = 0; y < res; ++y) {
            for (int x = 0; x < res; ++x) {
                glm::vec3 sum{0.0f};
                for (int dy = -1; dy <= 1; ++dy) {
                    const int sy = std::clamp(y + dy, 0, res - 1);
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int sx = std::clamp(x + dx, 0, res - 1);
                        sum += accum[static_cast<size_t>(sy) * static_cast<size_t>(res) + static_cast<size_t>(sx)] * kWeights[dy + 1][dx + 1];
                    }
                }
                blurred[static_cast<size_t>(y) * static_cast<size_t>(res) + static_cast<size_t>(x)] = sum;
            }
        }
        accum.swap(blurred);
    }

    // Quantize to RGBA8
    for (size_t i = 0; i < accum.size(); ++i) {
        const glm::vec3 c = glm::clamp(accum[i], glm::vec3{0.0f}, glm::vec3{1.0f});
        result.rgbaPixels[i * 4 + 0] = static_cast<uint8_t>(c.r * 255.0f + 0.5f);
        result.rgbaPixels[i * 4 + 1] = static_cast<uint8_t>(c.g * 255.0f + 0.5f);
        result.rgbaPixels[i * 4 + 2] = static_cast<uint8_t>(c.b * 255.0f + 0.5f);
        result.rgbaPixels[i * 4 + 3] = 255;
    }

    const auto tEnd = std::chrono::steady_clock::now();
    result.bakeTimeMs = std::chrono::duration<float, std::milli>(tEnd - tStart).count();
    FPS_LOG_INFO("CPU Lightmap baked (%dx%d, %zu static boxes, %.1f ms)", res, res, boxes.size(), result.bakeTimeMs);
    return result;
}

} // namespace fps::renderer
