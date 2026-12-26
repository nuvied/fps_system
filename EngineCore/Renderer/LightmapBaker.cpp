#include "Renderer/LightmapBaker.h"
#include "Core/Log.h"
#include "Renderer/GLApi.h"
#include "Renderer/Model.h"
#include "Renderer/Shader.h"
#include "Renderer/SkinnedMesh.h"
#include "Renderer/MaterialManager.h"
#include "Scene/LevelData.h"
#include "Scene/ModelManager.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <stb_image.h>
#include <xatlas.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fps::renderer {

namespace {

constexpr int kMaxBakedLightsGpu = 64;
constexpr int kMaxLightmapPages = 16;

int GetEffectiveLodLevel(const scene::LevelData& level, const scene::LevelEntity& e) {
    if (e.lodLevel >= 0) return e.lodLevel;
    uint32_t curId = e.parentId;
    for (int guard = 0; curId != 0 && guard < 16; ++guard) {
        const scene::LevelEntity* p = level.FindEntityById(curId);
        if (!p) break;
        if (p->lodLevel >= 0) return p->lodLevel;
        curId = p->parentId;
    }
    return -1;
}

glm::mat4 ComputeNormalMatrix(const glm::mat4& world) {
    const glm::mat3 m3(world);
    const float det = glm::determinant(m3);
    if (std::abs(det) > 1e-8f) {
        return glm::mat4(glm::transpose(glm::inverse(m3)));
    }
    return glm::mat4(m3);
}

struct BakedLocalLight {
    glm::vec3 pos{0.0f};
    glm::vec3 dir{0.0f, -1.0f, 0.0f};
    glm::vec3 colorInt{1.0f};
    float range = 14.0f;
    bool isSpot = false;
    float cosInner = 0.9f;
    float cosOuter = 0.8f;
};

std::vector<BakedLocalLight> CollectBakedLights(const scene::LevelData& level) {
    std::vector<BakedLocalLight> out;
    for (const scene::LevelEntity& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e) || e.type != scene::EntityType::Light) continue;
        if ((e.lightMode != scene::LightBakeMode::BakedOnly && e.lightMode != scene::LightBakeMode::Mixed) ||
            e.lightIntensity <= 0.0001f || e.lightRange <= 0.01f) continue;

        const glm::mat4 world = level.ComputeEntityWorldMatrix(e);
        BakedLocalLight bl;
        bl.pos = glm::vec3(world[3]);
        const glm::vec3 fwd = -glm::vec3(world[2]);
        const float fwdLen = glm::length(fwd);
        bl.dir = (fwdLen > 1e-5f) ? (fwd / fwdLen) : glm::vec3{0.0f, -1.0f, 0.0f};
        bl.colorInt = e.lightColor * e.lightIntensity;
        bl.range = e.lightRange;
        bl.isSpot = (e.lightKind == scene::LightKind::Spot);
        const float innerRad = glm::radians(std::clamp(e.lightSpotInnerDeg, 1.0f, 89.0f));
        const float outerRad = glm::radians(std::clamp(std::max(e.lightSpotOuterDeg, e.lightSpotInnerDeg + 1.0f), 2.0f, 89.5f));
        bl.cosInner = std::cos(innerRad);
        bl.cosOuter = std::cos(outerRad);
        out.push_back(bl);
    }
    return out;
}

glm::vec3 FibonacciHemisphere(int index, int total) {
    constexpr float kGoldenAngle = 2.39996323f;
    const float u = (static_cast<float>(index) + 0.5f) / static_cast<float>(std::max(total, 1));
    const float y = std::clamp(u, 0.12f, 0.98f);
    const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
    const float theta = static_cast<float>(index) * kGoldenAngle;
    return glm::vec3{std::cos(theta) * r, y, std::sin(theta) * r};
}

glm::vec3 FibonacciSphere(int index, int total) {
    constexpr float kGoldenAngle = 2.39996323f;
    const float u = (static_cast<float>(index) + 0.5f) / static_cast<float>(std::max(total, 1));
    const float y = std::clamp(1.0f - 2.0f * u, -0.96f, 0.96f);
    const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
    const float theta = static_cast<float>(index) * kGoldenAngle;
    return glm::vec3{std::cos(theta) * r, y, std::sin(theta) * r};
}

// -----------------------------------------------------------------------------
// GPU Baker Shaders (OpenGL 3.3 Core / GLES 3.0)
// -----------------------------------------------------------------------------
constexpr const char* kBakeShadowVS = R"(
layout(location = 0) in vec3 aPos;
uniform mat4 uLightSpaceMat;
uniform mat4 uModel;
void main() {
    gl_Position = uLightSpaceMat * uModel * vec4(aPos, 1.0);
}
)";

constexpr const char* kBakeShadowFS = R"(
void main() {
}
)";

constexpr const char* kBakeShadowCutoutVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
uniform mat4 uLightSpaceMat;
uniform mat4 uModel;
uniform vec4 uUvTiling;
out vec2 vUV;
void main() {
    vUV = aUV * uUvTiling.xy;
    gl_Position = uLightSpaceMat * uModel * vec4(aPos, 1.0);
}
)";

constexpr const char* kBakeShadowCutoutFS = R"(
in highp vec2 vUV;
uniform sampler2D uAlbedo;
uniform float uAlphaCutoff;
void main() {
    if (texture(uAlbedo, vUV).a < uAlphaCutoff) {
        discard;
    }
}
)";

// Linear world-distance shadow map shader for baked Point (6-face cubemap) & Spot (2D) lights
constexpr const char* kBakeLocalShadowVS = R"(
layout(location = 0) in vec3 aPos;
uniform mat4 uLightSpaceMat;
uniform mat4 uModel;
out vec3 vWorldPos;
void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    gl_Position = uLightSpaceMat * wp;
}
)";

constexpr const char* kBakeLocalShadowFS = R"(
in vec3 vWorldPos;
uniform vec3 uLightPos;
uniform float uLightRange;
out vec4 FragColor;
void main() {
    float normDist = clamp(length(vWorldPos - uLightPos) / max(uLightRange, 0.01), 0.0, 1.0);
    FragColor = vec4(normDist, normDist, normDist, 1.0);
}
)";

constexpr const char* kBakeLocalShadowCutoutVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
uniform mat4 uLightSpaceMat;
uniform mat4 uModel;
uniform vec4 uUvTiling;
out vec3 vWorldPos;
out vec2 vUV;
void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vUV = aUV * uUvTiling.xy;
    gl_Position = uLightSpaceMat * wp;
}
)";

constexpr const char* kBakeLocalShadowCutoutFS = R"(
in vec3 vWorldPos;
in highp vec2 vUV;
uniform vec3 uLightPos;
uniform float uLightRange;
uniform sampler2D uAlbedo;
uniform float uAlphaCutoff;
out vec4 FragColor;
void main() {
    if (texture(uAlbedo, vUV).a < uAlphaCutoff) {
        discard;
    }
    float normDist = clamp(length(vWorldPos - uLightPos) / max(uLightRange, 0.01), 0.0, 1.0);
    FragColor = vec4(normDist, normDist, normDist, 1.0);
}
)";

// Additive UV2-space shadowed Point/Spot light accumulation shader
constexpr const char* kBakeLocalLightVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 5) in vec2 aUV2;
uniform mat4 uModel;
uniform mat4 uNormalMat;
uniform vec4 uAtlasST;
out vec3 vWorldPos;
out vec3 vWorldNormal;
void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vWorldNormal = normalize(mat3(uNormalMat) * aNormal);
    vec2 atlasUV = aUV2 * uAtlasST.xy + uAtlasST.zw;
    gl_Position = vec4(atlasUV * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char* kBakeLocalLightFS = R"(
in vec3 vWorldPos;
in vec3 vWorldNormal;

uniform vec3 uLightPos;
uniform vec3 uLightColorInt;
uniform float uLightRange;
uniform float uIsSpot;
uniform vec3 uSpotDir;
uniform float uCosInner;
uniform float uCosOuter;
uniform mat4 uSpotSpaceMat;
uniform float uLodNormalBias;
uniform samplerCube uPointShadowCube;
uniform sampler2D uSpotShadowMap;

out vec4 FragColor;

float SamplePointShadow(vec3 samplePos, float ndotl, float range) {
    vec3 fragToLight = samplePos - uLightPos;
    float currDist = length(fragToLight);
    if (currDist >= range) return 0.0;
    vec3 dir = fragToLight / max(currDist, 1e-4);
    float currNorm = currDist / max(range, 0.01);
    float bias = (0.045 + 0.065 * (1.0 - ndotl)) / max(range, 0.5);

    // Build small orthonormal tangent basis for 5-tap PCF soft omnidirectional shadows
    vec3 up = (abs(dir.y) > 0.92) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
    vec3 right = normalize(cross(up, dir));
    vec3 fwd = cross(dir, right);
    float spread = 0.012;

    float lit = 0.0;
    lit += (currNorm - bias <= texture(uPointShadowCube, dir).r) ? 1.0 : 0.0;
    lit += (currNorm - bias <= texture(uPointShadowCube, normalize(dir + right * spread)).r) ? 1.0 : 0.0;
    lit += (currNorm - bias <= texture(uPointShadowCube, normalize(dir - right * spread)).r) ? 1.0 : 0.0;
    lit += (currNorm - bias <= texture(uPointShadowCube, normalize(dir + fwd * spread)).r) ? 1.0 : 0.0;
    lit += (currNorm - bias <= texture(uPointShadowCube, normalize(dir - fwd * spread)).r) ? 1.0 : 0.0;
    return lit * 0.20;
}

float SampleSpotShadow(vec3 samplePos, float ndotl, float range) {
    vec4 ls = uSpotSpaceMat * vec4(samplePos, 1.0);
    vec3 proj = ls.xyz / max(ls.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) {
        return 0.0;
    }
    float currNorm = length(samplePos - uLightPos) / max(range, 0.01);
    float bias = (0.04 + 0.06 * (1.0 - ndotl)) / max(range, 0.5);
    vec2 texelSz = 1.0 / vec2(textureSize(uSpotShadowMap, 0));
    float lit = 0.0;
    for (int ox = -1; ox <= 1; ++ox) {
        for (int oy = -1; oy <= 1; ++oy) {
            vec2 uv = clamp(proj.xy + vec2(float(ox), float(oy)) * texelSz, vec2(0.001), vec2(0.999));
            float occNorm = texture(uSpotShadowMap, uv).r;
            lit += (currNorm - bias <= occNorm) ? 1.0 : 0.0;
        }
    }
    return lit * (1.0 / 9.0);
}

void main() {
    vec3 N = normalize(vWorldNormal);
    vec3 toL = uLightPos - vWorldPos;
    float dist = length(toL);
    float range = max(uLightRange, 0.01);
    if (dist >= range || dist <= 1e-4) {
        FragColor = vec4(0.0);
        return;
    }
    vec3 L = toL / dist;
    float ndotl = max(dot(N, L), 0.0);
    if (ndotl <= 0.001) {
        FragColor = vec4(0.0);
        return;
    }

    float spot = 1.0;
    if (uIsSpot > 0.5) {
        float cosTheta = dot(-L, normalize(uSpotDir));
        spot = smoothstep(uCosOuter, max(uCosInner, uCosOuter + 0.001), cosTheta);
        if (spot <= 0.001) {
            FragColor = vec4(0.0);
            return;
        }
    }

    float normalBias = 0.03 + 0.04 * (1.0 - ndotl) + uLodNormalBias;
    vec3 samplePos = vWorldPos + N * normalBias;
    float vis = (uIsSpot > 0.5)
        ? SampleSpotShadow(samplePos, ndotl, range)
        : SamplePointShadow(samplePos, ndotl, range);
    if (vis <= 0.001) {
        FragColor = vec4(0.0);
        return;
    }

    float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
    float atten = (t * t) / (1.0 + 0.15 * dist * dist);
    vec3 col = uLightColorInt * ndotl * atten * spot * vis * 1.4;
    FragColor = vec4(col, 0.0);
}
)";

// GPU AO Accumulation Shader (rendered in UV2 atlas space with additive blending)
constexpr const char* kBakeAoVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 5) in vec2 aUV2;

uniform mat4 uModel;
uniform mat4 uNormalMat;
uniform mat4 uDirSpaceMat;
uniform vec4 uAtlasST;
uniform float uLodNormalBias;

out vec3 vWorldNormal;
out vec4 vDirSpacePos;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vec3 wN = normalize(mat3(uNormalMat) * aNormal);
    vWorldNormal = wN;
    vDirSpacePos = uDirSpaceMat * vec4(wp.xyz + wN * uLodNormalBias, 1.0);
    vec2 atlasUV = aUV2 * uAtlasST.xy + uAtlasST.zw;
    gl_Position = vec4(atlasUV * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char* kBakeAoFS = R"(
in vec3 vWorldNormal;
in vec4 vDirSpacePos;

uniform vec3 uSampleDir;       // Direction toward sphere sample
uniform float uDepthSpan;      // World-space depth range of orthographic frustum
uniform float uAoRadius;       // Max local occlusion radius (meters)
uniform float uAoTexelWorld;   // World-space size of 1 AO depth texel (meters)
uniform float uInvSamples;     // 1.0 / numAoSamples
uniform sampler2D uAoDepthMap;

out vec4 FragColor;

void main() {
    vec3 N = normalize(vWorldNormal);
    float ndl = max(dot(N, uSampleDir), 0.0);
    if (ndl <= 0.02) {
        FragColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    vec3 proj = vDirSpacePos.xyz / max(vDirSpacePos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    float vis = 1.0;
    if (proj.x >= 0.0 && proj.x <= 1.0 && proj.y >= 0.0 && proj.y <= 1.0 && proj.z >= 0.0 && proj.z <= 1.0) {
        vec2 texelSz = 1.0 / vec2(textureSize(uAoDepthMap, 0));
        float bias = clamp(uAoTexelWorld * (0.85 + 1.10 * (1.0 - ndl)), 0.04, 0.35);
        float visSum = 0.0;
        for (int ox = -1; ox <= 1; ++ox) {
            for (int oy = -1; oy <= 1; ++oy) {
                vec2 uv = clamp(proj.xy + vec2(float(ox), float(oy)) * texelSz, vec2(0.0005), vec2(0.9995));
                float occDepth = texture(uAoDepthMap, uv).r;
                float occDist = (proj.z - occDepth) * uDepthSpan;
                float tapVis = 1.0;
                if (occDist > bias && occDist < uAoRadius) {
                    // Tightened close-corner occlusion curve so creases, walls & ceilings read cleanly
                    float t = smoothstep(bias, uAoRadius, occDist);
                    tapVis = pow(t, 1.45);
                }
                visSum += tapVis;
            }
        }
        vis = visSum * (1.0 / 9.0);
    }
    float w = ndl * uInvSamples;
    FragColor = vec4(vis * w, w, 0.0, 0.0);
}
)";

constexpr const char* kBakeUvVS = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 5) in vec2 aUV2;

uniform mat4 uModel;
uniform mat4 uNormalMat;
uniform vec4 uAtlasST; // xy = scale, zw = offset

out vec3 vWorldPos;
out vec3 vWorldNormal;
out vec2 vAtlasUV;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vWorldNormal = normalize(mat3(uNormalMat) * aNormal);
    vec2 atlasUV = aUV2 * uAtlasST.xy + uAtlasST.zw;
    vAtlasUV = atlasUV;
    gl_Position = vec4(atlasUV * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char* kBakeUvFS = R"(
in vec3 vWorldPos;
in vec3 vWorldNormal;
in vec2 vAtlasUV;

uniform mat4 uLightSpaceMat;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform float uDirectStrength;
uniform float uAmbientStrength;
uniform float uShadowTexelWorld;
uniform float uLodNormalBias;
uniform float uUseAo;
uniform float uAoStrength;
uniform float uUseLocalLightMap;
uniform sampler2D uShadowMap;
uniform sampler2D uAoMap;
uniform sampler2D uLocalLightMap;
uniform int uBakedLightCount;
uniform vec4 uBLPosRange[64];
uniform vec4 uBLColorInner[64];
uniform vec4 uBLDirOuter[64];

out vec4 FragColor;

float SampleBakeShadow(vec4 lsPos, float ndotl) {
    vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) {
        return 0.0;
    }
    float bias = max(0.0008 * (1.0 - ndotl), 0.0002);
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float shadow = 0.0;
    for (int x = -2; x <= 2; ++x) {
        for (int y = -2; y <= 2; ++y) {
            float pcfDepth = texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r;
            shadow += (proj.z - bias > pcfDepth) ? 1.0 : 0.0;
        }
    }
    return shadow * (1.0 / 25.0);
}

void main() {
    vec3 N = normalize(vWorldNormal);
    vec3 toSun = normalize(-uSunDir);
    float ndotl = max(dot(N, toSun), 0.0);
    float normalBias = clamp(uShadowTexelWorld * (0.75 + 0.90 * (1.0 - ndotl)), 0.025, 0.14) + uLodNormalBias;
    vec4 lsPos = uLightSpaceMat * vec4(vWorldPos + N * normalBias, 1.0);
    float shadow = (ndotl > 0.001) ? SampleBakeShadow(lsPos, ndotl) : 1.0;
    float sunVis = (1.0 - shadow) * ndotl;

    float ao = 1.0;
    if (uUseAo > 0.5) {
        vec2 aoUV = clamp(vAtlasUV, vec2(0.0005), vec2(0.9995));
        vec2 aoData = texture(uAoMap, aoUV).rg;
        if (aoData.y <= 0.0005) {
            // UV2 chart gutter fallback: average valid immediate cardinal neighbors
            vec2 stepUV = 1.0 / vec2(textureSize(uAoMap, 0));
            vec2 acc = vec2(0.0);
            vec2 n0 = texture(uAoMap, clamp(aoUV + vec2( stepUV.x, 0.0), vec2(0.0005), vec2(0.9995))).rg;
            vec2 n1 = texture(uAoMap, clamp(aoUV + vec2(-stepUV.x, 0.0), vec2(0.0005), vec2(0.9995))).rg;
            vec2 n2 = texture(uAoMap, clamp(aoUV + vec2(0.0,  stepUV.y), vec2(0.0005), vec2(0.9995))).rg;
            vec2 n3 = texture(uAoMap, clamp(aoUV + vec2(0.0, -stepUV.y), vec2(0.0005), vec2(0.9995))).rg;
            if (n0.y > 0.0005) acc += n0;
            if (n1.y > 0.0005) acc += n1;
            if (n2.y > 0.0005) acc += n2;
            if (n3.y > 0.0005) acc += n3;
            aoData = acc;
        }
        if (aoData.y > 0.0005) {
            float rawAo = clamp(aoData.x / aoData.y, 0.0, 1.0);
            ao = mix(1.0, rawAo, clamp(uAoStrength, 0.0, 1.0));
        }
    }

    float hemi = N.y * 0.5 + 0.5;
    vec3 skyBounce = vec3(0.46, 0.52, 0.62);
    vec3 warmBounce = vec3(0.58, 0.52, 0.45);
    vec3 ambientCol = mix(warmBounce * 0.50, skyBounce, hemi) * uAmbientStrength * ao;
    vec3 directCol = uSunColor * sunVis * uDirectStrength;

    vec3 localCol = vec3(0.0);
    if (uUseLocalLightMap > 0.5) {
        localCol = texture(uLocalLightMap, clamp(vAtlasUV, vec2(0.0005), vec2(0.9995))).rgb;
    } else {
        for (int i = 0; i < uBakedLightCount; ++i) {
            vec3 toL = uBLPosRange[i].xyz - vWorldPos;
            float dist = length(toL);
            float range = max(uBLPosRange[i].w, 0.01);
            if (dist < range && dist > 1e-4) {
                vec3 L = toL / dist;
                float lNdotL = max(dot(N, L), 0.0);
                if (lNdotL > 0.0) {
                    float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
                    float atten = (t * t) / (1.0 + 0.15 * dist * dist);
                    float spot = 1.0;
                    if (uBLColorInner[i].w > -1.5) {
                        float cosTheta = dot(-L, normalize(uBLDirOuter[i].xyz));
                        spot = smoothstep(uBLDirOuter[i].w, max(uBLColorInner[i].w, uBLDirOuter[i].w + 0.001), cosTheta);
                    }
                    localCol += uBLColorInner[i].rgb * lNdotL * atten * spot * 1.4;
                }
            }
        }
    }

    vec3 total = clamp(ambientCol + directCol + localCol, vec3(0.0), vec3(1.0));
    FragColor = vec4(total, 1.0);
}
)";

SkinnedMesh CreateLightmapUnitBoxMesh() {
    std::vector<assets::SkinnedVertex> verts;
    std::vector<uint32_t> indices;
    verts.reserve(24);
    indices.reserve(36);

    struct FaceDef {
        glm::vec3 n;
        glm::vec3 p[4];
        int tileX;
        int tileY;
    };
    const FaceDef faces[6] = {
        {{ 0,  0,  1}, {{-0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}}, 0, 0},
        {{ 0,  0, -1}, {{ 0.5f,-0.5f,-0.5f}, {-0.5f,-0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}}, 1, 0},
        {{ 1,  0,  0}, {{ 0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}, { 0.5f, 0.5f, 0.5f}}, 2, 0},
        {{-1,  0,  0}, {{-0.5f,-0.5f,-0.5f}, {-0.5f,-0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f,-0.5f}}, 0, 1},
        {{ 0,  1,  0}, {{-0.5f, 0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, { 0.5f, 0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f}}, 1, 1},
        {{ 0, -1,  0}, {{-0.5f,-0.5f,-0.5f}, { 0.5f,-0.5f,-0.5f}, { 0.5f,-0.5f, 0.5f}, {-0.5f,-0.5f, 0.5f}}, 2, 1},
    };
    const glm::vec2 qUV[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const float cellW = 1.0f / 3.0f;
    const float cellH = 1.0f / 2.0f;
    const float pad = 0.03f;

    for (const auto& f : faces) {
        const uint32_t base = static_cast<uint32_t>(verts.size());
        for (int i = 0; i < 4; ++i) {
            assets::SkinnedVertex v{};
            v.position = f.p[i];
            v.normal = f.n;
            v.uv = qUV[i];
            v.uv2 = {
                (f.tileX + pad + qUV[i].x * (1.0f - 2.0f * pad)) * cellW,
                (f.tileY + pad + qUV[i].y * (1.0f - 2.0f * pad)) * cellH
            };
            verts.push_back(v);
        }
        indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
        indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    }
    SkinnedMesh mesh;
    mesh.Create(verts, indices);
    return mesh;
}

int NextPowerOfTwo(int v, int minVal, int maxVal) {
    int p = minVal;
    while (p < v && p < maxVal) p <<= 1;
    return std::clamp(p, minVal, maxVal);
}

void PostProcessLightmapPixels(std::vector<uint8_t>& rgba, int res, int dilationPx, float ambientStrength, bool blurPass) {
    const size_t pixelCount = static_cast<size_t>(res) * static_cast<size_t>(res);
    std::vector<uint8_t> origValid(pixelCount, 0);
    for (size_t p = 0; p < pixelCount; ++p) {
        if (rgba[p * 4u + 3u] > 0) origValid[p] = 1;
    }

    // Edge-preserving 3x3 denoise ONLY across originally-rasterized texels (never bleeds gutter/other charts!)
    if (blurPass) {
        std::vector<uint8_t> blurred = rgba;
        constexpr int kW[3][3] = {{1, 2, 1}, {2, 4, 2}, {1, 2, 1}};
        for (int y = 0; y < res; ++y) {
            for (int x = 0; x < res; ++x) {
                const size_t pIdx = static_cast<size_t>(y) * static_cast<size_t>(res) + static_cast<size_t>(x);
                if (!origValid[pIdx]) continue;
                int r = 0, g = 0, b = 0, wSum = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int sy = y + dy;
                    if (sy < 0 || sy >= res) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int sx = x + dx;
                        if (sx < 0 || sx >= res) continue;
                        const size_t sp = static_cast<size_t>(sy) * static_cast<size_t>(res) + static_cast<size_t>(sx);
                        if (!origValid[sp]) continue;
                        const int w = kW[dy + 1][dx + 1];
                        r += rgba[sp * 4u + 0u] * w;
                        g += rgba[sp * 4u + 1u] * w;
                        b += rgba[sp * 4u + 2u] * w;
                        wSum += w;
                    }
                }
                if (wSum > 0) {
                    blurred[pIdx * 4u + 0u] = static_cast<uint8_t>(r / wSum);
                    blurred[pIdx * 4u + 1u] = static_cast<uint8_t>(g / wSum);
                    blurred[pIdx * 4u + 2u] = static_cast<uint8_t>(b / wSum);
                    blurred[pIdx * 4u + 3u] = 255;
                }
            }
        }
        rgba.swap(blurred);
    }

    const int dilPasses = std::clamp(dilationPx, 0, 12);
    if (dilPasses > 0) {
        std::vector<uint8_t> tmp = rgba;
        for (int pass = 0; pass < dilPasses; ++pass) {
            bool anyFilled = false;
            for (int y = 0; y < res; ++y) {
                for (int x = 0; x < res; ++x) {
                    const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(res) + static_cast<size_t>(x)) * 4u;
                    if (rgba[idx + 3] > 0) continue;
                    int rSum = 0, gSum = 0, bSum = 0, cnt = 0;
                    for (int dy = -1; dy <= 1; ++dy) {
                        const int ny = y + dy;
                        if (ny < 0 || ny >= res) continue;
                        for (int dx = -1; dx <= 1; ++dx) {
                            const int nx = x + dx;
                            if (nx < 0 || nx >= res) continue;
                            const size_t nIdx = (static_cast<size_t>(ny) * static_cast<size_t>(res) + static_cast<size_t>(nx)) * 4u;
                            if (rgba[nIdx + 3] > 0) {
                                rSum += rgba[nIdx + 0];
                                gSum += rgba[nIdx + 1];
                                bSum += rgba[nIdx + 2];
                                ++cnt;
                            }
                        }
                    }
                    if (cnt > 0) {
                        tmp[idx + 0] = static_cast<uint8_t>(rSum / cnt);
                        tmp[idx + 1] = static_cast<uint8_t>(gSum / cnt);
                        tmp[idx + 2] = static_cast<uint8_t>(bSum / cnt);
                        tmp[idx + 3] = 255;
                        anyFilled = true;
                    }
                }
            }
            rgba.swap(tmp);
            tmp = rgba;
            if (!anyFilled) break;
        }
    }

    const uint8_t ambR = static_cast<uint8_t>(std::clamp(0.45f * ambientStrength, 0.05f, 1.0f) * 255.0f);
    const uint8_t ambG = static_cast<uint8_t>(std::clamp(0.48f * ambientStrength, 0.05f, 1.0f) * 255.0f);
    const uint8_t ambB = static_cast<uint8_t>(std::clamp(0.55f * ambientStrength, 0.05f, 1.0f) * 255.0f);
    for (size_t i = 0; i < rgba.size(); i += 4u) {
        if (rgba[i + 3] == 0) {
            rgba[i + 0] = ambR;
            rgba[i + 1] = ambG;
            rgba[i + 2] = ambB;
        }
        rgba[i + 3] = 255;
    }
}

// -----------------------------------------------------------------------------
// CPU Baker Helpers (Raytraced AO + Shadows)
// -----------------------------------------------------------------------------
struct BakeBox {
    glm::mat4 invModel{1.0f};
    glm::vec3 aabbMin{0.0f};
    glm::vec3 aabbMax{0.0f};
    bool isFloorLike = false;
};

bool RayIntersectsUnitBox(const glm::vec3& orig, const glm::vec3& dir, float maxT, float& outT) {
    float tMin = 0.0f;
    float tMax = maxT;
    for (int axis = 0; axis < 3; ++axis) {
        const float o = orig[axis];
        const float d = dir[axis];
        if (std::abs(d) < 1e-6f) {
            if (o < -0.5f || o > 0.5f) return false;
        } else {
            const float invD = 1.0f / d;
            float t1 = (-0.5f - o) * invD;
            float t2 = ( 0.5f - o) * invD;
            if (t1 > t2) std::swap(t1, t2);
            tMin = std::max(tMin, t1);
            tMax = std::min(tMax, t2);
            if (tMin > tMax) return false;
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
        if (!RayIntersectsAABB(worldOrig, invDir, b.aabbMin, b.aabbMax, maxDist)) continue;
        const glm::vec3 localOrig = glm::vec3(b.invModel * glm::vec4(worldOrig, 1.0f));
        const glm::vec3 localDir  = glm::vec3(b.invModel * glm::vec4(worldDir, 0.0f));
        float hitT = 0.0f;
        if (RayIntersectsUnitBox(localOrig, localDir, maxDist, hitT)) return true;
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
        if (!RayIntersectsAABB(rayOrig, invDir, b.aabbMin, b.aabbMax, bestT)) continue;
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

LightmapBakeResult BakeCPU(const scene::LevelData& level,
                           const glm::vec3& lightDir,
                           const glm::vec3& lightColor,
                           const LightmapBakeSettings& settings,
                           scene::ModelManager* models) {
    const auto tStart = std::chrono::steady_clock::now();

    LightmapBakeResult result;
    const int maxSz = std::clamp(settings.maxLightmapSize, 64, 4096);
    const int res = std::clamp(settings.resolution, 32, std::min(maxSz, 512));
    result.width = res;
    result.height = res;
    result.usedGpu = false;
    result.rgbaPixels.resize(static_cast<size_t>(res) * static_cast<size_t>(res) * 4u, 255);

    std::vector<BakeBox> boxes;
    boxes.reserve(level.entities.size());
    glm::vec2 minXZ{ std::numeric_limits<float>::max()};
    glm::vec2 maxXZ{-std::numeric_limits<float>::max()};
    float maxY = 4.0f;

    for (const scene::LevelEntity& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e) || e.type != scene::EntityType::StaticMesh) continue;
        if (e.colliderOnly || e.lodLevel > 0) continue;

        glm::vec3 localMin{-0.5f}, localMax{0.5f};
        if (!e.modelPath.empty()) {
            if (!settings.bakeCustomMeshes || !models) continue;
            const Model* mdl = models->GetOrLoad(e.modelPath, e.modelTexturePath);
            if (!mdl || e.modelSubMeshIndex < 0 || e.modelSubMeshIndex >= static_cast<int>(mdl->GetSubMeshes().size())) continue;
            const auto& sub = mdl->GetSubMeshes()[e.modelSubMeshIndex];
            localMin = sub.aabbMin;
            localMax = sub.aabbMax;
        }

        const glm::mat4 world = level.ComputeEntityWorldMatrix(e);
        const glm::vec3 c = (localMin + localMax) * 0.5f;
        const glm::vec3 sz = glm::max(localMax - localMin, glm::vec3{0.05f});
        const glm::mat4 boxMat = world * glm::translate(glm::mat4(1.0f), c) * glm::scale(glm::mat4(1.0f), sz);

        BakeBox box;
        box.invModel = glm::inverse(boxMat);
        glm::vec3 bMin{ std::numeric_limits<float>::max()};
        glm::vec3 bMax{-std::numeric_limits<float>::max()};
        for (int cx = -1; cx <= 1; cx += 2) {
            for (int cy = -1; cy <= 1; cy += 2) {
                for (int cz = -1; cz <= 1; cz += 2) {
                    const glm::vec3 corner = glm::vec3(boxMat * glm::vec4(0.5f * cx, 0.5f * cy, 0.5f * cz, 1.0f));
                    bMin = glm::min(bMin, corner);
                    bMax = glm::max(bMax, corner);
                }
            }
        }
        box.aabbMin = bMin;
        box.aabbMax = bMax;
        const glm::vec3 worldExt = bMax - bMin;
        box.isFloorLike = (worldExt.y <= 0.8f && (worldExt.x >= 4.0f || worldExt.z >= 4.0f));
        boxes.push_back(box);
        ++result.bakedMeshCount;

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

    const glm::vec3 toSun = glm::normalize(-lightDir);
    const glm::vec3 upRef = (std::abs(toSun.y) < 0.95f) ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{1.0f, 0.0f, 0.0f};
    const glm::vec3 sunRight = glm::normalize(glm::cross(upRef, toSun));
    const glm::vec3 sunUp = glm::normalize(glm::cross(toSun, sunRight));

    const int aoCount = std::clamp(settings.aoSamples, 4, 64);
    std::vector<glm::vec3> aoDirs(static_cast<size_t>(aoCount));
    for (int i = 0; i < aoCount; ++i) aoDirs[static_cast<size_t>(i)] = FibonacciHemisphere(i, aoCount);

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

    const auto bakedLights = CollectBakedLights(level);
    result.bakedLightCount = static_cast<int>(bakedLights.size());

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

            int litSun = 0;
            for (const glm::vec3& sd : sunDirs) {
                if (!TraceAnyHit(boxes, samplePos, sd, sunRayDist)) ++litSun;
            }
            const float sunVis = static_cast<float>(litSun) / static_cast<float>(sunCount);

            float ao = 1.0f;
            if (settings.bakeAo) {
                int unoccludedAo = 0;
                for (const glm::vec3& ad : aoDirs) {
                    if (!TraceAnyHit(boxes, samplePos, ad, settings.aoRadius)) ++unoccludedAo;
                }
                const float rawAo = static_cast<float>(unoccludedAo) / static_cast<float>(aoCount);
                ao = glm::mix(1.0f, rawAo, std::clamp(settings.aoStrength, 0.0f, 1.0f));
            }

            glm::vec3 localBaked{0.0f};
            for (const BakedLocalLight& bl : bakedLights) {
                const glm::vec3 toL = bl.pos - samplePos;
                const float dist = glm::length(toL);
                if (dist >= bl.range || dist <= 1e-4f) continue;
                const glm::vec3 L = toL / dist;
                const float ndl = std::max(L.y, 0.0f);
                if (ndl <= 0.0001f) continue;
                float spot = 1.0f;
                if (bl.isSpot) {
                    const float cosTheta = glm::dot(-L, bl.dir);
                    if (cosTheta <= bl.cosOuter) continue;
                    const float span = std::max(bl.cosInner - bl.cosOuter, 0.001f);
                    const float s = std::clamp((cosTheta - bl.cosOuter) / span, 0.0f, 1.0f);
                    spot = s * s * (3.0f - 2.0f * s);
                }
                if (TraceAnyHit(boxes, samplePos, L, std::max(dist - 0.15f, 0.05f))) continue;
                const float t = std::clamp(1.0f - (dist / bl.range) * (dist / bl.range), 0.0f, 1.0f);
                const float atten = (t * t) / (1.0f + 0.15f * dist * dist);
                localBaked += bl.colorInt * ndl * atten * spot * 1.4f;
            }

            const glm::vec3 ambientCol = glm::mix(warmBounce * 0.45f, skyBounce, ao) * (0.35f + 0.65f * ao) * settings.ambientStrength;
            const glm::vec3 directCol = lightColor * sunVis * settings.directStrength;
            accum[static_cast<size_t>(y) * static_cast<size_t>(res) + static_cast<size_t>(x)] = ambientCol + directCol + localBaked;
        }
    }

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

    for (size_t i = 0; i < accum.size(); ++i) {
        const glm::vec3 c = glm::clamp(accum[i], glm::vec3{0.0f}, glm::vec3{1.0f});
        result.rgbaPixels[i * 4 + 0] = static_cast<uint8_t>(c.r * 255.0f + 0.5f);
        result.rgbaPixels[i * 4 + 1] = static_cast<uint8_t>(c.g * 255.0f + 0.5f);
        result.rgbaPixels[i * 4 + 2] = static_cast<uint8_t>(c.b * 255.0f + 0.5f);
        result.rgbaPixels[i * 4 + 3] = 255;
    }

    result.pages.push_back({res, res, result.rgbaPixels});
    const auto tEnd = std::chrono::steady_clock::now();
    result.bakeTimeMs = std::chrono::duration<float, std::milli>(tEnd - tStart).count();
    FPS_LOG_INFO("CPU Lightmap baked (%dx%d, %d meshes, %d baked lights, %.1f ms)",
                 res, res, result.bakedMeshCount, result.bakedLightCount, result.bakeTimeMs);
    return result;
}

} // namespace

// -----------------------------------------------------------------------------
// Overlap Detection & Auto Lightmap UV2 Unwrapping (6-Axis Box Projection)
// -----------------------------------------------------------------------------
bool LightmapBaker::HasOverlappingOrOutOfBoundsUV2(const GpuSubMesh& sub) {
    if (sub.cpuVertices.empty() || sub.collisionIndices.size() < 3) return false;
    for (const auto& v : sub.cpuVertices) {
        if (v.uv2.x < -0.01f || v.uv2.x > 1.01f || v.uv2.y < -0.01f || v.uv2.y > 1.01f) return true;
    }

    constexpr int kGrid = 64;
    std::array<uint8_t, kGrid * kGrid> hits{};
    int coveredCells = 0, overlappedCells = 0;

    const size_t triCount = sub.collisionIndices.size() / 3;
    for (size_t t = 0; t < triCount; ++t) {
        const uint32_t i0 = sub.collisionIndices[t * 3 + 0];
        const uint32_t i1 = sub.collisionIndices[t * 3 + 1];
        const uint32_t i2 = sub.collisionIndices[t * 3 + 2];
        if (i0 >= sub.cpuVertices.size() || i1 >= sub.cpuVertices.size() || i2 >= sub.cpuVertices.size()) continue;

        const glm::vec2 p0 = sub.cpuVertices[i0].uv2 * static_cast<float>(kGrid);
        const glm::vec2 p1 = sub.cpuVertices[i1].uv2 * static_cast<float>(kGrid);
        const glm::vec2 p2 = sub.cpuVertices[i2].uv2 * static_cast<float>(kGrid);

        const int minX = std::clamp(static_cast<int>(std::floor(std::min({p0.x, p1.x, p2.x}))), 0, kGrid - 1);
        const int maxX = std::clamp(static_cast<int>(std::floor(std::max({p0.x, p1.x, p2.x}))), 0, kGrid - 1);
        const int minY = std::clamp(static_cast<int>(std::floor(std::min({p0.y, p1.y, p2.y}))), 0, kGrid - 1);
        const int maxY = std::clamp(static_cast<int>(std::floor(std::max({p0.y, p1.y, p2.y}))), 0, kGrid - 1);

        auto edge = [](const glm::vec2& a, const glm::vec2& b, const glm::vec2& c) {
            return (c.x - a.x) * (b.y - a.y) - (c.y - a.y) * (b.x - a.x);
        };
        const float area = edge(p0, p1, p2);
        if (std::abs(area) < 1e-4f) continue;

        for (int y = minY; y <= maxY; ++y) {
            for (int x = minX; x <= maxX; ++x) {
                const glm::vec2 p{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                const float e0 = edge(p0, p1, p);
                const float e1 = edge(p1, p2, p);
                const float e2 = edge(p2, p0, p);
                const bool inside = (area > 0.0f) ? (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f)
                                                  : (e0 <= 0.0f && e1 <= 0.0f && e2 <= 0.0f);
                if (inside) {
                    const size_t cell = static_cast<size_t>(y * kGrid + x);
                    if (hits[cell] == 0) { hits[cell] = 1; ++coveredCells; }
                    else if (hits[cell] == 1) { hits[cell] = 2; ++overlappedCells; }
                }
            }
        }
    }
    return coveredCells > 0 && (static_cast<float>(overlappedCells) / static_cast<float>(coveredCells)) > 0.05f;
}

bool LightmapBaker::AutoGenerateLightmapUV2(GpuSubMesh& sub, float chartPaddingFrac, bool useXatlas) {
    if (sub.cpuVertices.empty() || sub.collisionIndices.size() < 3) return false;

    const float pad = std::clamp(chartPaddingFrac, 0.002f, 0.05f);

    if (useXatlas) {
        xatlas::Atlas* atlas = xatlas::Create();
        if (atlas) {
            xatlas::MeshDecl decl{};
            decl.vertexCount = static_cast<uint32_t>(sub.cpuVertices.size());
            decl.vertexPositionData = &sub.cpuVertices[0].position;
            decl.vertexPositionStride = static_cast<uint32_t>(sizeof(assets::SkinnedVertex));
            decl.vertexNormalData = &sub.cpuVertices[0].normal;
            decl.vertexNormalStride = static_cast<uint32_t>(sizeof(assets::SkinnedVertex));
            decl.vertexUvData = &sub.cpuVertices[0].uv;
            decl.vertexUvStride = static_cast<uint32_t>(sizeof(assets::SkinnedVertex));
            decl.indexCount = static_cast<uint32_t>(sub.collisionIndices.size());
            decl.indexData = sub.collisionIndices.data();
            decl.indexFormat = xatlas::IndexFormat::UInt32;

            const xatlas::AddMeshError err = xatlas::AddMesh(atlas, decl, 1);
            if (err == xatlas::AddMeshError::Success) {
                xatlas::ChartOptions chartOpts{};
                chartOpts.maxIterations = 1;
                chartOpts.normalSeamWeight = 4.0f;
                chartOpts.fixWinding = true;

                xatlas::PackOptions packOpts{};
                packOpts.padding = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(pad * 256.0f)), 1, 8));
                packOpts.resolution = 0; // Single normalized atlas per submesh
                packOpts.bilinear = true;
                packOpts.bruteForce = false;
                packOpts.rotateChartsToAxis = true;
                packOpts.rotateCharts = true;

                xatlas::Generate(atlas, chartOpts, packOpts);

                if (atlas->meshCount == 1 && atlas->width > 0 && atlas->height > 0) {
                    const xatlas::Mesh& outMesh = atlas->meshes[0];
                    if (outMesh.vertexCount > 0 && outMesh.indexCount >= 3) {
                        const float invW = 1.0f / static_cast<float>(atlas->width);
                        const float invH = 1.0f / static_cast<float>(atlas->height);

                        std::vector<assets::SkinnedVertex> newVerts;
                        newVerts.reserve(outMesh.vertexCount);
                        for (uint32_t vi = 0; vi < outMesh.vertexCount; ++vi) {
                            const xatlas::Vertex& xv = outMesh.vertexArray[vi];
                            if (xv.xref >= sub.cpuVertices.size()) {
                                newVerts.clear();
                                break;
                            }
                            assets::SkinnedVertex v = sub.cpuVertices[xv.xref];
                            v.uv2 = glm::clamp(glm::vec2{xv.uv[0] * invW, xv.uv[1] * invH},
                                               glm::vec2{0.0f}, glm::vec2{1.0f});
                            newVerts.push_back(v);
                        }

                        if (!newVerts.empty()) {
                            std::vector<uint32_t> newIndices(outMesh.indexArray, outMesh.indexArray + outMesh.indexCount);
                            sub.cpuVertices = std::move(newVerts);
                            sub.collisionIndices = std::move(newIndices);
                            sub.collisionPositions.clear();
                            sub.collisionPositions.reserve(sub.cpuVertices.size());
                            for (const auto& v : sub.cpuVertices) {
                                sub.collisionPositions.push_back(v.position);
                            }
                            sub.hasUv2 = true;
                            sub.uv2AutoGenerated = true;
                            sub.uv2PadFrac = pad;
                            sub.mesh.Create(sub.cpuVertices, sub.collisionIndices);
                            xatlas::Destroy(atlas);
                            return true;
                        }
                    }
                }
            } else {
                FPS_LOG_WARN("xatlas::AddMesh failed (%s); falling back to box-projection UV2.",
                             xatlas::StringForEnum(err));
            }
            xatlas::Destroy(atlas);
        }
    }

    struct ChartTri {
        assets::SkinnedVertex v[3];
        glm::vec2 proj[3];
    };
    std::array<std::vector<ChartTri>, 6> charts;

    const size_t triCount = sub.collisionIndices.size() / 3;
    for (size_t t = 0; t < triCount; ++t) {
        const uint32_t i0 = sub.collisionIndices[t * 3 + 0];
        const uint32_t i1 = sub.collisionIndices[t * 3 + 1];
        const uint32_t i2 = sub.collisionIndices[t * 3 + 2];
        if (i0 >= sub.cpuVertices.size() || i1 >= sub.cpuVertices.size() || i2 >= sub.cpuVertices.size()) continue;

        ChartTri ct;
        ct.v[0] = sub.cpuVertices[i0];
        ct.v[1] = sub.cpuVertices[i1];
        ct.v[2] = sub.cpuVertices[i2];

        glm::vec3 faceN = glm::cross(ct.v[1].position - ct.v[0].position, ct.v[2].position - ct.v[0].position);
        if (glm::dot(faceN, faceN) < 1e-10f) faceN = ct.v[0].normal + ct.v[1].normal + ct.v[2].normal;
        const glm::vec3 absN = glm::abs(faceN);
        int axis = 0;
        if (absN.x >= absN.y && absN.x >= absN.z) axis = (faceN.x >= 0.0f) ? 0 : 1;
        else if (absN.y >= absN.x && absN.y >= absN.z) axis = (faceN.y >= 0.0f) ? 2 : 3;
        else axis = (faceN.z >= 0.0f) ? 4 : 5;

        for (int k = 0; k < 3; ++k) {
            const glm::vec3& p = ct.v[k].position;
            if (axis == 0 || axis == 1)      ct.proj[k] = {p.z, p.y};
            else if (axis == 2 || axis == 3) ct.proj[k] = {p.x, p.z};
            else                             ct.proj[k] = {p.x, p.y};
        }
        charts[static_cast<size_t>(axis)].push_back(ct);
    }

    struct ChartBox {
        int islandIndex = 0;
        glm::vec2 bMin{0.0f};
        glm::vec2 bMax{0.0f};
        glm::vec2 size{0.0f};
        glm::vec2 packedPos{0.0f};
    };

    // Split each of the 6 axis groups into connected mesh islands so non-convex surfaces
    // (e.g. interior floors + exterior roofs, recessed walls) never stack on the same UV2 pixels!
    auto quantizePosKey = [](const glm::vec3& p) -> uint64_t {
        const int64_t qx = static_cast<int64_t>(std::llround(p.x * 200.0f)) & 0x1FFFFFll;
        const int64_t qy = static_cast<int64_t>(std::llround(p.y * 200.0f)) & 0x1FFFFFll;
        const int64_t qz = static_cast<int64_t>(std::llround(p.z * 200.0f)) & 0x1FFFFFll;
        return (static_cast<uint64_t>(qx) << 42) | (static_cast<uint64_t>(qy) << 21) | static_cast<uint64_t>(qz);
    };

    std::vector<std::vector<ChartTri>> islands;
    std::vector<ChartBox> boxes;
    float totalArea = 0.0f;

    for (int a = 0; a < 6; ++a) {
        const auto& tris = charts[static_cast<size_t>(a)];
        if (tris.empty()) continue;

        const size_t n = tris.size();
        std::vector<int> parent(n);
        for (size_t i = 0; i < n; ++i) parent[i] = static_cast<int>(i);
        auto findRoot = [&](int x) {
            while (parent[x] != x) {
                parent[x] = parent[parent[x]];
                x = parent[x];
            }
            return x;
        };
        auto unite = [&](int x, int y) {
            x = findRoot(x);
            y = findRoot(y);
            if (x != y) {
                if (x < y) parent[y] = x;
                else parent[x] = y;
            }
        };

        std::unordered_map<uint64_t, int> vertOwner;
        vertOwner.reserve(n * 2);
        for (size_t i = 0; i < n; ++i) {
            for (int k = 0; k < 3; ++k) {
                const uint64_t key = quantizePosKey(tris[i].v[k].position);
                auto [it, inserted] = vertOwner.emplace(key, static_cast<int>(i));
                if (!inserted) {
                    unite(static_cast<int>(i), it->second);
                }
            }
        }

        // Group deterministically in first-appearance order
        std::unordered_map<int, int> rootToIsland;
        for (size_t i = 0; i < n; ++i) {
            const int r = findRoot(static_cast<int>(i));
            auto it = rootToIsland.find(r);
            int islIdx = 0;
            if (it == rootToIsland.end()) {
                islIdx = static_cast<int>(islands.size());
                rootToIsland.emplace(r, islIdx);
                islands.emplace_back();
            } else {
                islIdx = it->second;
            }
            islands[static_cast<size_t>(islIdx)].push_back(tris[i]);
        }
    }

    for (size_t ii = 0; ii < islands.size(); ++ii) {
        const auto& tris = islands[ii];
        if (tris.empty()) continue;
        glm::vec2 mn{ std::numeric_limits<float>::max()};
        glm::vec2 mx{-std::numeric_limits<float>::max()};
        for (const auto& ct : tris) {
            for (int k = 0; k < 3; ++k) {
                mn = glm::min(mn, ct.proj[k]);
                mx = glm::max(mx, ct.proj[k]);
            }
        }
        glm::vec2 sz = glm::max(mx - mn, glm::vec2{1e-4f});
        boxes.push_back({static_cast<int>(ii), mn, mx, sz, {0.0f, 0.0f}});
        totalArea += sz.x * sz.y;
    }
    if (boxes.empty()) return false;

    std::stable_sort(boxes.begin(), boxes.end(), [](const ChartBox& a, const ChartBox& b) { return a.size.y > b.size.y; });

    const float padBox = std::clamp(chartPaddingFrac, 0.002f, 0.05f);
    float shelfW = std::sqrt(totalArea * 1.25f);
    for (const auto& b : boxes) shelfW = std::max(shelfW, b.size.x * 1.05f);

    float curX = 0.0f, curY = 0.0f, rowH = 0.0f, maxX = 0.0f;
    const float worldPad = shelfW * padBox;
    for (auto& b : boxes) {
        if (curX > 0.0f && curX + b.size.x > shelfW) {
            curX = 0.0f;
            curY += rowH + worldPad;
            rowH = 0.0f;
        }
        b.packedPos = {curX, curY};
        curX += b.size.x + worldPad;
        maxX = std::max(maxX, curX);
        rowH = std::max(rowH, b.size.y);
    }
    const float packedSpan = std::max({maxX, curY + rowH + worldPad, 1e-4f});

    std::vector<assets::SkinnedVertex> newVerts;
    std::vector<uint32_t> newIndices;
    newVerts.reserve(triCount * 3);
    newIndices.reserve(triCount * 3);

    const float margin = pad * 0.5f;
    const float usable = std::max(1.0f - 2.0f * margin, 0.5f);
    for (const auto& b : boxes) {
        for (const auto& ct : islands[static_cast<size_t>(b.islandIndex)]) {
            const uint32_t baseIdx = static_cast<uint32_t>(newVerts.size());
            for (int k = 0; k < 3; ++k) {
                assets::SkinnedVertex v = ct.v[k];
                const glm::vec2 uvLocal = (b.packedPos + (ct.proj[k] - b.bMin)) / packedSpan;
                v.uv2 = glm::clamp(uvLocal * usable + glm::vec2{margin}, glm::vec2{0.0f}, glm::vec2{1.0f});
                newVerts.push_back(v);
            }
            newIndices.push_back(baseIdx + 0);
            newIndices.push_back(baseIdx + 1);
            newIndices.push_back(baseIdx + 2);
        }
    }

    sub.cpuVertices = std::move(newVerts);
    sub.collisionIndices = std::move(newIndices);
    sub.collisionPositions.clear();
    sub.collisionPositions.reserve(sub.cpuVertices.size());
    for (const auto& v : sub.cpuVertices) {
        sub.collisionPositions.push_back(v.position);
    }
    sub.hasUv2 = true;
    sub.uv2AutoGenerated = true;
    sub.uv2PadFrac = pad;
    sub.mesh.Create(sub.cpuVertices, sub.collisionIndices);
    return true;
}

// -----------------------------------------------------------------------------
// Main Entry Point (GPU Multi-Page UV2 Atlas + GPU Hemisphere AO + CPU Fallback)
// -----------------------------------------------------------------------------
LightmapBakeResult LightmapBaker::Bake(const scene::LevelData& level,
                                       const glm::vec3& lightDir,
                                       const glm::vec3& lightColor,
                                       const LightmapBakeSettings& settings) {
    return BakeCPU(level, lightDir, lightColor, settings, nullptr);
}

LightmapBakeResult LightmapBaker::Bake(scene::LevelData& level,
                                       const glm::vec3& lightDir,
                                       const glm::vec3& lightColor,
                                       const LightmapBakeSettings& settings,
                                       scene::ModelManager* models,
                                       MaterialManager* materials) {
    if (settings.backend == LightmapBakeBackend::CPU) {
        for (auto& e : level.entities) {
            e.lightmapScaleOffset = {0.0f, 0.0f, 0.0f, 0.0f};
            e.lightmapIndex = 0;
        }
        return BakeCPU(level, lightDir, lightColor, settings, models);
    }

    const auto tStart = std::chrono::steady_clock::now();

    GLint hwMaxTex = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &hwMaxTex);
    const int maxPageSize = std::clamp(std::min(settings.maxLightmapSize, static_cast<int>(hwMaxTex)), 128, 4096);
    const int padPx = std::clamp(settings.chartPaddingPx, 1, 16);

    Shader shadowSh, shadowCutSh, aoSh, bakeSh, localShadowSh, localShadowCutSh, localLightSh;
    if (!shadowSh.Compile(kBakeShadowVS, kBakeShadowFS) ||
        !aoSh.Compile(kBakeAoVS, kBakeAoFS) ||
        !bakeSh.Compile(kBakeUvVS, kBakeUvFS)) {
        FPS_LOG_ERROR("GPU Lightmap Baker shader compile failed — falling back to CPU baker");
        return BakeCPU(level, lightDir, lightColor, settings, models);
    }
    const bool hasCutoutShadowSh = shadowCutSh.Compile(kBakeShadowCutoutVS, kBakeShadowCutoutFS);
    const bool hasLocalShadowShaders =
        localShadowSh.Compile(kBakeLocalShadowVS, kBakeLocalShadowFS) &&
        localLightSh.Compile(kBakeLocalLightVS, kBakeLocalLightFS);
    const bool hasLocalCutoutShadowSh = hasLocalShadowShaders &&
        localShadowCutSh.Compile(kBakeLocalShadowCutoutVS, kBakeLocalShadowCutoutFS);

    struct BakeItem {
        size_t entityIndex = 0;
        glm::mat4 world{1.0f};
        glm::mat4 normalMat{1.0f};
        const SkinnedMesh* mesh = nullptr;
        float surfaceSqrt = 1.0f; // sqrt(world surface area in m^2)
        int tilePx = 32;
        int pageIndex = 0;
        int packX = 0;
        int packY = 0;
        glm::vec4 atlasST{0.0f};
        bool castsShadow = true;  // Always (-1) and LOD0 (0) cast shadows/AO; LOD1/LOD2 receive lightmaps without casting false self-shadows
        bool receivesLightmap = true; // False for shadow-only multi-submesh whole-model casters
        glm::vec3 worldMin{0.0f};
        glm::vec3 worldMax{0.0f};
        const Texture* alphaTex = nullptr;
        float alphaCutoff = 0.0f;
        glm::vec2 uvTiling{1.0f, 1.0f};
    };

    SkinnedMesh unitBoxMesh = CreateLightmapUnitBoxMesh();
    std::vector<BakeItem> items;
    items.reserve(level.entities.size());

    glm::vec3 sceneMin{ std::numeric_limits<float>::max()};
    glm::vec3 sceneMax{-std::numeric_limits<float>::max()};

    LightmapBakeResult result;
    result.usedGpu = true;

    // 1. Collect bakeable static meshes (including LOD1/LOD2 as lightmap receivers) & fix overlapping UV2s
    for (size_t ei = 0; ei < level.entities.size(); ++ei) {
        scene::LevelEntity& e = level.entities[ei];
        e.lightmapScaleOffset = {0.0f, 0.0f, 0.0f, 0.0f};
        e.lightmapIndex = 0;
        if (!level.IsEntityEffectivelyEnabled(e) || e.type != scene::EntityType::StaticMesh) continue;
        if (e.colliderOnly) continue;

        const int effLod = GetEffectiveLodLevel(level, e);
        const bool castsShadow = (effLod <= 0);
        const glm::mat4 world = level.ComputeEntityWorldMatrix(e);
        const glm::mat4 normalMat = ComputeNormalMatrix(world);

        if (e.modelPath.empty()) {
            glm::vec3 bMin{ std::numeric_limits<float>::max()};
            glm::vec3 bMax{-std::numeric_limits<float>::max()};
            for (int cx = -1; cx <= 1; cx += 2)
                for (int cy = -1; cy <= 1; cy += 2)
                    for (int cz = -1; cz <= 1; cz += 2) {
                        const glm::vec3 p = glm::vec3(world * glm::vec4(0.5f * cx, 0.5f * cy, 0.5f * cz, 1.0f));
                        bMin = glm::min(bMin, p);
                        bMax = glm::max(bMax, p);
                    }
            sceneMin = glm::min(sceneMin, bMin);
            sceneMax = glm::max(sceneMax, bMax);
            const glm::vec3 ext = glm::max(bMax - bMin, glm::vec3{0.25f});
            const float surfArea = 2.0f * (ext.x * ext.y + ext.y * ext.z + ext.z * ext.x);
            items.push_back({ei, world, normalMat, &unitBoxMesh, std::sqrt(std::max(surfArea, 0.25f)), 32, 0, 0, 0, glm::vec4{0.0f}, castsShadow, true, bMin, bMax});
        } else if (settings.bakeCustomMeshes && models) {
            Model* mdl = models->GetOrLoadMutable(e.modelPath, e.modelTexturePath);
            if (!mdl) continue;
            auto& subs = mdl->GetMutableSubMeshes();
            const int subIdx = (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size()))
                ? e.modelSubMeshIndex
                : (subs.size() == 1 ? 0 : -1);
            if (subIdx >= 0) {
                GpuSubMesh& sub = subs[subIdx];
                if (!sub.isSkinned && !e.IsMaterialSlotDeleted(sub.materialSlotIndex)) {
                    const bool overlap = HasOverlappingOrOutOfBoundsUV2(sub);
                    if (overlap) ++result.overlappedUvCount;

                    const float padFrac = std::clamp(static_cast<float>(padPx) / 128.0f, 0.004f, 0.04f);
                    const bool samePad = (std::abs(sub.uv2PadFrac - padFrac) < 1e-5f);
                    bool needUnwrap = false;
                    if (settings.overlapPolicy == OverlapUVPolicy::AlwaysRegenerateUV2) {
                        needUnwrap = !sub.uv2AutoGenerated || !samePad;
                    } else if (settings.overlapPolicy == OverlapUVPolicy::AutoFixOverlaps) {
                        needUnwrap = (settings.autoGenerateUV2 && !sub.hasUv2) || overlap || (sub.uv2AutoGenerated && !samePad);
                    } else {
                        needUnwrap = (settings.autoGenerateUV2 && !sub.hasUv2);
                    }
                    if (needUnwrap) {
                        if (AutoGenerateLightmapUV2(sub, padFrac, settings.useXatlas)) {
                            ++result.autoUnwrappedCount;
                        }
                    }

                    glm::vec3 bMin{ std::numeric_limits<float>::max()};
                    glm::vec3 bMax{-std::numeric_limits<float>::max()};
                    const glm::vec3 mn = sub.aabbMin, mx = sub.aabbMax;
                    for (int cx = 0; cx <= 1; ++cx)
                        for (int cy = 0; cy <= 1; ++cy)
                            for (int cz = 0; cz <= 1; ++cz) {
                                const glm::vec3 p = glm::vec3(world * glm::vec4(cx ? mx.x : mn.x, cy ? mx.y : mn.y, cz ? mx.z : mn.z, 1.0f));
                                bMin = glm::min(bMin, p);
                                bMax = glm::max(bMax, p);
                            }
                    sceneMin = glm::min(sceneMin, bMin);
                    sceneMax = glm::max(sceneMax, bMax);
                    const glm::vec3 ext = glm::max(bMax - bMin, glm::vec3{0.25f});
                    const float surfArea = 2.0f * (ext.x * ext.y + ext.y * ext.z + ext.z * ext.x);
                    const GpuMaterial* subMat = nullptr;
                    if (materials) {
                        if (sub.materialSlotIndex >= 0 && sub.materialSlotIndex < static_cast<int>(e.materialSlotOverrides.size()) &&
                            !e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)].empty()) {
                            subMat = materials->GetOrLoad(e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)]);
                        } else if (!e.materialPath.empty()) {
                            subMat = materials->GetOrLoad(e.materialPath);
                        }
                    }
                    const bool isBlend = (subMat && subMat->asset.alphaMode == AlphaMode::Blend);
                    const bool isCutout = (subMat && (subMat->asset.alphaMode == AlphaMode::Cutout ||
                                                      subMat->asset.shadingModel == ShadingModel::Foliage));
                    const Texture* alphaTex = isCutout ? ((subMat && subMat->hasAlbedo) ? &subMat->albedoTex : &mdl->GetSubMeshTexture(sub)) : nullptr;
                    const float alphaCutoff = isCutout ? std::max(subMat->asset.alphaCutoff, 0.01f) : 0.0f;
                    const glm::vec2 uvTiling = subMat ? subMat->asset.uvTiling : glm::vec2{1.0f, 1.0f};
                    items.push_back({ei, world, normalMat, &sub.mesh, std::sqrt(std::max(surfArea, 0.25f)), 32, 0, 0, 0, glm::vec4{0.0f}, castsShadow && !isBlend, true, bMin, bMax, alphaTex, alphaCutoff, uvTiling});
                }
            } else if (!subs.empty()) {
                // Whole multi-submesh custom model (e.modelSubMeshIndex < 0): include all visible non-skinned submeshes as shadow/AO casters!
                auto addMultiSub = [&](const GpuSubMesh& sub, const glm::mat4& subWorld, bool subCastsShadow) {
                    if (sub.isSkinned || e.IsMaterialSlotDeleted(sub.materialSlotIndex)) return;
                    const GpuMaterial* subMat = nullptr;
                    if (materials) {
                        if (sub.materialSlotIndex >= 0 && sub.materialSlotIndex < static_cast<int>(e.materialSlotOverrides.size()) &&
                            !e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)].empty()) {
                            subMat = materials->GetOrLoad(e.materialSlotOverrides[static_cast<size_t>(sub.materialSlotIndex)]);
                        } else if (!e.materialPath.empty()) {
                            subMat = materials->GetOrLoad(e.materialPath);
                        }
                    }
                    const bool isBlend = (subMat && subMat->asset.alphaMode == AlphaMode::Blend);
                    if (isBlend) return;
                    const bool isCutout = (subMat && (subMat->asset.alphaMode == AlphaMode::Cutout ||
                                                      subMat->asset.shadingModel == ShadingModel::Foliage));
                    const Texture* alphaTex = isCutout ? ((subMat && subMat->hasAlbedo) ? &subMat->albedoTex : &mdl->GetSubMeshTexture(sub)) : nullptr;
                    const float alphaCutoff = isCutout ? std::max(subMat->asset.alphaCutoff, 0.01f) : 0.0f;
                    const glm::vec2 uvTiling = subMat ? subMat->asset.uvTiling : glm::vec2{1.0f, 1.0f};
                    glm::vec3 bMin{ std::numeric_limits<float>::max()};
                    glm::vec3 bMax{-std::numeric_limits<float>::max()};
                    const glm::vec3 mn = sub.aabbMin, mx = sub.aabbMax;
                    for (int cx = 0; cx <= 1; ++cx)
                        for (int cy = 0; cy <= 1; ++cy)
                            for (int cz = 0; cz <= 1; ++cz) {
                                const glm::vec3 p = glm::vec3(subWorld * glm::vec4(cx ? mx.x : mn.x, cy ? mx.y : mn.y, cz ? mx.z : mn.z, 1.0f));
                                bMin = glm::min(bMin, p);
                                bMax = glm::max(bMax, p);
                            }
                    sceneMin = glm::min(sceneMin, bMin);
                    sceneMax = glm::max(sceneMax, bMax);
                    items.push_back({ei, subWorld, ComputeNormalMatrix(subWorld), &sub.mesh, 1.0f, 12, -1, 0, 0, glm::vec4{0.0f}, subCastsShadow, false, bMin, bMax, alphaTex, alphaCutoff, uvTiling});
                };
                const auto& nodes = mdl->GetNodes();
                if (nodes.empty()) {
                    for (const GpuSubMesh& sub : subs) {
                        addMultiSub(sub, world, castsShadow);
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
                        if (!effVis || nd.isColliderNode || nd.subMeshIndices.empty()) continue;
                        const bool ndCastsShadow = castsShadow && (nd.lodLevel <= 0);
                        for (int si : nd.subMeshIndices) {
                            if (si >= 0 && si < static_cast<int>(subs.size())) {
                                addMultiSub(subs[static_cast<size_t>(si)], nodeWorld[ni], ndCastsShadow);
                            }
                        }
                    }
                }
            }
        }
    }

    result.bakedMeshCount = static_cast<int>(items.size());
    if (items.empty()) {
        return BakeCPU(level, lightDir, lightColor, settings, models);
    }

    // 2. Compute per-mesh tile sizes from texelsPerMeter & shelf-pack into 1..N lightmap pages
    const float tpm = std::clamp(settings.texelsPerMeter, 0.5f, 32.0f);
    const int maxTile = std::max(16, maxPageSize - 2 * padPx);
    for (auto& item : items) {
        item.tilePx = std::clamp(static_cast<int>(std::ceil(item.surfaceSqrt * tpm)), 12, maxTile);
    }

    // Sort largest tiles first for tight shelf packing
    std::sort(items.begin(), items.end(), [](const BakeItem& a, const BakeItem& b) {
        return a.tilePx > b.tilePx;
    });

    auto tryPack = [&](float scaleFactor, bool allowSplit, std::vector<int>& outPageUsedMax) -> bool {
        outPageUsedMax.clear();
        int curPage = 0;
        int curX = padPx;
        int curY = padPx;
        int rowH = 0;
        int pageMaxDim = 0;

        for (auto& item : items) {
            if (!item.receivesLightmap) {
                item.pageIndex = -1;
                continue;
            }
            const int sz = std::clamp(static_cast<int>(std::ceil(item.tilePx * scaleFactor)), 8, maxTile);
            if (curX + sz + padPx > maxPageSize) {
                curX = padPx;
                curY += rowH + padPx;
                rowH = 0;
            }
            if (curY + sz + padPx > maxPageSize) {
                if (!allowSplit || curPage + 1 >= kMaxLightmapPages) {
                    return false;
                }
                outPageUsedMax.push_back(std::max(pageMaxDim, curY + rowH + padPx));
                ++curPage;
                curX = padPx;
                curY = padPx;
                rowH = 0;
                pageMaxDim = 0;
            }
            item.pageIndex = curPage;
            item.packX = curX;
            item.packY = curY;
            curX += sz + padPx;
            rowH = std::max(rowH, sz);
            pageMaxDim = std::max({pageMaxDim, curX, curY + rowH + padPx});
        }
        outPageUsedMax.push_back(std::max(pageMaxDim, curY + rowH + padPx));
        return true;
    };

    std::vector<int> pageUsedMax;
    float finalScale = 1.0f;
    if (!tryPack(1.0f, settings.allowSplitLightmaps, pageUsedMax)) {
        // Fit into 1 page (or kMaxLightmapPages) by binary-searching scaleFactor
        float lo = 0.05f, hi = 1.0f;
        for (int iter = 0; iter < 12; ++iter) {
            const float mid = 0.5f * (lo + hi);
            std::vector<int> testUsed;
            if (tryPack(mid, settings.allowSplitLightmaps, testUsed)) {
                lo = mid;
                pageUsedMax = std::move(testUsed);
            } else {
                hi = mid;
            }
        }
        finalScale = lo;
        tryPack(finalScale, settings.allowSplitLightmaps, pageUsedMax);
    }

    const int numPages = std::max(1, static_cast<int>(pageUsedMax.size()));
    std::vector<int> pageRes(static_cast<size_t>(numPages), maxPageSize);
    for (int p = 0; p < numPages; ++p) {
        // If only 1 page (or last page), fit tightly to smallest power-of-2 <= maxPageSize
        pageRes[static_cast<size_t>(p)] = NextPowerOfTwo(pageUsedMax[static_cast<size_t>(p)], 128, maxPageSize);
    }

    for (auto& item : items) {
        if (!item.receivesLightmap || item.pageIndex < 0) continue;
        const int sz = std::clamp(static_cast<int>(std::ceil(item.tilePx * finalScale)), 8, maxTile);
        const float invRes = 1.0f / static_cast<float>(pageRes[static_cast<size_t>(item.pageIndex)]);
        item.atlasST = {
            static_cast<float>(sz) * invRes,
            static_cast<float>(sz) * invRes,
            static_cast<float>(item.packX) * invRes,
            static_cast<float>(item.packY) * invRes
        };
        level.entities[item.entityIndex].lightmapScaleOffset = item.atlasST;
        level.entities[item.entityIndex].lightmapIndex = item.pageIndex;
    }

    // Save GL viewport
    GLint prevViewport[4] = {0, 0, 1280, 720};
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    // 3. GPU Pass 1: Directional Sun Shadow Map (up to 4096x4096 depth FBO)
    const int shadowRes = std::min(4096, static_cast<int>(hwMaxTex));
    GLuint shadowFbo = 0, shadowTex = 0;
    glGenFramebuffers(1, &shadowFbo);
    glGenTextures(1, &shadowTex);
    glBindTexture(GL_TEXTURE_2D, shadowTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, shadowRes, shadowRes, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTex, 0);
#if !defined(FPS_USE_GLES3)
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
#endif

    const glm::vec3 center = (sceneMin + sceneMax) * 0.5f;
    const float radius = std::max(glm::length(sceneMax - sceneMin) * 0.55f, 10.0f);
    const glm::vec3 lDir = glm::normalize(lightDir);
    const glm::vec3 up = (std::abs(lDir.y) > 0.95f) ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
    const glm::mat4 lightView = glm::lookAt(center - lDir * (radius * 1.5f), center, up);
    const glm::mat4 lightProj = glm::ortho(-radius, radius, -radius, radius, 0.5f, radius * 3.0f);
    const glm::mat4 lightSpaceMat = lightProj * lightView;
    const float shadowTexelWorld = (2.0f * radius) / static_cast<float>(std::max(shadowRes, 1));

    glViewport(0, 0, shadowRes, shadowRes);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, 4.0f);
    glClear(GL_DEPTH_BUFFER_BIT);

    shadowSh.Bind();
    const int32_t uShLightMat = shadowSh.GetUniformLocation("uLightSpaceMat");
    const int32_t uShModel = shadowSh.GetUniformLocation("uModel");
    const int32_t uShCutLightMat = hasCutoutShadowSh ? shadowCutSh.GetUniformLocation("uLightSpaceMat") : -1;
    const int32_t uShCutModel = hasCutoutShadowSh ? shadowCutSh.GetUniformLocation("uModel") : -1;
    const int32_t uShCutAlbedo = hasCutoutShadowSh ? shadowCutSh.GetUniformLocation("uAlbedo") : -1;
    const int32_t uShCutTiling = hasCutoutShadowSh ? shadowCutSh.GetUniformLocation("uUvTiling") : -1;
    const int32_t uShCutCutoff = hasCutoutShadowSh ? shadowCutSh.GetUniformLocation("uAlphaCutoff") : -1;
    auto drawDepthCasters = [&](const glm::mat4& vp) {
        int activeMode = -1;
        uint32_t lastTexId = 0xFFFFFFFFu;
        for (const auto& item : items) {
            if (!item.castsShadow) continue;
            const bool cutout = hasCutoutShadowSh && item.alphaTex != nullptr && item.alphaCutoff > 0.0f;
            if (cutout) {
                if (activeMode != 1) {
                    shadowCutSh.Bind();
                    shadowCutSh.SetMat4(uShCutLightMat, vp);
                    shadowCutSh.SetInt(uShCutAlbedo, 0);
                    activeMode = 1;
                }
                if (item.alphaTex->GetId() != lastTexId) {
                    item.alphaTex->Bind(0);
                    lastTexId = item.alphaTex->GetId();
                }
                shadowCutSh.SetVec4(uShCutTiling, {item.uvTiling.x, item.uvTiling.y, 0.0f, 0.0f});
                shadowCutSh.SetFloat(uShCutCutoff, item.alphaCutoff);
                shadowCutSh.SetMat4(uShCutModel, item.world);
            } else {
                if (activeMode != 0) {
                    shadowSh.Bind();
                    shadowSh.SetMat4(uShLightMat, vp);
                    activeMode = 0;
                }
                shadowSh.SetMat4(uShModel, item.world);
            }
            item.mesh->Draw();
        }
    };
    drawDepthCasters(lightSpaceMat);
    glDisable(GL_POLYGON_OFFSET_FILL);

    // Prepare baked-only local lights
    const auto bakedLights = CollectBakedLights(level);
    const int blCount = std::min(static_cast<int>(bakedLights.size()), kMaxBakedLightsGpu);
    result.bakedLightCount = blCount;
    glm::vec4 blPosRange[kMaxBakedLightsGpu]{};
    glm::vec4 blColorInner[kMaxBakedLightsGpu]{};
    glm::vec4 blDirOuter[kMaxBakedLightsGpu]{};
    for (int i = 0; i < blCount; ++i) {
        const auto& bl = bakedLights[static_cast<size_t>(i)];
        blPosRange[i] = {bl.pos.x, bl.pos.y, bl.pos.z, bl.range};
        blColorInner[i] = {bl.colorInt.r, bl.colorInt.g, bl.colorInt.b, bl.isSpot ? bl.cosInner : -2.0f};
        blDirOuter[i] = {bl.dir.x, bl.dir.y, bl.dir.z, bl.isSpot ? bl.cosOuter : -2.0f};
    }

    // Optional GPU AO hemisphere depth FBO (reused across all pages)
    GLuint aoDepthFbo = 0, aoDepthTex = 0;
    const int aoDepthRes = std::min(1024, static_cast<int>(hwMaxTex));
    const int aoSampleCount = settings.bakeAo ? std::clamp(settings.aoSamples, 4, 24) : 0;
    if (aoSampleCount > 0) {
        glGenFramebuffers(1, &aoDepthFbo);
        glGenTextures(1, &aoDepthTex);
        glBindTexture(GL_TEXTURE_2D, aoDepthTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, aoDepthRes, aoDepthRes, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, aoDepthFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, aoDepthTex, 0);
#if !defined(FPS_USE_GLES3)
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
#endif
    }

    // Reusable GPU linear-distance shadow FBOs for baked Point (cubemap) & Spot (2D) lights
    GLuint localShadowFbo = 0, localShadowDepthRbo = 0;
    GLuint pointShadowCube = 0, spotShadowTex = 0;
    constexpr int kPointShadowRes = 256;
    constexpr int kSpotShadowRes = 512;
    const bool bakeLocalShadows = hasLocalShadowShaders && blCount > 0;
    if (bakeLocalShadows) {
        glGenFramebuffers(1, &localShadowFbo);
        glGenRenderbuffers(1, &localShadowDepthRbo);
        glGenTextures(1, &pointShadowCube);
        glBindTexture(GL_TEXTURE_CUBE_MAP, pointShadowCube);
        for (int face = 0; face < 6; ++face) {
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA16F,
                         kPointShadowRes, kPointShadowRes, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        }
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

        glGenTextures(1, &spotShadowTex);
        glBindTexture(GL_TEXTURE_2D, spotShadowTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, kSpotShadowRes, kSpotShadowRes, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindRenderbuffer(GL_RENDERBUFFER, localShadowDepthRbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kSpotShadowRes, kSpotShadowRes);
        glBindFramebuffer(GL_FRAMEBUFFER, localShadowFbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, localShadowDepthRbo);
    }

    auto sphereIntersectsItem = [](const glm::vec3& c, float r, const BakeItem& item) -> bool {
        const glm::vec3 closest = glm::clamp(c, item.worldMin, item.worldMax);
        const glm::vec3 d = c - closest;
        return glm::dot(d, d) <= (r * r);
    };

    const int32_t uLShLightMat = bakeLocalShadows ? localShadowSh.GetUniformLocation("uLightSpaceMat") : -1;
    const int32_t uLShModel = bakeLocalShadows ? localShadowSh.GetUniformLocation("uModel") : -1;
    const int32_t uLShPos = bakeLocalShadows ? localShadowSh.GetUniformLocation("uLightPos") : -1;
    const int32_t uLShRange = bakeLocalShadows ? localShadowSh.GetUniformLocation("uLightRange") : -1;
    const int32_t uLShCutLightMat = hasLocalCutoutShadowSh ? localShadowCutSh.GetUniformLocation("uLightSpaceMat") : -1;
    const int32_t uLShCutModel = hasLocalCutoutShadowSh ? localShadowCutSh.GetUniformLocation("uModel") : -1;
    const int32_t uLShCutPos = hasLocalCutoutShadowSh ? localShadowCutSh.GetUniformLocation("uLightPos") : -1;
    const int32_t uLShCutRange = hasLocalCutoutShadowSh ? localShadowCutSh.GetUniformLocation("uLightRange") : -1;
    const int32_t uLShCutAlbedo = hasLocalCutoutShadowSh ? localShadowCutSh.GetUniformLocation("uAlbedo") : -1;
    const int32_t uLShCutTiling = hasLocalCutoutShadowSh ? localShadowCutSh.GetUniformLocation("uUvTiling") : -1;
    const int32_t uLShCutCutoff = hasLocalCutoutShadowSh ? localShadowCutSh.GetUniformLocation("uAlphaCutoff") : -1;
    auto drawLocalDepthCasters = [&](const glm::mat4& vp, const glm::vec3& lPos, float lRange) {
        int activeMode = -1;
        uint32_t lastTexId = 0xFFFFFFFFu;
        for (const auto& item : items) {
            if (!item.castsShadow || !sphereIntersectsItem(lPos, lRange, item)) continue;
            const bool cutout = hasLocalCutoutShadowSh && item.alphaTex != nullptr && item.alphaCutoff > 0.0f;
            if (cutout) {
                if (activeMode != 1) {
                    localShadowCutSh.Bind();
                    localShadowCutSh.SetVec3(uLShCutPos, lPos);
                    localShadowCutSh.SetFloat(uLShCutRange, lRange);
                    localShadowCutSh.SetMat4(uLShCutLightMat, vp);
                    localShadowCutSh.SetInt(uLShCutAlbedo, 0);
                    activeMode = 1;
                }
                if (item.alphaTex->GetId() != lastTexId) {
                    item.alphaTex->Bind(0);
                    lastTexId = item.alphaTex->GetId();
                }
                localShadowCutSh.SetVec4(uLShCutTiling, {item.uvTiling.x, item.uvTiling.y, 0.0f, 0.0f});
                localShadowCutSh.SetFloat(uLShCutCutoff, item.alphaCutoff);
                localShadowCutSh.SetMat4(uLShCutModel, item.world);
            } else {
                if (activeMode != 0) {
                    localShadowSh.Bind();
                    localShadowSh.SetVec3(uLShPos, lPos);
                    localShadowSh.SetFloat(uLShRange, lRange);
                    localShadowSh.SetMat4(uLShLightMat, vp);
                    activeMode = 0;
                }
                localShadowSh.SetMat4(uLShModel, item.world);
            }
            item.mesh->Draw();
        }
    };

    const int32_t uLLModel = bakeLocalShadows ? localLightSh.GetUniformLocation("uModel") : -1;
    const int32_t uLLNormalMat = bakeLocalShadows ? localLightSh.GetUniformLocation("uNormalMat") : -1;
    const int32_t uLLAtlas = bakeLocalShadows ? localLightSh.GetUniformLocation("uAtlasST") : -1;
    const int32_t uLLPos = bakeLocalShadows ? localLightSh.GetUniformLocation("uLightPos") : -1;
    const int32_t uLLColorInt = bakeLocalShadows ? localLightSh.GetUniformLocation("uLightColorInt") : -1;
    const int32_t uLLRange = bakeLocalShadows ? localLightSh.GetUniformLocation("uLightRange") : -1;
    const int32_t uLLIsSpot = bakeLocalShadows ? localLightSh.GetUniformLocation("uIsSpot") : -1;
    const int32_t uLLSpotDir = bakeLocalShadows ? localLightSh.GetUniformLocation("uSpotDir") : -1;
    const int32_t uLLCosInner = bakeLocalShadows ? localLightSh.GetUniformLocation("uCosInner") : -1;
    const int32_t uLLCosOuter = bakeLocalShadows ? localLightSh.GetUniformLocation("uCosOuter") : -1;
    const int32_t uLLSpotMat = bakeLocalShadows ? localLightSh.GetUniformLocation("uSpotSpaceMat") : -1;
    const int32_t uLLLodBias = bakeLocalShadows ? localLightSh.GetUniformLocation("uLodNormalBias") : -1;
    const int32_t uLLPointCube = bakeLocalShadows ? localLightSh.GetUniformLocation("uPointShadowCube") : -1;
    const int32_t uLLSpotMap = bakeLocalShadows ? localLightSh.GetUniformLocation("uSpotShadowMap") : -1;

    // 4. Bake each lightmap page (GPU AO pass + Shadowed Local Light pass + UV2 Lightmap pass + Seam Dilation + Blur)
    result.pages.resize(static_cast<size_t>(numPages));

    const int32_t uAoModel = aoSh.GetUniformLocation("uModel");
    const int32_t uAoNormalMat = aoSh.GetUniformLocation("uNormalMat");
    const int32_t uAoDirMat = aoSh.GetUniformLocation("uDirSpaceMat");
    const int32_t uAoAtlas = aoSh.GetUniformLocation("uAtlasST");
    const int32_t uAoLodBias = aoSh.GetUniformLocation("uLodNormalBias");
    const int32_t uAoSampleDir = aoSh.GetUniformLocation("uSampleDir");
    const int32_t uAoDepthSpan = aoSh.GetUniformLocation("uDepthSpan");
    const int32_t uAoRadiusLoc = aoSh.GetUniformLocation("uAoRadius");
    const int32_t uAoTexelWorldLoc = aoSh.GetUniformLocation("uAoTexelWorld");
    const int32_t uAoInvSamples = aoSh.GetUniformLocation("uInvSamples");
    const int32_t uAoDepthMap = aoSh.GetUniformLocation("uAoDepthMap");

    const int32_t uModelLoc = bakeSh.GetUniformLocation("uModel");
    const int32_t uNormalMatLoc = bakeSh.GetUniformLocation("uNormalMat");
    const int32_t uAtlasLoc = bakeSh.GetUniformLocation("uAtlasST");
    const int32_t uLodBiasLoc = bakeSh.GetUniformLocation("uLodNormalBias");

    for (int pageIdx = 0; pageIdx < numPages; ++pageIdx) {
        const int res = pageRes[static_cast<size_t>(pageIdx)];

        // 4a. GPU Hemisphere AO accumulation texture for this page
        GLuint aoAccumFbo = 0, aoAccumTex = 0;
        if (aoSampleCount > 0) {
            glGenFramebuffers(1, &aoAccumFbo);
            glGenTextures(1, &aoAccumTex);
            glBindTexture(GL_TEXTURE_2D, aoAccumTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, res, res, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, aoAccumFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, aoAccumTex, 0);
            glViewport(0, 0, res, res);
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);

            const float depthNear = 0.5f;
            const float depthFar = radius * 3.0f;
            const float depthSpan = depthFar - depthNear;
            const float aoTexelWorld = (2.0f * radius) / static_cast<float>(std::max(aoDepthRes, 1));
            const glm::mat4 aoProj = glm::ortho(-radius, radius, -radius, radius, depthNear, depthFar);

            for (int s = 0; s < aoSampleCount; ++s) {
                const glm::vec3 sampleDir = FibonacciSphere(s, aoSampleCount);
                const glm::vec3 aoUp = (std::abs(sampleDir.y) > 0.95f) ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
                const glm::mat4 dirSpaceMat = aoProj * glm::lookAt(center + sampleDir * (radius * 1.5f), center, aoUp);

                // Render depth map from sphere direction s (all scene items occlude!)
                glBindFramebuffer(GL_FRAMEBUFFER, aoDepthFbo);
                glViewport(0, 0, aoDepthRes, aoDepthRes);
                glEnable(GL_DEPTH_TEST);
                glEnable(GL_POLYGON_OFFSET_FILL);
                glPolygonOffset(2.5f, 4.0f);
                glDisable(GL_BLEND);
                glClear(GL_DEPTH_BUFFER_BIT);
                drawDepthCasters(dirSpaceMat);
                glDisable(GL_POLYGON_OFFSET_FILL);

                // Accumulate AO into this page's UV2 atlas
                glBindFramebuffer(GL_FRAMEBUFFER, aoAccumFbo);
                glViewport(0, 0, res, res);
                glDisable(GL_DEPTH_TEST);
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, aoDepthTex);

                aoSh.Bind();
                aoSh.SetMat4(uAoDirMat, dirSpaceMat);
                aoSh.SetVec3(uAoSampleDir, sampleDir);
                aoSh.SetFloat(uAoDepthSpan, depthSpan);
                aoSh.SetFloat(uAoRadiusLoc, std::max(settings.aoRadius, 0.25f));
                aoSh.SetFloat(uAoTexelWorldLoc, aoTexelWorld);
                aoSh.SetFloat(uAoInvSamples, 1.0f / static_cast<float>(aoSampleCount));
                aoSh.SetInt(uAoDepthMap, 0);

                const float aoLodProxyBias = std::min(0.18f, std::max(0.06f, aoTexelWorld * 0.6f));
                for (const auto& item : items) {
                    if (item.pageIndex != pageIdx) continue;
                    aoSh.SetMat4(uAoModel, item.world);
                    aoSh.SetMat4(uAoNormalMat, item.normalMat);
                    aoSh.SetVec4(uAoAtlas, item.atlasST);
                    aoSh.SetFloat(uAoLodBias, item.castsShadow ? 0.0f : aoLodProxyBias);
                    item.mesh->Draw();
                }
            }
            glDisable(GL_BLEND);
        }

        // 4b. GPU Shadowed Baked Point & Spot Light Accumulation (one shadow map per light, culled to light range)
        GLuint localAccumFbo = 0, localAccumTex = 0;
        if (bakeLocalShadows) {
            glGenFramebuffers(1, &localAccumFbo);
            glGenTextures(1, &localAccumTex);
            glBindTexture(GL_TEXTURE_2D, localAccumTex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, res, res, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, localAccumFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, localAccumTex, 0);
            glViewport(0, 0, res, res);
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT);

            static const glm::vec3 kCubeDirs[6] = {
                { 1,  0,  0}, {-1,  0,  0}, { 0,  1,  0},
                { 0, -1,  0}, { 0,  0,  1}, { 0,  0, -1}
            };
            static const glm::vec3 kCubeUps[6] = {
                {0, -1,  0}, {0, -1,  0}, {0,  0,  1},
                {0,  0, -1}, {0, -1,  0}, {0, -1,  0}
            };
            const glm::mat4 pointProj = glm::perspective(glm::radians(90.0f), 1.0f, 0.12f, 1.0f); // far set per light

            for (int li = 0; li < blCount; ++li) {
                const BakedLocalLight& bl = bakedLights[static_cast<size_t>(li)];
                const float lightRange = std::max(bl.range, 0.5f);

                // Quick reject if no item on this page overlaps the light's sphere
                bool anyReceiver = false;
                for (const auto& item : items) {
                    if (item.pageIndex == pageIdx && sphereIntersectsItem(bl.pos, lightRange, item)) {
                        anyReceiver = true;
                        break;
                    }
                }
                if (!anyReceiver) continue;

                glm::mat4 spotSpaceMat(1.0f);
                localShadowSh.Bind();
                localShadowSh.SetVec3(uLShPos, bl.pos);
                localShadowSh.SetFloat(uLShRange, lightRange);
                glBindFramebuffer(GL_FRAMEBUFFER, localShadowFbo);
                glEnable(GL_DEPTH_TEST);
                glDisable(GL_CULL_FACE);
                glEnable(GL_POLYGON_OFFSET_FILL);
                glPolygonOffset(1.5f, 3.0f);
                glDisable(GL_BLEND);

                if (bl.isSpot) {
                    const float outerDeg = glm::degrees(std::acos(std::clamp(bl.cosOuter, -1.0f, 1.0f)));
                    const float fovDeg = std::clamp(outerDeg * 2.0f + 4.0f, 10.0f, 170.0f);
                    const glm::mat4 sProj = glm::perspective(glm::radians(fovDeg), 1.0f, 0.15f, lightRange);
                    const glm::vec3 sUp = (std::abs(bl.dir.y) > 0.95f) ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
                    spotSpaceMat = sProj * glm::lookAt(bl.pos, bl.pos + bl.dir, sUp);

                    glBindRenderbuffer(GL_RENDERBUFFER, localShadowDepthRbo);
                    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kSpotShadowRes, kSpotShadowRes);
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, spotShadowTex, 0);
                    glViewport(0, 0, kSpotShadowRes, kSpotShadowRes);
                    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
                    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                    drawLocalDepthCasters(spotSpaceMat, bl.pos, lightRange);
                } else {
                    const glm::mat4 pProj = glm::perspective(glm::radians(90.0f), 1.0f, 0.12f, lightRange);
                    (void)pointProj;
                    glBindRenderbuffer(GL_RENDERBUFFER, localShadowDepthRbo);
                    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kPointShadowRes, kPointShadowRes);
                    glViewport(0, 0, kPointShadowRes, kPointShadowRes);
                    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
                    for (int face = 0; face < 6; ++face) {
                        const glm::mat4 faceMat = pProj * glm::lookAt(bl.pos, bl.pos + kCubeDirs[face], kCubeUps[face]);
                        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                               GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, pointShadowCube, 0);
                        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                        drawLocalDepthCasters(faceMat, bl.pos, lightRange);
                    }
                }

                // Accumulate shadowed light contribution in UV2 space for this page
                glDisable(GL_POLYGON_OFFSET_FILL);
                glBindFramebuffer(GL_FRAMEBUFFER, localAccumFbo);
                glViewport(0, 0, res, res);
                glDisable(GL_DEPTH_TEST);
                glEnable(GL_BLEND);
                glBlendFunc(GL_ONE, GL_ONE);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_CUBE_MAP, pointShadowCube);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, spotShadowTex);

                localLightSh.Bind();
                localLightSh.SetVec3(uLLPos, bl.pos);
                localLightSh.SetVec3(uLLColorInt, bl.colorInt);
                localLightSh.SetFloat(uLLRange, lightRange);
                localLightSh.SetFloat(uLLIsSpot, bl.isSpot ? 1.0f : 0.0f);
                localLightSh.SetVec3(uLLSpotDir, bl.dir);
                localLightSh.SetFloat(uLLCosInner, bl.cosInner);
                localLightSh.SetFloat(uLLCosOuter, bl.cosOuter);
                localLightSh.SetMat4(uLLSpotMat, spotSpaceMat);
                localLightSh.SetInt(uLLPointCube, 0);
                localLightSh.SetInt(uLLSpotMap, 1);

                for (const auto& item : items) {
                    if (item.pageIndex != pageIdx || !sphereIntersectsItem(bl.pos, lightRange, item)) continue;
                    localLightSh.SetMat4(uLLModel, item.world);
                    localLightSh.SetMat4(uLLNormalMat, item.normalMat);
                    localLightSh.SetVec4(uLLAtlas, item.atlasST);
                    localLightSh.SetFloat(uLLLodBias, item.castsShadow ? 0.0f : 0.08f);
                    item.mesh->Draw();
                }
            }
            glDisable(GL_BLEND);
        }

        // 4b. UV2-Space Lightmap Rasterization FBO for this page
        GLuint bakeFbo = 0, bakeTex = 0;
        glGenFramebuffers(1, &bakeFbo);
        glGenTextures(1, &bakeTex);
        glBindTexture(GL_TEXTURE_2D, bakeTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, res, res, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, bakeFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, bakeTex, 0);

        glViewport(0, 0, res, res);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, shadowTex);
        if (aoAccumTex != 0) {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, aoAccumTex);
        }
        if (localAccumTex != 0) {
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, localAccumTex);
        }

        bakeSh.Bind();
        bakeSh.SetMat4(bakeSh.GetUniformLocation("uLightSpaceMat"), lightSpaceMat);
        bakeSh.SetVec3(bakeSh.GetUniformLocation("uSunDir"), lDir);
        bakeSh.SetVec3(bakeSh.GetUniformLocation("uSunColor"), lightColor);
        bakeSh.SetFloat(bakeSh.GetUniformLocation("uDirectStrength"), settings.directStrength);
        bakeSh.SetFloat(bakeSh.GetUniformLocation("uAmbientStrength"), settings.ambientStrength);
        bakeSh.SetFloat(bakeSh.GetUniformLocation("uShadowTexelWorld"), shadowTexelWorld);
        bakeSh.SetFloat(bakeSh.GetUniformLocation("uUseAo"), (aoAccumTex != 0) ? 1.0f : 0.0f);
        bakeSh.SetFloat(bakeSh.GetUniformLocation("uAoStrength"), settings.aoStrength);
        bakeSh.SetFloat(bakeSh.GetUniformLocation("uUseLocalLightMap"), (localAccumTex != 0) ? 1.0f : 0.0f);
        bakeSh.SetInt(bakeSh.GetUniformLocation("uShadowMap"), 0);
        bakeSh.SetInt(bakeSh.GetUniformLocation("uAoMap"), 1);
        bakeSh.SetInt(bakeSh.GetUniformLocation("uLocalLightMap"), 2);
        bakeSh.SetInt(bakeSh.GetUniformLocation("uBakedLightCount"), blCount);
        if (blCount > 0) {
            const int32_t uP = bakeSh.GetUniformLocation("uBLPosRange[0]");
            const int32_t uC = bakeSh.GetUniformLocation("uBLColorInner[0]");
            const int32_t uD = bakeSh.GetUniformLocation("uBLDirOuter[0]");
            if (uP >= 0) glUniform4fv(uP, blCount, glm::value_ptr(blPosRange[0]));
            if (uC >= 0) glUniform4fv(uC, blCount, glm::value_ptr(blColorInner[0]));
            if (uD >= 0) glUniform4fv(uD, blCount, glm::value_ptr(blDirOuter[0]));
        }

        const float sunLodProxyBias = std::min(0.15f, std::max(0.05f, shadowTexelWorld * 0.9f));
        for (const auto& item : items) {
            if (item.pageIndex != pageIdx) continue;
            bakeSh.SetMat4(uModelLoc, item.world);
            bakeSh.SetMat4(uNormalMatLoc, item.normalMat);
            bakeSh.SetVec4(uAtlasLoc, item.atlasST);
            bakeSh.SetFloat(uLodBiasLoc, item.castsShadow ? 0.0f : sunLodProxyBias);
            item.mesh->Draw();
        }

        auto& pg = result.pages[static_cast<size_t>(pageIdx)];
        pg.width = res;
        pg.height = res;
        pg.rgbaPixels.resize(static_cast<size_t>(res) * static_cast<size_t>(res) * 4u, 0);
        glReadPixels(0, 0, res, res, GL_RGBA, GL_UNSIGNED_BYTE, pg.rgbaPixels.data());

        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteTextures(1, &bakeTex);
        glDeleteFramebuffers(1, &bakeFbo);
        if (aoAccumTex != 0) glDeleteTextures(1, &aoAccumTex);
        if (aoAccumFbo != 0) glDeleteFramebuffers(1, &aoAccumFbo);
        if (localAccumTex != 0) glDeleteTextures(1, &localAccumTex);
        if (localAccumFbo != 0) glDeleteFramebuffers(1, &localAccumFbo);

        const int safeDilation = std::min(settings.dilationPx, std::max(padPx, 1));
        PostProcessLightmapPixels(pg.rgbaPixels, res, safeDilation, settings.ambientStrength, settings.blurPass);
    }

    // Cleanup shared depth FBOs and restore GL state
    if (localShadowDepthRbo != 0) glDeleteRenderbuffers(1, &localShadowDepthRbo);
    if (pointShadowCube != 0) glDeleteTextures(1, &pointShadowCube);
    if (spotShadowTex != 0) glDeleteTextures(1, &spotShadowTex);
    if (localShadowFbo != 0) glDeleteFramebuffers(1, &localShadowFbo);
    if (aoDepthTex != 0) glDeleteTextures(1, &aoDepthTex);
    if (aoDepthFbo != 0) glDeleteFramebuffers(1, &aoDepthFbo);
    glDeleteTextures(1, &shadowTex);
    glDeleteFramebuffers(1, &shadowFbo);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);

    // Mirror page 0 into legacy fields
    result.width = result.pages[0].width;
    result.height = result.pages[0].height;
    result.rgbaPixels = result.pages[0].rgbaPixels;
    result.worldBoundsXZ = {0.0f, 0.0f, 0.0f, 0.0f};

    const auto tEnd = std::chrono::steady_clock::now();
    result.bakeTimeMs = std::chrono::duration<float, std::milli>(tEnd - tStart).count();
    FPS_LOG_INFO("GPU Lightmap baked (%d page(s), page0=%dx%d, %.1f tex/m, AO=%d samples, %d meshes, %d auto-UV2, %d overlaps fixed, %d baked lights, %.1f ms)",
                 numPages, result.width, result.height, tpm, aoSampleCount, result.bakedMeshCount,
                 result.autoUnwrappedCount, result.overlappedUvCount, result.bakedLightCount, result.bakeTimeMs);
    return result;
}

bool LightmapBaker::LoadExternalLightmapPage(scene::LevelData& level,
                                             int pageIndex,
                                             const std::string& resolvedImagePath) {
    if (pageIndex < 0 || resolvedImagePath.empty()) return false;
    int w = 0, h = 0, ch = 0;
    stbi_set_flip_vertically_on_load(0);
    std::vector<uint8_t> rgba;
    if (stbi_is_hdr(resolvedImagePath.c_str())) {
        float* hdr = stbi_loadf(resolvedImagePath.c_str(), &w, &h, &ch, 4);
        if (!hdr || w <= 0 || h <= 0) {
            if (hdr) stbi_image_free(hdr);
            return false;
        }
        const size_t pxCount = static_cast<size_t>(w) * static_cast<size_t>(h);
        rgba.resize(pxCount * 4u);
        for (size_t i = 0; i < pxCount; ++i) {
            for (int c = 0; c < 3; ++c) {
                const float v = std::max(hdr[i * 4u + c], 0.0f);
                const float tm = v / (1.0f + v * 0.35f);
                rgba[i * 4u + c] = static_cast<uint8_t>(std::clamp(tm, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
            rgba[i * 4u + 3] = 255;
        }
        stbi_image_free(hdr);
    } else {
        unsigned char* ldr = stbi_load(resolvedImagePath.c_str(), &w, &h, &ch, 4);
        if (!ldr || w <= 0 || h <= 0) {
            if (ldr) stbi_image_free(ldr);
            return false;
        }
        rgba.assign(ldr, ldr + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        stbi_image_free(ldr);
    }

    // Ensure square page size (pad or resize-nearest if non-square)
    const int size = std::max(w, h);
    std::vector<uint8_t> squareRgba;
    if (w == h) {
        squareRgba = std::move(rgba);
    } else {
        squareRgba.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u, 255);
        for (int y = 0; y < size; ++y) {
            const int sy = std::clamp((y * h) / size, 0, h - 1);
            for (int x = 0; x < size; ++x) {
                const int sx = std::clamp((x * w) / size, 0, w - 1);
                const size_t dstO = (static_cast<size_t>(y) * size + x) * 4u;
                const size_t srcO = (static_cast<size_t>(sy) * w + sx) * 4u;
                squareRgba[dstO + 0] = rgba[srcO + 0];
                squareRgba[dstO + 1] = rgba[srcO + 1];
                squareRgba[dstO + 2] = rgba[srcO + 2];
                squareRgba[dstO + 3] = 255;
            }
        }
    }

    if (level.bakedLightmapPages.size() <= static_cast<size_t>(pageIndex)) {
        level.bakedLightmapPages.resize(static_cast<size_t>(pageIndex) + 1);
    }
    level.bakedLightmapPages[static_cast<size_t>(pageIndex)].size = static_cast<uint32_t>(size);
    level.bakedLightmapPages[static_cast<size_t>(pageIndex)].rgbaPixels = std::move(squareRgba);

    if (pageIndex == 0) {
        level.bakedLightmapSize = static_cast<uint32_t>(size);
        level.bakedLightmapRGBA = level.bakedLightmapPages[0].rgbaPixels;
        level.lightmapBounds = {0.0f, 0.0f, 0.0f, 0.0f};
    }

    FPS_LOG_INFO("Loaded external lightmap page %d (%dx%d) from %s", pageIndex, size, size, resolvedImagePath.c_str());
    return true;
}

LightProbeBakeResult LightmapBaker::BakeLightProbes(scene::LevelData& level,
                                                    scene::ModelManager* models,
                                                    const LightProbeBakeSettings& settings) {
    const auto tStart = std::chrono::steady_clock::now();
    LightProbeBakeResult out{};

    struct ProbeTri {
        glm::vec3 v0, v1, v2;
        glm::vec3 normal;
        glm::vec2 uv2_0, uv2_1, uv2_2;
        glm::vec3 albedo;
        int lightmapIndex = -1;
    };
    struct ProbeMeshChunk {
        glm::vec3 bMin{1e9f};
        glm::vec3 bMax{-1e9f};
        size_t triStart = 0;
        size_t triCount = 0;
    };

    std::vector<ProbeTri> tris;
    std::vector<ProbeMeshChunk> chunks;
    glm::vec3 sceneMin{1e9f};
    glm::vec3 sceneMax{-1e9f};

    auto appendBoxMesh = [&](const glm::mat4& world, const glm::vec3& albedo, int lmIdx, const glm::vec4& lmST) {
        static constexpr glm::vec3 kP[8] = {
            {-0.5f,-0.5f,-0.5f}, { 0.5f,-0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f},
            {-0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}
        };
        static constexpr int kT[12][3] = {
            {0,2,1},{0,3,2}, {4,5,6},{4,6,7},
            {0,1,5},{0,5,4}, {2,3,7},{2,7,6},
            {0,4,7},{0,7,3}, {1,2,6},{1,6,5}
        };
        ProbeMeshChunk chunk{};
        chunk.triStart = tris.size();
        for (int i = 0; i < 12; ++i) {
            ProbeTri pt{};
            pt.v0 = glm::vec3(world * glm::vec4(kP[kT[i][0]], 1.0f));
            pt.v1 = glm::vec3(world * glm::vec4(kP[kT[i][1]], 1.0f));
            pt.v2 = glm::vec3(world * glm::vec4(kP[kT[i][2]], 1.0f));
            const glm::vec3 n = glm::cross(pt.v1 - pt.v0, pt.v2 - pt.v0);
            const float nl = glm::length(n);
            pt.normal = (nl > 1e-6f) ? (n / nl) : glm::vec3{0.0f, 1.0f, 0.0f};
            pt.uv2_0 = pt.uv2_1 = pt.uv2_2 = {0.5f, 0.5f};
            pt.albedo = albedo;
            pt.lightmapIndex = (lmST.x > 0.0f) ? lmIdx : -1;
            chunk.bMin = glm::min(chunk.bMin, glm::min(pt.v0, glm::min(pt.v1, pt.v2)));
            chunk.bMax = glm::max(chunk.bMax, glm::max(pt.v0, glm::max(pt.v1, pt.v2)));
            tris.push_back(pt);
        }
        chunk.triCount = tris.size() - chunk.triStart;
        if (chunk.triCount > 0) {
            sceneMin = glm::min(sceneMin, chunk.bMin);
            sceneMax = glm::max(sceneMax, chunk.bMax);
            chunks.push_back(chunk);
        }
    };

    auto appendSubMesh = [&](const GpuSubMesh& sub, const glm::mat4& world, const glm::vec3& tint, int lmIdx, const glm::vec4& lmST) {
        if (sub.isSkinned || sub.collisionPositions.empty() || sub.collisionIndices.size() < 3) return;
        ProbeMeshChunk chunk{};
        chunk.triStart = tris.size();
        const bool hasCpuUv2 = (sub.cpuVertices.size() == sub.collisionPositions.size()) && (lmST.x > 0.0f);
        const size_t posCount = sub.collisionPositions.size();
        const glm::vec3 col = tint * glm::vec3(sub.baseColor);
        // Subsample very dense meshes (> 4000 tris) slightly so probe raytracing stays fast
        const size_t triTotal = sub.collisionIndices.size() / 3;
        const size_t step = (triTotal > 4000) ? (triTotal / 2000) : 1;
        for (size_t t = 0; t < triTotal; t += step) {
            const uint32_t i0 = sub.collisionIndices[t * 3 + 0];
            const uint32_t i1 = sub.collisionIndices[t * 3 + 1];
            const uint32_t i2 = sub.collisionIndices[t * 3 + 2];
            if (i0 >= posCount || i1 >= posCount || i2 >= posCount) continue;
            ProbeTri pt{};
            pt.v0 = glm::vec3(world * glm::vec4(sub.collisionPositions[i0], 1.0f));
            pt.v1 = glm::vec3(world * glm::vec4(sub.collisionPositions[i1], 1.0f));
            pt.v2 = glm::vec3(world * glm::vec4(sub.collisionPositions[i2], 1.0f));
            const glm::vec3 n = glm::cross(pt.v1 - pt.v0, pt.v2 - pt.v0);
            const float nl = glm::length(n);
            if (nl < 1e-6f) continue;
            pt.normal = n / nl;
            if (hasCpuUv2) {
                pt.uv2_0 = sub.cpuVertices[i0].uv2 * glm::vec2(lmST.x, lmST.y) + glm::vec2(lmST.z, lmST.w);
                pt.uv2_1 = sub.cpuVertices[i1].uv2 * glm::vec2(lmST.x, lmST.y) + glm::vec2(lmST.z, lmST.w);
                pt.uv2_2 = sub.cpuVertices[i2].uv2 * glm::vec2(lmST.x, lmST.y) + glm::vec2(lmST.z, lmST.w);
                pt.lightmapIndex = lmIdx;
            }
            pt.albedo = col;
            chunk.bMin = glm::min(chunk.bMin, glm::min(pt.v0, glm::min(pt.v1, pt.v2)));
            chunk.bMax = glm::max(chunk.bMax, glm::max(pt.v0, glm::max(pt.v1, pt.v2)));
            tris.push_back(pt);
        }
        chunk.triCount = tris.size() - chunk.triStart;
        if (chunk.triCount > 0) {
            sceneMin = glm::min(sceneMin, chunk.bMin);
            sceneMax = glm::max(sceneMax, chunk.bMax);
            chunks.push_back(chunk);
        }
    };

    for (const auto& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e)) continue;
        if (e.type != scene::EntityType::StaticMesh || e.colliderOnly) continue;
        if (e.lodLevel > 0) continue; // Only LOD0/always-visible geometry

        const glm::mat4 world = level.ComputeEntityWorldMatrix(e);
        if (e.modelPath.empty()) {
            appendBoxMesh(world, glm::vec3(e.tint), e.lightmapIndex, e.lightmapScaleOffset);
        } else if (models) {
            const Model* mdl = models->GetOrLoad(e.modelPath, e.modelTexturePath);
            if (!mdl) continue;
            const auto& subs = mdl->GetSubMeshes();
            if (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size())) {
                if (!e.IsMaterialSlotDeleted(subs[e.modelSubMeshIndex].materialSlotIndex)) {
                    appendSubMesh(subs[e.modelSubMeshIndex], world, glm::vec3(e.tint), e.lightmapIndex, e.lightmapScaleOffset);
                }
            } else {
                const auto& nodes = mdl->GetNodes();
                if (nodes.empty()) {
                    for (const auto& sub : subs) {
                        if (!e.IsMaterialSlotDeleted(sub.materialSlotIndex)) {
                            appendSubMesh(sub, world, glm::vec3(e.tint), e.lightmapIndex, e.lightmapScaleOffset);
                        }
                    }
                } else {
                    std::vector<glm::mat4> nw(nodes.size(), glm::mat4(1.0f));
                    for (size_t ni = 0; ni < nodes.size(); ++ni) {
                        const auto& nd = nodes[ni];
                        const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni)) ? nw[nd.parentIndex] : world;
                        nw[ni] = pMat * nd.localMatrix;
                        if (nd.isColliderNode || nd.lodLevel > 0) continue;
                        for (int si : nd.subMeshIndices) {
                            if (si >= 0 && si < static_cast<int>(subs.size()) && !e.IsMaterialSlotDeleted(subs[si].materialSlotIndex)) {
                                appendSubMesh(subs[si], nw[ni], glm::vec3(e.tint), e.lightmapIndex, e.lightmapScaleOffset);
                            }
                        }
                    }
                }
            }
        }
    }

    if (chunks.empty()) {
        level.lightProbes = {};
        return out;
    }

    // Pad bounds slightly & clamp grid resolution so baking stays snappy on large levels
    const glm::vec3 pad{1.0f, 0.5f, 1.0f};
    const glm::vec3 bMin = sceneMin - pad;
    const glm::vec3 bMax = sceneMax + pad;
    const glm::vec3 span = glm::max(bMax - bMin, glm::vec3{1.0f});

    const float spXZ = std::max(settings.spacingXZ, 0.75f);
    const float spY = std::max(settings.spacingY, 0.75f);
    const int cx = std::clamp(static_cast<int>(std::ceil(span.x / spXZ)) + 1, 2, 28);
    const int cy = std::clamp(static_cast<int>(std::ceil(span.y / spY)) + 1, 2, 10);
    const int cz = std::clamp(static_cast<int>(std::ceil(span.z / spXZ)) + 1, 2, 28);

    // Collect scene point/spot lights for direct probe illumination
    struct SceneProbeLight {
        glm::vec3 pos;
        glm::vec3 dir;
        glm::vec3 color;
        float range;
        float cosInner;
        float cosOuter;
    };
    std::vector<SceneProbeLight> sceneLights;
    for (const auto& e : level.entities) {
        if (!level.IsEntityEffectivelyEnabled(e) || e.type != scene::EntityType::Light) continue;
        const glm::mat4 lw = level.ComputeEntityWorldMatrix(e);
        SceneProbeLight sl{};
        sl.pos = glm::vec3(lw[3]);
        const glm::vec3 fwd = -glm::vec3(lw[2]);
        sl.dir = (glm::length(fwd) > 1e-4f) ? glm::normalize(fwd) : glm::vec3{0.0f, -1.0f, 0.0f};
        sl.color = e.lightColor * e.lightIntensity;
        sl.range = std::max(e.lightRange, 0.5f);
        if (e.lightKind == scene::LightKind::Spot) {
            sl.cosInner = std::cos(glm::radians(std::clamp(e.lightSpotInnerDeg, 1.0f, 89.0f)));
            sl.cosOuter = std::cos(glm::radians(std::clamp(std::max(e.lightSpotOuterDeg, e.lightSpotInnerDeg + 1.0f), 2.0f, 89.5f)));
        } else {
            sl.cosInner = -2.0f;
            sl.cosOuter = -2.0f;
        }
        sceneLights.push_back(sl);
    }

    auto rayBox = [](const glm::vec3& orig, const glm::vec3& invDir, const glm::vec3& mn, const glm::vec3& mx, float maxT) -> bool {
        float tmin = 0.001f;
        float tmax = maxT;
        for (int a = 0; a < 3; ++a) {
            float t1 = (mn[a] - orig[a]) * invDir[a];
            float t2 = (mx[a] - orig[a]) * invDir[a];
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
        return true;
    };

    auto traceClosest = [&](const glm::vec3& orig, const glm::vec3& dir, float maxT,
                            float& outT, const ProbeTri*& outTri, float& outU, float& outV) -> bool {
        const glm::vec3 invDir{
            (std::abs(dir.x) > 1e-7f) ? (1.0f / dir.x) : 1e7f,
            (std::abs(dir.y) > 1e-7f) ? (1.0f / dir.y) : 1e7f,
            (std::abs(dir.z) > 1e-7f) ? (1.0f / dir.z) : 1e7f
        };
        float bestT = maxT;
        const ProbeTri* bestTri = nullptr;
        float bestU = 0.0f, bestV = 0.0f;
        for (const auto& ch : chunks) {
            if (!rayBox(orig, invDir, ch.bMin, ch.bMax, bestT)) continue;
            for (size_t i = 0; i < ch.triCount; ++i) {
                const ProbeTri& tr = tris[ch.triStart + i];
                const glm::vec3 e1 = tr.v1 - tr.v0;
                const glm::vec3 e2 = tr.v2 - tr.v0;
                const glm::vec3 pvec = glm::cross(dir, e2);
                const float det = glm::dot(e1, pvec);
                if (std::abs(det) < 1e-7f) continue;
                const float invDet = 1.0f / det;
                const glm::vec3 tvec = orig - tr.v0;
                const float u = glm::dot(tvec, pvec) * invDet;
                if (u < 0.0f || u > 1.0f) continue;
                const glm::vec3 qvec = glm::cross(tvec, e1);
                const float v = glm::dot(dir, qvec) * invDet;
                if (v < 0.0f || u + v > 1.0f) continue;
                const float t = glm::dot(e2, qvec) * invDet;
                if (t > 0.02f && t < bestT) {
                    bestT = t;
                    bestTri = &tr;
                    bestU = u;
                    bestV = v;
                }
            }
        }
        if (!bestTri) return false;
        outT = bestT;
        outTri = bestTri;
        outU = bestU;
        outV = bestV;
        return true;
    };

    auto sampleLightmapPixel = [&](int lmIdx, glm::vec2 uv) -> glm::vec3 {
        if (lmIdx < 0 || lmIdx >= static_cast<int>(level.bakedLightmapPages.size())) return glm::vec3{-1.0f};
        const auto& pg = level.bakedLightmapPages[static_cast<size_t>(lmIdx)];
        if (pg.size == 0 || pg.rgbaPixels.size() < static_cast<size_t>(pg.size) * pg.size * 4u) return glm::vec3{-1.0f};
        const int sz = static_cast<int>(pg.size);
        const int px = std::clamp(static_cast<int>(uv.x * static_cast<float>(sz - 1)), 0, sz - 1);
        const int py = std::clamp(static_cast<int>(uv.y * static_cast<float>(sz - 1)), 0, sz - 1);
        const size_t o = (static_cast<size_t>(py) * static_cast<size_t>(sz) + static_cast<size_t>(px)) * 4u;
        return glm::vec3{pg.rgbaPixels[o], pg.rgbaPixels[o + 1], pg.rgbaPixels[o + 2]} / 255.0f;
    };

    // Precompute uniform Fibonacci sphere ray directions
    const int nSamples = std::clamp(settings.samplesPerProbe, 16, 128);
    std::vector<glm::vec3> rayDirs(static_cast<size_t>(nSamples));
    constexpr float kGoldenAngle = 2.39996323f;
    for (int i = 0; i < nSamples; ++i) {
        const float y = 1.0f - (static_cast<float>(i) + 0.5f) * (2.0f / static_cast<float>(nSamples));
        const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float theta = kGoldenAngle * static_cast<float>(i);
        rayDirs[static_cast<size_t>(i)] = glm::normalize(glm::vec3{std::cos(theta) * r, y, std::sin(theta) * r});
    }

    const auto& env = level.environment;
    const glm::vec3 toSun = (glm::length(env.sunDirection) > 1e-4f)
        ? glm::normalize(-env.sunDirection) : glm::normalize(glm::vec3{0.45f, 0.85f, 0.35f});
    const glm::vec3 sunRad = env.sunColor * std::max(env.sunIntensity, 0.0f);

    auto evalSkyColor = [&](const glm::vec3& d) -> glm::vec3 {
        if (d.y >= 0.0f) {
            return glm::mix(env.skyHorizonColor, env.skyZenithColor, std::clamp(d.y, 0.0f, 1.0f)) * settings.skyIntensity;
        }
        return glm::mix(env.skyHorizonColor * 0.55f, env.groundColor, std::clamp(-d.y, 0.0f, 1.0f)) * settings.skyIntensity;
    };

    scene::LightProbeGrid grid{};
    grid.boundsMin = bMin;
    grid.boundsMax = bMax;
    grid.countX = cx;
    grid.countY = cy;
    grid.countZ = cz;
    grid.probes.resize(static_cast<size_t>(cx) * static_cast<size_t>(cy) * static_cast<size_t>(cz));

    bool usedAnyLightmap = false;

    for (int y = 0; y < cy; ++y) {
        const float fy = (cy > 1) ? (static_cast<float>(y) / static_cast<float>(cy - 1)) : 0.5f;
        for (int z = 0; z < cz; ++z) {
            const float fz = (cz > 1) ? (static_cast<float>(z) / static_cast<float>(cz - 1)) : 0.5f;
            for (int x = 0; x < cx; ++x) {
                const float fx = (cx > 1) ? (static_cast<float>(x) / static_cast<float>(cx - 1)) : 0.5f;
                const glm::vec3 pPos = bMin + glm::vec3{fx, fy, fz} * span;

                glm::vec3 faceAccum[6] = {};
                float faceWeight[6] = {1e-4f, 1e-4f, 1e-4f, 1e-4f, 1e-4f, 1e-4f};
                int skyHits = 0;

                auto addRadiance = [&](const glm::vec3& dir, const glm::vec3& rad) {
                    const float wx = dir.x * dir.x;
                    const float wy = dir.y * dir.y;
                    const float wz = dir.z * dir.z;
                    const int ix = (dir.x >= 0.0f) ? 0 : 1;
                    const int iy = (dir.y >= 0.0f) ? 2 : 3;
                    const int iz = (dir.z >= 0.0f) ? 4 : 5;
                    faceAccum[ix] += rad * wx; faceWeight[ix] += wx;
                    faceAccum[iy] += rad * wy; faceWeight[iy] += wy;
                    faceAccum[iz] += rad * wz; faceWeight[iz] += wz;
                };

                for (const glm::vec3& rd : rayDirs) {
                    float hitT = 0.0f, bu = 0.0f, bv = 0.0f;
                    const ProbeTri* hitTri = nullptr;
                    if (!traceClosest(pPos, rd, 80.0f, hitT, hitTri, bu, bv)) {
                        ++skyHits;
                        addRadiance(rd, evalSkyColor(rd));
                    } else {
                        glm::vec3 hitRad{0.08f, 0.085f, 0.095f};
                        const glm::vec2 hitUv2 = hitTri->uv2_0 * (1.0f - bu - bv) + hitTri->uv2_1 * bu + hitTri->uv2_2 * bv;
                        const glm::vec3 lmSample = sampleLightmapPixel(hitTri->lightmapIndex, hitUv2);
                        if (lmSample.x >= 0.0f) {
                            hitRad = lmSample * hitTri->albedo * (1.15f * settings.bounceIntensity);
                            usedAnyLightmap = true;
                        } else {
                            // Fallback bounce approximation when no lightmap is baked/imported yet
                            const float ndotl = std::max(glm::dot(hitTri->normal, toSun), 0.0f);
                            const glm::vec3 hitPt = pPos + rd * hitT + hitTri->normal * 0.04f;
                            float dummyT = 0.0f, dU = 0.0f, dV = 0.0f;
                            const ProbeTri* sunBlock = nullptr;
                            const bool inSun = (ndotl > 0.0f) && !traceClosest(hitPt, toSun, 80.0f, dummyT, sunBlock, dU, dV);
                            hitRad = hitTri->albedo * (evalSkyColor(hitTri->normal) * 0.35f + (inSun ? sunRad * ndotl * 0.65f : glm::vec3(0.0f))) * settings.bounceIntensity;
                        }
                        addRadiance(rd, hitRad);
                    }
                }

                // Add direct illumination from baked/scene point & spot lights at probe position
                for (const auto& sl : sceneLights) {
                    const glm::vec3 toL = sl.pos - pPos;
                    const float dist = glm::length(toL);
                    if (dist < 0.05f || dist >= sl.range) continue;
                    const glm::vec3 lDir = toL / dist;
                    float dummyT = 0.0f, dU = 0.0f, dV = 0.0f;
                    const ProbeTri* blocker = nullptr;
                    if (traceClosest(pPos, lDir, dist - 0.05f, dummyT, blocker, dU, dV)) continue;
                    const float t = std::clamp(1.0f - (dist / sl.range) * (dist / sl.range), 0.0f, 1.0f);
                    const float atten = (t * t) / (1.0f + 0.15f * dist * dist);
                    float spot = 1.0f;
                    if (sl.cosInner > -1.5f) {
                        const float cosT = glm::dot(-lDir, sl.dir);
                        spot = std::clamp((cosT - sl.cosOuter) / std::max(sl.cosInner - sl.cosOuter, 0.001f), 0.0f, 1.0f);
                    }
                    addRadiance(lDir, sl.color * (atten * spot * 0.9f));
                }

                scene::LightProbe pr{};
                for (int f = 0; f < 6; ++f) {
                    pr.faces[f] = glm::clamp(faceAccum[f] / faceWeight[f], glm::vec3(0.02f), glm::vec3(2.5f));
                }
                pr.skyVisibility = static_cast<float>(skyHits) / static_cast<float>(nSamples);

                const size_t idx = static_cast<size_t>(x) +
                                   static_cast<size_t>(cx) * (static_cast<size_t>(z) + static_cast<size_t>(cz) * static_cast<size_t>(y));
                grid.probes[idx] = pr;
            }
        }
    }

    level.lightProbes = std::move(grid);
    const auto tEnd = std::chrono::steady_clock::now();
    out.probeCount = static_cast<int>(level.lightProbes.probes.size());
    out.countX = cx;
    out.countY = cy;
    out.countZ = cz;
    out.bakeTimeMs = std::chrono::duration<float, std::milli>(tEnd - tStart).count();
    out.sampledLightmaps = usedAnyLightmap;
    FPS_LOG_INFO("Baked 3D Light Probe Grid (%dx%dx%d = %d probes, sampledLightmaps=%s, %.1f ms)",
                 cx, cy, cz, out.probeCount, usedAnyLightmap ? "YES" : "NO", out.bakeTimeMs);
    return out;
}

bool LightmapBaker::SaveUv2Cache(const scene::LevelData& level,
                                 scene::ModelManager* models,
                                 const std::string& cachePath) {
    if (!models || cachePath.empty()) return false;
    namespace fs = std::filesystem;

    struct CacheEntry {
        std::string modelPath;
        int32_t subMeshIndex = -1;
        float padFrac = 0.0f;
        const GpuSubMesh* sub = nullptr;
    };

    std::unordered_set<std::string> seen;
    std::vector<CacheEntry> entries;
    for (const auto& e : level.entities) {
        if (e.modelPath.empty() || e.colliderOnly || e.type != scene::EntityType::StaticMesh) continue;
        Model* mdl = models->GetOrLoadMutable(e.modelPath, e.modelTexturePath);
        if (!mdl) continue;
        const auto& subs = mdl->GetSubMeshes();
        const int subIdx = (e.modelSubMeshIndex >= 0 && e.modelSubMeshIndex < static_cast<int>(subs.size()))
            ? e.modelSubMeshIndex
            : (subs.size() == 1 ? 0 : -1);
        if (subIdx < 0) continue;
        const GpuSubMesh& sub = subs[static_cast<size_t>(subIdx)];
        if (sub.isSkinned || !sub.uv2AutoGenerated || sub.cpuVertices.empty() || sub.collisionIndices.empty()) continue;

        const std::string key = e.modelPath + "#" + std::to_string(subIdx);
        if (!seen.insert(key).second) continue;
        entries.push_back({e.modelPath, static_cast<int32_t>(subIdx), sub.uv2PadFrac, &sub});
    }

    if (entries.empty()) return false;

    std::error_code ec;
    const fs::path p(cachePath);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }

    std::ofstream os(cachePath, std::ios::binary);
    if (!os.is_open()) {
        FPS_LOG_ERROR("Failed to open UV2 cache for writing: %s", cachePath.c_str());
        return false;
    }

    const uint32_t magic = 0x32565546u; // "FUV2"
    const uint32_t ver = 1u;
    const uint32_t count = static_cast<uint32_t>(entries.size());
    os.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    os.write(reinterpret_cast<const char*>(&ver), sizeof(ver));
    os.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (const auto& ce : entries) {
        const uint32_t pathLen = static_cast<uint32_t>(ce.modelPath.size());
        os.write(reinterpret_cast<const char*>(&pathLen), sizeof(pathLen));
        os.write(ce.modelPath.data(), static_cast<std::streamsize>(pathLen));
        os.write(reinterpret_cast<const char*>(&ce.subMeshIndex), sizeof(ce.subMeshIndex));
        os.write(reinterpret_cast<const char*>(&ce.padFrac), sizeof(ce.padFrac));

        const uint32_t vCount = static_cast<uint32_t>(ce.sub->cpuVertices.size());
        const uint32_t iCount = static_cast<uint32_t>(ce.sub->collisionIndices.size());
        os.write(reinterpret_cast<const char*>(&vCount), sizeof(vCount));
        os.write(reinterpret_cast<const char*>(ce.sub->cpuVertices.data()),
                 static_cast<std::streamsize>(vCount * sizeof(assets::SkinnedVertex)));
        os.write(reinterpret_cast<const char*>(&iCount), sizeof(iCount));
        os.write(reinterpret_cast<const char*>(ce.sub->collisionIndices.data()),
                 static_cast<std::streamsize>(iCount * sizeof(uint32_t)));
    }

    if (!os.good()) {
        FPS_LOG_ERROR("Failed writing UV2 cache: %s", cachePath.c_str());
        return false;
    }
    FPS_LOG_INFO("Saved UV2 cache (%u submeshes) to %s", count, cachePath.c_str());
    return true;
}

int LightmapBaker::LoadUv2Cache(scene::ModelManager* models,
                                const std::string& cachePath) {
    if (!models || cachePath.empty()) return 0;
    std::ifstream is;
    std::vector<char> ioBuf(1024u * 1024u);
    is.rdbuf()->pubsetbuf(ioBuf.data(), static_cast<std::streamsize>(ioBuf.size()));
    is.open(cachePath, std::ios::binary);
    if (!is.is_open()) return 0;

    uint32_t magic = 0, ver = 0, count = 0;
    if (!is.read(reinterpret_cast<char*>(&magic), sizeof(magic)) ||
        !is.read(reinterpret_cast<char*>(&ver), sizeof(ver)) ||
        !is.read(reinterpret_cast<char*>(&count), sizeof(count))) {
        return 0;
    }
    if (magic != 0x32565546u || ver != 1u || count > 200000u) return 0;

    int applied = 0;
    for (uint32_t ei = 0; ei < count; ++ei) {
        uint32_t pathLen = 0;
        if (!is.read(reinterpret_cast<char*>(&pathLen), sizeof(pathLen)) || pathLen > 4096u) break;
        std::string modelPath(pathLen, '\0');
        if (!is.read(modelPath.data(), static_cast<std::streamsize>(pathLen))) break;

        int32_t subIdx = -1;
        float padFrac = 0.0f;
        uint32_t vCount = 0, iCount = 0;
        if (!is.read(reinterpret_cast<char*>(&subIdx), sizeof(subIdx)) ||
            !is.read(reinterpret_cast<char*>(&padFrac), sizeof(padFrac)) ||
            !is.read(reinterpret_cast<char*>(&vCount), sizeof(vCount))) {
            break;
        }
        std::vector<assets::SkinnedVertex> verts(vCount);
        if (vCount > 0 && !is.read(reinterpret_cast<char*>(verts.data()),
                                   static_cast<std::streamsize>(vCount * sizeof(assets::SkinnedVertex)))) {
            break;
        }
        if (!is.read(reinterpret_cast<char*>(&iCount), sizeof(iCount))) break;
        std::vector<uint32_t> indices(iCount);
        if (iCount > 0 && !is.read(reinterpret_cast<char*>(indices.data()),
                                   static_cast<std::streamsize>(iCount * sizeof(uint32_t)))) {
            break;
        }

        Model* mdl = models->GetOrLoadMutable(modelPath);
        if (!mdl || subIdx < 0 || subIdx >= static_cast<int>(mdl->GetMutableSubMeshes().size())) continue;
        GpuSubMesh& sub = mdl->GetMutableSubMeshes()[static_cast<size_t>(subIdx)];
        if (sub.isSkinned || verts.empty() || indices.size() < 3) continue;

        sub.cpuVertices = std::move(verts);
        sub.collisionIndices = std::move(indices);
        sub.collisionPositions.clear();
        sub.collisionPositions.reserve(sub.cpuVertices.size());
        for (const auto& v : sub.cpuVertices) {
            sub.collisionPositions.push_back(v.position);
        }
        sub.hasUv2 = true;
        sub.uv2AutoGenerated = true;
        sub.uv2CheckedForLightmap = true;
        sub.uv2PadFrac = padFrac;
        sub.mesh.Create(sub.cpuVertices, sub.collisionIndices);
        ++applied;
    }

    if (applied > 0) {
        FPS_LOG_INFO("Loaded UV2 cache (%d submeshes) from %s", applied, cachePath.c_str());
    }
    return applied;
}

} // namespace fps::renderer
