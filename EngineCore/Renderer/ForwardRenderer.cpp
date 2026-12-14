#include "Renderer/ForwardRenderer.h"
#include "Assets/Skeleton.h"
#include "Core/Log.h"
#include "Renderer/Camera.h"
#include "Renderer/GLApi.h"
#include "Renderer/Material.h"
#include "Renderer/Mesh.h"
#include "Renderer/Model.h"
#include "Renderer/Texture.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>

namespace fps::renderer {

namespace {

constexpr const char* kLitInstancedVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aInstM0;
layout(location = 4) in vec4 aInstM1;
layout(location = 5) in vec4 aInstM2;
layout(location = 6) in vec4 aInstM3;
layout(location = 7) in vec4 aInstTint;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMat;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
out vec4 vTint;
out vec4 vLightSpacePos;

void main() {
    mat4 model = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
    vec4 worldPos = model * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vNormal = mat3(model) * aNormal;
    vUV = aUV;
    vTint = aInstTint;
    vLightSpacePos = uLightSpaceMat * worldPos;
    gl_Position = uViewProj * worldPos;
}
)";

constexpr const char* kLitInstancedFragmentShader = R"(
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;
in vec4 vTint;
in vec4 vLightSpacePos;

uniform vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform sampler2D uAlbedo;
uniform sampler2D uLightmap;
uniform sampler2D uNormalMap;
uniform sampler2D uOrmMap;
uniform sampler2D uEmissiveMap;
uniform sampler2D uShadowMap;
uniform float uUseLightmap;
uniform float uUseShadows;
uniform vec4 uLightmapBounds; // xy = minXZ, zw = invSizeXZ (z > 0 enables world-space XZ lightmap)
uniform vec4 uPbrParams;      // x=metallic, y=roughness, z=alphaCutoff, w=useNormalMap
uniform vec4 uPbrFlags;       // x=useOrmMap, y=useEmissiveMap, z=uvTileX, w=uvTileY
uniform vec3 uEmissiveColor;

out vec4 FragColor;

float SampleShadowPCF(vec4 lightSpacePos, float ndotl) {
    vec3 proj = lightSpacePos.xyz / max(lightSpacePos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) {
        return 0.0;
    }
    float bias = max(0.0028 * (1.0 - ndotl), 0.0007);
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float pcfDepth = texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r;
            shadow += (proj.z - bias > pcfDepth) ? 1.0 : 0.0;
        }
    }
    return shadow * (1.0 / 9.0);
}

vec3 PerturbNormal(vec3 N, vec3 worldPos, vec2 uv) {
    vec3 mapN = texture(uNormalMap, uv).xyz * 2.0 - 1.0;
    vec3 dp1 = dFdx(worldPos);
    vec3 dp2 = dFdy(worldPos);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = inversesqrt(max(dot(T, T), dot(B, B)) + 1e-6);
    mat3 TBN = mat3(T * invmax, B * invmax, N);
    return normalize(TBN * mapN);
}

void main() {
    vec2 tiledUV = vUV * uPbrFlags.zw;
    vec4 tex = texture(uAlbedo, tiledUV);
    float alpha = tex.a * vTint.a;
    if (uPbrParams.z > 0.0 && alpha < uPbrParams.z) {
        discard;
    }

    vec3 N = normalize(vNormal);
    if (uPbrParams.w > 0.5) {
        N = PerturbNormal(N, vWorldPos, tiledUV);
    }

    float metallic = clamp(uPbrParams.x, 0.0, 1.0);
    float roughness = clamp(uPbrParams.y, 0.08, 1.0);
    float ao = 1.0;
    if (uPbrFlags.x > 0.5) {
        vec3 orm = texture(uOrmMap, tiledUV).rgb;
        ao = orm.r;
        roughness = clamp(roughness * orm.g, 0.08, 1.0);
        metallic = clamp(metallic * orm.b, 0.0, 1.0);
    }

    vec3 albedo = tex.rgb * vTint.rgb;
    vec3 L = normalize(-uLightDir);
    vec3 V = normalize(uCameraPos - vWorldPos);
    vec3 H = normalize(L + V);

    float ndotl = max(dot(N, L), 0.0);
    float ndoth = max(dot(N, H), 0.0);
    float ndotv = max(dot(N, V), 0.001);
    float vdoth = max(dot(V, H), 0.0);

    // Mobile PBR-Lite GGX specular + Schlick Fresnel
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
    float D = a2 / (3.14159265 * denom * denom + 1e-5);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - vdoth, 5.0);
    float k = (roughness + 1.0);
    float gK = (k * k) * 0.125;
    float G = (ndotl / (ndotl * (1.0 - gK) + gK)) * (ndotv / (ndotv * (1.0 - gK) + gK));
    vec3 spec = (D * G * F) / (4.0 * ndotv * ndotl + 0.001);

    vec3 kD = (1.0 - F) * (1.0 - metallic);
    float shadow = (uUseShadows > 0.5) ? SampleShadowPCF(vLightSpacePos, ndotl) : 0.0;
    vec3 direct = (kD * albedo / 3.14159265 + spec) * uLightColor * ndotl * 2.1 * (1.0 - shadow * 0.72);

    vec3 ambient;
    if (uUseLightmap > 0.5) {
        vec2 lmUV = (uLightmapBounds.z > 0.0)
            ? clamp((vWorldPos.xz - uLightmapBounds.xy) * uLightmapBounds.zw, vec2(0.002), vec2(0.998))
            : fract(vUV);
        vec3 baked = texture(uLightmap, lmUV).rgb;
        ambient = albedo * baked * 0.62 * ao;
    } else {
        float hemi = N.y * 0.5 + 0.5;
        vec3 env = mix(vec3(0.20, 0.22, 0.26), vec3(0.44, 0.47, 0.53), hemi);
        ambient = albedo * env * (1.0 - metallic * 0.55) * ao;
    }

    vec3 emissive = uEmissiveColor;
    if (uPbrFlags.y > 0.5) {
        emissive *= texture(uEmissiveMap, tiledUV).rgb;
    }

    vec3 color = ambient + direct + emissive;
    FragColor = vec4(color, alpha);
}
)";

constexpr const char* kSkinnedVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in uvec4 aBoneIndices;
layout(location = 4) in vec4 aBoneWeights;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMat;
uniform mat4 uModel;
uniform float uUseSkinning;
uniform mat4 uBones[128];

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
out vec4 vLightSpacePos;

void main() {
    mat4 skinMat = mat4(1.0);
    if (uUseSkinning > 0.5) {
        skinMat =
            uBones[aBoneIndices.x] * aBoneWeights.x +
            uBones[aBoneIndices.y] * aBoneWeights.y +
            uBones[aBoneIndices.z] * aBoneWeights.z +
            uBones[aBoneIndices.w] * aBoneWeights.w;
    }
    mat4 worldMat = uModel * skinMat;
    vec4 worldPos = worldMat * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vNormal = mat3(worldMat) * aNormal;
    vUV = aUV;
    vLightSpacePos = uLightSpaceMat * worldPos;
    gl_Position = uViewProj * worldPos;
}
)";

constexpr const char* kSkinnedFragmentShader = R"(
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;
in vec4 vLightSpacePos;

uniform vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec4 uTint;
uniform sampler2D uAlbedo;
uniform sampler2D uNormalMap;
uniform sampler2D uOrmMap;
uniform sampler2D uEmissiveMap;
uniform sampler2D uShadowMap;
uniform float uUseShadows;
uniform vec4 uPbrParams;     // x=metallic, y=roughness, z=alphaCutoff, w=useNormalMap
uniform vec4 uPbrFlags;      // x=useOrmMap, y=useEmissiveMap, z=uvTileX, w=uvTileY
uniform vec3 uEmissiveColor;

out vec4 FragColor;

vec3 PerturbSkinNormal(vec3 N, vec3 worldPos, vec2 uv) {
    vec3 mapN = texture(uNormalMap, uv).xyz * 2.0 - 1.0;
    vec3 dp1 = dFdx(worldPos);
    vec3 dp2 = dFdy(worldPos);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    float invmax = inversesqrt(max(dot(T, T), dot(B, B)) + 1e-6);
    mat3 TBN = mat3(T * invmax, B * invmax, N);
    return normalize(TBN * mapN);
}

float SampleSkinShadowPCF(vec4 lightSpacePos, float ndotl) {
    vec3 proj = lightSpacePos.xyz / max(lightSpacePos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) {
        return 0.0;
    }
    float bias = max(0.0028 * (1.0 - ndotl), 0.0007);
    vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            float pcfDepth = texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r;
            shadow += (proj.z - bias > pcfDepth) ? 1.0 : 0.0;
        }
    }
    return shadow * (1.0 / 9.0);
}

void main() {
    vec2 tiledUV = vUV * uPbrFlags.zw;
    vec4 tex = texture(uAlbedo, tiledUV);
    float alpha = tex.a * uTint.a;
    if (uPbrParams.z > 0.0 && alpha < uPbrParams.z) {
        discard;
    }

    vec3 N = normalize(vNormal);
    if (uPbrParams.w > 0.5) {
        N = PerturbSkinNormal(N, vWorldPos, tiledUV);
    }

    float metallic = clamp(uPbrParams.x, 0.0, 1.0);
    float roughness = clamp(uPbrParams.y, 0.08, 1.0);
    float ao = 1.0;
    if (uPbrFlags.x > 0.5) {
        vec3 orm = texture(uOrmMap, tiledUV).rgb;
        ao = orm.r;
        roughness = clamp(roughness * orm.g, 0.08, 1.0);
        metallic = clamp(metallic * orm.b, 0.0, 1.0);
    }

    vec3 albedo = tex.rgb * uTint.rgb;
    vec3 L = normalize(-uLightDir);
    vec3 V = normalize(uCameraPos - vWorldPos);
    vec3 H = normalize(L + V);

    float ndotl = max(dot(N, L), 0.0);
    float ndoth = max(dot(N, H), 0.0);
    float ndotv = max(dot(N, V), 0.001);
    float vdoth = max(dot(V, H), 0.0);

    float a = roughness * roughness;
    float a2 = a * a;
    float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
    float D = a2 / (3.14159265 * denom * denom + 1e-5);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 F = F0 + (1.0 - F0) * pow(1.0 - vdoth, 5.0);
    float k = (roughness + 1.0);
    float gK = (k * k) * 0.125;
    float G = (ndotl / (ndotl * (1.0 - gK) + gK)) * (ndotv / (ndotv * (1.0 - gK) + gK));
    vec3 spec = (D * G * F) / (4.0 * ndotv * ndotl + 0.001);

    vec3 kD = (1.0 - F) * (1.0 - metallic);
    float shadow = (uUseShadows > 0.5) ? SampleSkinShadowPCF(vLightSpacePos, ndotl) : 0.0;
    vec3 direct = (kD * albedo / 3.14159265 + spec) * uLightColor * ndotl * 2.1 * (1.0 - shadow * 0.70);

    float hemi = N.y * 0.5 + 0.5;
    vec3 env = mix(vec3(0.22, 0.24, 0.28), vec3(0.45, 0.48, 0.54), hemi);
    vec3 ambient = albedo * env * (1.0 - metallic * 0.55) * ao;

    vec3 emissive = uEmissiveColor;
    if (uPbrFlags.y > 0.5) {
        emissive *= texture(uEmissiveMap, tiledUV).rgb;
    }

    FragColor = vec4(ambient + direct + emissive, alpha);
}
)";

constexpr const char* kShadowInstancedVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 3) in vec4 aInstM0;
layout(location = 4) in vec4 aInstM1;
layout(location = 5) in vec4 aInstM2;
layout(location = 6) in vec4 aInstM3;

uniform mat4 uLightSpaceMat;

void main() {
    mat4 model = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
    gl_Position = uLightSpaceMat * model * vec4(aPos, 1.0);
}
)";

constexpr const char* kShadowSkinnedVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 3) in uvec4 aBoneIndices;
layout(location = 4) in vec4 aBoneWeights;

uniform mat4 uLightSpaceMat;
uniform mat4 uModel;
uniform float uUseSkinning;
uniform mat4 uBones[128];

void main() {
    mat4 skinMat = mat4(1.0);
    if (uUseSkinning > 0.5) {
        skinMat =
            uBones[aBoneIndices.x] * aBoneWeights.x +
            uBones[aBoneIndices.y] * aBoneWeights.y +
            uBones[aBoneIndices.z] * aBoneWeights.z +
            uBones[aBoneIndices.w] * aBoneWeights.w;
    }
    gl_Position = uLightSpaceMat * uModel * skinMat * vec4(aPos, 1.0);
}
)";

constexpr const char* kShadowFragmentShader = R"(
void main() {
    // Depth-only pass
}
)";

constexpr const char* kHudVertexShader = R"(
layout(location = 0) in vec2 aPos;

uniform vec4 uRect; // xy = center NDC, zw = half-size NDC

void main() {
    vec2 pos = uRect.xy + aPos * uRect.zw;
    gl_Position = vec4(pos, 0.0, 1.0);
}
)";

constexpr const char* kHudFragmentShader = R"(
uniform vec4 uColor;
out vec4 FragColor;

void main() {
    FragColor = uColor;
}
)";

float EstimateBoundingRadius(const glm::mat4& model) {
    const float sx = glm::length(glm::vec3(model[0]));
    const float sy = glm::length(glm::vec3(model[1]));
    const float sz = glm::length(glm::vec3(model[2]));
    return 0.87f * std::max({sx, sy, sz, 0.1f});
}

} // namespace

bool ForwardRenderer::Initialize() {
    if (!m_litShader.Compile(kLitInstancedVertexShader, kLitInstancedFragmentShader)) {
        return false;
    }

    m_uViewProj = m_litShader.GetUniformLocation("uViewProj");
    m_uLightSpaceMat = m_litShader.GetUniformLocation("uLightSpaceMat");
    m_uCameraPos = m_litShader.GetUniformLocation("uCameraPos");
    m_uLightDir = m_litShader.GetUniformLocation("uLightDir");
    m_uLightColor = m_litShader.GetUniformLocation("uLightColor");
    m_uAlbedo = m_litShader.GetUniformLocation("uAlbedo");
    m_uLightmap = m_litShader.GetUniformLocation("uLightmap");
    m_uNormalMap = m_litShader.GetUniformLocation("uNormalMap");
    m_uOrmMap = m_litShader.GetUniformLocation("uOrmMap");
    m_uEmissiveMap = m_litShader.GetUniformLocation("uEmissiveMap");
    m_uShadowMap = m_litShader.GetUniformLocation("uShadowMap");
    m_uUseLightmap = m_litShader.GetUniformLocation("uUseLightmap");
    m_uUseShadows = m_litShader.GetUniformLocation("uUseShadows");
    m_uLightmapBounds = m_litShader.GetUniformLocation("uLightmapBounds");
    m_uPbrParams = m_litShader.GetUniformLocation("uPbrParams");
    m_uPbrFlags = m_litShader.GetUniformLocation("uPbrFlags");
    m_uEmissiveColor = m_litShader.GetUniformLocation("uEmissiveColor");

    if (!m_skinnedShader.Compile(kSkinnedVertexShader, kSkinnedFragmentShader)) {
        return false;
    }
    m_uSkinViewProj = m_skinnedShader.GetUniformLocation("uViewProj");
    m_uSkinLightSpaceMat = m_skinnedShader.GetUniformLocation("uLightSpaceMat");
    m_uSkinModel = m_skinnedShader.GetUniformLocation("uModel");
    m_uSkinCameraPos = m_skinnedShader.GetUniformLocation("uCameraPos");
    m_uSkinLightDir = m_skinnedShader.GetUniformLocation("uLightDir");
    m_uSkinLightColor = m_skinnedShader.GetUniformLocation("uLightColor");
    m_uSkinTint = m_skinnedShader.GetUniformLocation("uTint");
    m_uSkinAlbedo = m_skinnedShader.GetUniformLocation("uAlbedo");
    m_uSkinNormalMap = m_skinnedShader.GetUniformLocation("uNormalMap");
    m_uSkinOrmMap = m_skinnedShader.GetUniformLocation("uOrmMap");
    m_uSkinEmissiveMap = m_skinnedShader.GetUniformLocation("uEmissiveMap");
    m_uSkinShadowMap = m_skinnedShader.GetUniformLocation("uShadowMap");
    m_uSkinUseShadows = m_skinnedShader.GetUniformLocation("uUseShadows");
    m_uSkinPbrParams = m_skinnedShader.GetUniformLocation("uPbrParams");
    m_uSkinPbrFlags = m_skinnedShader.GetUniformLocation("uPbrFlags");
    m_uSkinEmissiveColor = m_skinnedShader.GetUniformLocation("uEmissiveColor");
    m_uSkinUseBones = m_skinnedShader.GetUniformLocation("uUseSkinning");
    m_uSkinBones = m_skinnedShader.GetUniformLocation("uBones[0]");

    if (!m_shadowShader.Compile(kShadowInstancedVertexShader, kShadowFragmentShader)) {
        return false;
    }
    m_uShadowLightSpaceMat = m_shadowShader.GetUniformLocation("uLightSpaceMat");

    if (!m_shadowSkinnedShader.Compile(kShadowSkinnedVertexShader, kShadowFragmentShader)) {
        return false;
    }
    m_uShadowSkinLightSpaceMat = m_shadowSkinnedShader.GetUniformLocation("uLightSpaceMat");
    m_uShadowSkinModel = m_shadowSkinnedShader.GetUniformLocation("uModel");
    m_uShadowSkinUseBones = m_shadowSkinnedShader.GetUniformLocation("uUseSkinning");
    m_uShadowSkinBones = m_shadowSkinnedShader.GetUniformLocation("uBones[0]");

    if (!InitializeShadowMap()) {
        FPS_LOG_WARN("Shadow map FBO initialization failed; continuing with shadows disabled.");
        m_shadowsEnabled = false;
    }

    // Pre-allocated GPU instance buffer (zero per-frame allocations)
    glGenBuffers(1, &m_instanceVbo);
    glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(kMaxInstancesPerBatch * sizeof(InstanceData)),
                 nullptr,
                 GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    m_instanceScratch.reserve(kMaxInstancesPerBatch);

    if (!m_hudShader.Compile(kHudVertexShader, kHudFragmentShader)) {
        return false;
    }
    m_uHudRect = m_hudShader.GetUniformLocation("uRect");
    m_uHudColor = m_hudShader.GetUniformLocation("uColor");

    const float quadVerts[] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
         1.0f,  1.0f,
        -1.0f, -1.0f,
         1.0f,  1.0f,
        -1.0f,  1.0f
    };

    glGenVertexArrays(1, &m_hudVao);
    glGenBuffers(1, &m_hudVbo);
    glBindVertexArray(m_hudVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_hudVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quadVerts), quadVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glBindVertexArray(0);

    m_drawQueue.reserve(512);
    m_visibleQueue.reserve(512);
    m_skinnedQueue.reserve(64);
    m_viewmodelQueue.reserve(32);
    m_viewmodelSkinnedQueue.reserve(16);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    return true;
}

void ForwardRenderer::Shutdown() {
    m_drawQueue.clear();
    m_visibleQueue.clear();
    m_skinnedQueue.clear();
    m_viewmodelQueue.clear();
    m_viewmodelSkinnedQueue.clear();
    m_instanceScratch.clear();

    if (m_instanceVbo != 0) {
        glDeleteBuffers(1, &m_instanceVbo);
        m_instanceVbo = 0;
    }
    if (m_hudVbo != 0) {
        glDeleteBuffers(1, &m_hudVbo);
        m_hudVbo = 0;
    }
    if (m_hudVao != 0) {
        glDeleteVertexArrays(1, &m_hudVao);
        m_hudVao = 0;
    }
    DestroyShadowMap();
    m_shadowSkinnedShader.Destroy();
    m_shadowShader.Destroy();
    m_hudShader.Destroy();
    m_skinnedShader.Destroy();
    m_litShader.Destroy();
}

bool ForwardRenderer::InitializeShadowMap() {
    DestroyShadowMap();

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    glGenFramebuffers(1, &m_shadowFbo);
    glGenTextures(1, &m_shadowDepthTex);

    glBindTexture(GL_TEXTURE_2D, m_shadowDepthTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24,
                 kShadowMapSize, kShadowMapSize, 0,
                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_shadowDepthTex, 0);
#if defined(FPS_USE_GLES3)
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
#else
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
#endif

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glBindTexture(GL_TEXTURE_2D, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        DestroyShadowMap();
        return false;
    }
    return true;
}

void ForwardRenderer::DestroyShadowMap() {
    if (m_shadowDepthTex != 0) {
        glDeleteTextures(1, &m_shadowDepthTex);
        m_shadowDepthTex = 0;
    }
    if (m_shadowFbo != 0) {
        glDeleteFramebuffers(1, &m_shadowFbo);
        m_shadowFbo = 0;
    }
}

uint32_t ForwardRenderer::FlushShadowQueue(std::vector<DrawCommand>& queue) {
    if (queue.empty()) {
        return 0;
    }

    std::sort(queue.begin(), queue.end(), [](const DrawCommand& a, const DrawCommand& b) {
        return a.mesh < b.mesh;
    });

    uint32_t drawCalls = 0;
    size_t i = 0;
    while (i < queue.size()) {
        const Mesh* batchMesh = queue[i].mesh;
        if (!batchMesh) {
            ++i;
            continue;
        }
        m_instanceScratch.clear();
        while (i < queue.size() &&
               queue[i].mesh == batchMesh &&
               m_instanceScratch.size() < kMaxInstancesPerBatch) {
            m_instanceScratch.push_back({queue[i].model, queue[i].tint});
            ++i;
        }

        glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
        glBufferSubData(GL_ARRAY_BUFFER,
                        0,
                        static_cast<GLsizeiptr>(m_instanceScratch.size() * sizeof(InstanceData)),
                        m_instanceScratch.data());
        batchMesh->DrawInstanced(m_instanceVbo,
                                 static_cast<uint32_t>(m_instanceScratch.size()),
                                 static_cast<uint32_t>(sizeof(InstanceData)));
        ++drawCalls;
    }
    return drawCalls;
}

glm::mat4 ForwardRenderer::RenderShadowPass(const Camera& camera) {
    if (!m_shadowsEnabled || m_shadowFbo == 0 || m_shadowDepthTex == 0) {
        return glm::mat4(1.0f);
    }

    // Center shadow frustum around camera XZ snapped to texel grid to prevent shadow swimming
    constexpr float kShadowExtent = 34.0f;
    const float texelWorld = (kShadowExtent * 2.0f) / static_cast<float>(kShadowMapSize);
    glm::vec3 focus = camera.GetPosition();
    focus.x = std::floor(focus.x / texelWorld) * texelWorld;
    focus.y = 0.0f;
    focus.z = std::floor(focus.z / texelWorld) * texelWorld;

    const glm::vec3 sunPos = focus - m_lightDir * 45.0f;
    const glm::vec3 upAxis = (std::abs(m_lightDir.y) > 0.96f) ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
    const glm::mat4 lightView = glm::lookAt(sunPos, focus, upAxis);
    const glm::mat4 lightProj = glm::ortho(-kShadowExtent, kShadowExtent, -kShadowExtent, kShadowExtent, 1.0f, 120.0f);
    const glm::mat4 lightSpaceMat = lightProj * lightView;

    GLint prevFbo = 0;
    GLint prevViewport[4] = {0, 0, m_viewportWidth, m_viewportHeight};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);

    glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFbo);
    glViewport(0, 0, kShadowMapSize, kShadowMapSize);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2.0f, 4.0f);

    // Static instanced casters
    m_shadowShader.Bind();
    m_shadowShader.SetMat4(m_uShadowLightSpaceMat, lightSpaceMat);
    m_stats.shadowDrawCalls = FlushShadowQueue(m_drawQueue);

    // Skinned animated casters
    if (!m_skinnedQueue.empty()) {
        m_shadowSkinnedShader.Bind();
        m_shadowSkinnedShader.SetMat4(m_uShadowSkinLightSpaceMat, lightSpaceMat);
        for (const SkinnedDrawCommand& scmd : m_skinnedQueue) {
            if (!scmd.modelAsset) continue;
            m_shadowSkinnedShader.SetMat4(m_uShadowSkinModel, scmd.model);
            const bool hasBones = scmd.modelAsset->HasSkinning() && scmd.boneMatrices != nullptr && scmd.boneCount > 0;
            if (hasBones && m_uShadowSkinBones >= 0) {
                const int uploadCount = std::min(scmd.boneCount, assets::kMaxBones);
                glUniformMatrix4fv(m_uShadowSkinBones, uploadCount, GL_FALSE, glm::value_ptr(scmd.boneMatrices[0]));
            }
            const auto& subs = scmd.modelAsset->GetSubMeshes();
            auto drawShadowSub = [&](const GpuSubMesh& sub) {
                m_shadowSkinnedShader.SetFloat(m_uShadowSkinUseBones, (hasBones && sub.isSkinned) ? 1.0f : 0.0f);
                sub.mesh.Draw();
                ++m_stats.shadowDrawCalls;
            };
            if (scmd.subMeshIndex >= 0 && scmd.subMeshIndex < static_cast<int>(subs.size())) {
                drawShadowSub(subs[scmd.subMeshIndex]);
            } else {
                for (const GpuSubMesh& sub : subs) {
                    drawShadowSub(sub);
                }
            }
        }
    }

    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    return lightSpaceMat;
}

void ForwardRenderer::SetViewport(int width, int height) {
    m_viewportWidth = std::max(width, 1);
    m_viewportHeight = std::max(height, 1);
    glViewport(0, 0, m_viewportWidth, m_viewportHeight);
}

void ForwardRenderer::SetDirectionalLight(const glm::vec3& direction, const glm::vec3& color) {
    m_lightDir = glm::normalize(direction);
    m_lightColor = color;
}

void ForwardRenderer::BeginFrame() {
    m_drawQueue.clear();
    m_visibleQueue.clear();
    m_skinnedQueue.clear();
    m_viewmodelQueue.clear();
    m_viewmodelSkinnedQueue.clear();
    m_stats = {};
    glClearColor(0.11f, 0.13f, 0.17f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void ForwardRenderer::Submit(const DrawCommand& cmd) {
    m_drawQueue.push_back(cmd);
}

void ForwardRenderer::SubmitSkinned(const SkinnedDrawCommand& cmd) {
    m_skinnedQueue.push_back(cmd);
}

void ForwardRenderer::SubmitViewmodel(const DrawCommand& cmd) {
    m_viewmodelQueue.push_back(cmd);
}

void ForwardRenderer::SubmitViewmodelSkinned(const SkinnedDrawCommand& cmd) {
    m_viewmodelSkinnedQueue.push_back(cmd);
}

uint32_t ForwardRenderer::FlushBatchedQueue(std::vector<DrawCommand>& queue) {
    if (queue.empty()) {
        return 0;
    }

    // Sort by (mesh, material, texture, lightmap) to maximize GPU instanced batch sizes
    std::sort(queue.begin(), queue.end(), [](const DrawCommand& a, const DrawCommand& b) {
        if (a.mesh != b.mesh) return a.mesh < b.mesh;
        if (a.material != b.material) return a.material < b.material;
        if (a.texture != b.texture) return a.texture < b.texture;
        return a.lightmap < b.lightmap;
    });

    uint32_t drawCalls = 0;
    size_t i = 0;
    while (i < queue.size()) {
        const Mesh* batchMesh = queue[i].mesh;
        const GpuMaterial* batchMat = queue[i].material;
        const Texture* batchTex = queue[i].texture;
        const Texture* batchLm = queue[i].lightmap;
        if (!batchMesh) {
            ++i;
            continue;
        }

        m_instanceScratch.clear();
        while (i < queue.size() &&
               queue[i].mesh == batchMesh &&
               queue[i].material == batchMat &&
               queue[i].texture == batchTex &&
               queue[i].lightmap == batchLm &&
               m_instanceScratch.size() < kMaxInstancesPerBatch) {
            const glm::vec4 finalTint = batchMat ? (queue[i].tint * batchMat->asset.baseColor) : queue[i].tint;
            m_instanceScratch.push_back({queue[i].model, finalTint});
            ++i;
        }

        if (batchMat && batchMat->hasAlbedo) {
            batchMat->albedoTex.Bind(0);
        } else if (batchTex) {
            batchTex->Bind(0);
        }

        if (batchLm) {
            batchLm->Bind(1);
            m_litShader.SetFloat(m_uUseLightmap, 1.0f);
        } else {
            m_litShader.SetFloat(m_uUseLightmap, 0.0f);
        }

        if (batchMat) {
            const auto& ma = batchMat->asset;
            if (batchMat->hasNormal) batchMat->normalTex.Bind(2);
            if (batchMat->hasOrm) batchMat->ormTex.Bind(3);
            if (batchMat->hasEmissive) batchMat->emissiveTex.Bind(4);

            const float cutoff = (ma.alphaMode == AlphaMode::Cutout) ? ma.alphaCutoff : 0.0f;
            m_litShader.SetVec4(m_uPbrParams, {ma.metallic, ma.roughness, cutoff, batchMat->hasNormal ? 1.0f : 0.0f});
            m_litShader.SetVec4(m_uPbrFlags, {batchMat->hasOrm ? 1.0f : 0.0f, batchMat->hasEmissive ? 1.0f : 0.0f, ma.uvTiling.x, ma.uvTiling.y});
            m_litShader.SetVec3(m_uEmissiveColor, ma.emissiveColor);
        } else {
            m_litShader.SetVec4(m_uPbrParams, {0.0f, 0.72f, 0.0f, 0.0f});
            m_litShader.SetVec4(m_uPbrFlags, {0.0f, 0.0f, 1.0f, 1.0f});
            m_litShader.SetVec3(m_uEmissiveColor, {0.0f, 0.0f, 0.0f});
        }

        glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
        glBufferSubData(GL_ARRAY_BUFFER,
                        0,
                        static_cast<GLsizeiptr>(m_instanceScratch.size() * sizeof(InstanceData)),
                        m_instanceScratch.data());

        const bool isBlend = (batchMat && batchMat->asset.alphaMode == AlphaMode::Blend);
        const bool isCutout = (batchMat && batchMat->asset.alphaMode == AlphaMode::Cutout);
        if (isBlend) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        if (isCutout) {
            glDisable(GL_CULL_FACE);
        }

        batchMesh->DrawInstanced(m_instanceVbo,
                                 static_cast<uint32_t>(m_instanceScratch.size()),
                                 static_cast<uint32_t>(sizeof(InstanceData)));

        if (isCutout) {
            glEnable(GL_CULL_FACE);
        }
        if (isBlend) {
            glDisable(GL_BLEND);
        }
        ++drawCalls;
    }

    return drawCalls;
}

void ForwardRenderer::Flush(const Camera& camera, float viewmodelFovDegrees) {
    // Pass 0: Directional Shadow Map (PCF)
    const glm::mat4 lightSpaceMat = RenderShadowPass(camera);
    const bool useShadows = m_shadowsEnabled && (m_shadowDepthTex != 0);

    const glm::mat4 worldViewProj = camera.GetProjectionMatrix() * camera.GetViewMatrix();
    m_frustum.Extract(worldViewProj);

    // Frustum cull world draws
    m_stats.submittedWorld = static_cast<uint32_t>(m_drawQueue.size());
    for (const DrawCommand& cmd : m_drawQueue) {
        if (!cmd.mesh) continue;
        const glm::vec3 center{cmd.model[3]};
        const float radius = (cmd.boundingRadius > 0.0f) ? cmd.boundingRadius : EstimateBoundingRadius(cmd.model);
        if (m_frustum.IntersectsSphere(center, radius)) {
            m_visibleQueue.push_back(cmd);
        } else {
            ++m_stats.culledWorld;
        }
    }

    // Bind shadow depth map to texture unit 5
    if (useShadows) {
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, m_shadowDepthTex);
    }

    // Pass 1: Batched / Instanced 3D World
    m_litShader.Bind();
    m_litShader.SetMat4(m_uViewProj, worldViewProj);
    m_litShader.SetMat4(m_uLightSpaceMat, lightSpaceMat);
    m_litShader.SetVec3(m_uCameraPos, camera.GetPosition());
    m_litShader.SetVec3(m_uLightDir, m_lightDir);
    m_litShader.SetVec3(m_uLightColor, m_lightColor);
    m_litShader.SetInt(m_uAlbedo, 0);
    m_litShader.SetInt(m_uLightmap, 1);
    m_litShader.SetInt(m_uNormalMap, 2);
    m_litShader.SetInt(m_uOrmMap, 3);
    m_litShader.SetInt(m_uEmissiveMap, 4);
    m_litShader.SetInt(m_uShadowMap, 5);
    m_litShader.SetFloat(m_uUseShadows, useShadows ? 1.0f : 0.0f);
    m_litShader.SetVec4(m_uLightmapBounds, m_lightmapBounds);

    m_stats.worldDrawCalls = FlushBatchedQueue(m_visibleQueue);

    // Pass 1b: Custom FBX/glTF Skinned & Animated Models
    if (!m_skinnedQueue.empty()) {
        m_skinnedShader.Bind();
        m_skinnedShader.SetMat4(m_uSkinViewProj, worldViewProj);
        m_skinnedShader.SetMat4(m_uSkinLightSpaceMat, lightSpaceMat);
        m_skinnedShader.SetVec3(m_uSkinCameraPos, camera.GetPosition());
        m_skinnedShader.SetVec3(m_uSkinLightDir, m_lightDir);
        m_skinnedShader.SetVec3(m_uSkinLightColor, m_lightColor);
        m_skinnedShader.SetInt(m_uSkinAlbedo, 0);
        m_skinnedShader.SetInt(m_uSkinNormalMap, 2);
        m_skinnedShader.SetInt(m_uSkinOrmMap, 3);
        m_skinnedShader.SetInt(m_uSkinEmissiveMap, 4);
        m_skinnedShader.SetInt(m_uSkinShadowMap, 5);
        m_skinnedShader.SetFloat(m_uSkinUseShadows, useShadows ? 1.0f : 0.0f);

        for (const SkinnedDrawCommand& scmd : m_skinnedQueue) {
            if (!scmd.modelAsset) continue;
            m_skinnedShader.SetMat4(m_uSkinModel, scmd.model);

            const bool hasBones = scmd.modelAsset->HasSkinning() && scmd.boneMatrices != nullptr && scmd.boneCount > 0;
            if (hasBones && m_uSkinBones >= 0) {
                const int uploadCount = std::min(scmd.boneCount, assets::kMaxBones);
                glUniformMatrix4fv(m_uSkinBones, uploadCount, GL_FALSE, glm::value_ptr(scmd.boneMatrices[0]));
            }

            const GpuMaterial* ovMat = scmd.materialOverride;
            const auto& subs = scmd.modelAsset->GetSubMeshes();
            auto drawSub = [&](const GpuSubMesh& sub) {
                m_skinnedShader.SetFloat(m_uSkinUseBones, (hasBones && sub.isSkinned) ? 1.0f : 0.0f);

                if (ovMat) {
                    const auto& ma = ovMat->asset;
                    if (ovMat->hasAlbedo) {
                        ovMat->albedoTex.Bind(0);
                    } else {
                        scmd.modelAsset->GetSubMeshTexture(sub).Bind(0);
                    }
                    if (ovMat->hasNormal) ovMat->normalTex.Bind(2);
                    if (ovMat->hasOrm) ovMat->ormTex.Bind(3);
                    if (ovMat->hasEmissive) ovMat->emissiveTex.Bind(4);

                    const float cutoff = (ma.alphaMode == AlphaMode::Cutout) ? ma.alphaCutoff : 0.0f;
                    m_skinnedShader.SetVec4(m_uSkinPbrParams, {ma.metallic, ma.roughness, cutoff, ovMat->hasNormal ? 1.0f : 0.0f});
                    m_skinnedShader.SetVec4(m_uSkinPbrFlags, {ovMat->hasOrm ? 1.0f : 0.0f, ovMat->hasEmissive ? 1.0f : 0.0f, ma.uvTiling.x, ma.uvTiling.y});
                    m_skinnedShader.SetVec3(m_uSkinEmissiveColor, ma.emissiveColor);
                    m_skinnedShader.SetVec4(m_uSkinTint, ma.baseColor * scmd.tint);
                } else {
                    scmd.modelAsset->GetSubMeshTexture(sub).Bind(0);
                    m_skinnedShader.SetVec4(m_uSkinPbrParams, {0.05f, 0.68f, 0.0f, 0.0f});
                    m_skinnedShader.SetVec4(m_uSkinPbrFlags, {0.0f, 0.0f, 1.0f, 1.0f});
                    m_skinnedShader.SetVec3(m_uSkinEmissiveColor, {0.0f, 0.0f, 0.0f});
                    m_skinnedShader.SetVec4(m_uSkinTint, sub.baseColor * scmd.tint);
                }

                const bool isBlend = (ovMat && ovMat->asset.alphaMode == AlphaMode::Blend);
                const bool isCutout = (ovMat && ovMat->asset.alphaMode == AlphaMode::Cutout);
                const bool disableCull = sub.doubleSided || isCutout;
                if (isBlend) {
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                }
                if (disableCull) glDisable(GL_CULL_FACE);
                sub.mesh.Draw();
                if (disableCull) glEnable(GL_CULL_FACE);
                if (isBlend) glDisable(GL_BLEND);
                ++m_stats.worldDrawCalls;
            };

            if (scmd.subMeshIndex >= 0 && scmd.subMeshIndex < static_cast<int>(subs.size())) {
                drawSub(subs[scmd.subMeshIndex]);
            } else {
                for (const GpuSubMesh& sub : subs) {
                    drawSub(sub);
                }
            }
        }
        m_litShader.Bind();
    }

    // Pass 2: Clear depth buffer only, render viewmodel (procedural & custom FBX/glTF skinned) with dedicated Viewmodel FOV
    if (!m_viewmodelQueue.empty() || !m_viewmodelSkinnedQueue.empty()) {
        glClear(GL_DEPTH_BUFFER_BIT);

        const glm::mat4 vmProj = glm::perspective(
            glm::radians(viewmodelFovDegrees),
            camera.GetAspect(),
            0.01f,
            15.0f);
        const glm::vec3 vmLightDir = glm::normalize(glm::vec3{-0.35f, -0.75f, -0.55f});

        if (!m_viewmodelQueue.empty()) {
            m_litShader.Bind();
            m_litShader.SetMat4(m_uViewProj, vmProj);
            m_litShader.SetVec3(m_uCameraPos, glm::vec3{0.0f, 0.0f, 0.0f});
            m_litShader.SetVec3(m_uLightDir, vmLightDir);
            m_litShader.SetFloat(m_uUseShadows, 0.0f);
            m_stats.viewmodelDrawCalls += FlushBatchedQueue(m_viewmodelQueue);
        }

        if (!m_viewmodelSkinnedQueue.empty()) {
            m_skinnedShader.Bind();
            m_skinnedShader.SetMat4(m_uSkinViewProj, vmProj);
            m_skinnedShader.SetMat4(m_uSkinLightSpaceMat, glm::mat4(1.0f));
            m_skinnedShader.SetVec3(m_uSkinCameraPos, glm::vec3{0.0f, 0.0f, 0.0f});
            m_skinnedShader.SetVec3(m_uSkinLightDir, vmLightDir);
            m_skinnedShader.SetVec3(m_uSkinLightColor, m_lightColor);
            m_skinnedShader.SetInt(m_uSkinAlbedo, 0);
            m_skinnedShader.SetInt(m_uSkinNormalMap, 2);
            m_skinnedShader.SetInt(m_uSkinOrmMap, 3);
            m_skinnedShader.SetInt(m_uSkinEmissiveMap, 4);
            m_skinnedShader.SetInt(m_uSkinShadowMap, 5);
            m_skinnedShader.SetFloat(m_uSkinUseShadows, 0.0f);

            for (const SkinnedDrawCommand& scmd : m_viewmodelSkinnedQueue) {
                if (!scmd.modelAsset) continue;
                m_skinnedShader.SetMat4(m_uSkinModel, scmd.model);

                const bool hasBones = scmd.modelAsset->HasSkinning() && scmd.boneMatrices != nullptr && scmd.boneCount > 0;
                if (hasBones && m_uSkinBones >= 0) {
                    const int uploadCount = std::min(scmd.boneCount, assets::kMaxBones);
                    glUniformMatrix4fv(m_uSkinBones, uploadCount, GL_FALSE, glm::value_ptr(scmd.boneMatrices[0]));
                }

                const GpuMaterial* ovMat = scmd.materialOverride;
                const auto& subs = scmd.modelAsset->GetSubMeshes();
                auto drawVmSub = [&](const GpuSubMesh& sub) {
                    m_skinnedShader.SetFloat(m_uSkinUseBones, (hasBones && sub.isSkinned) ? 1.0f : 0.0f);
                    if (ovMat) {
                        const auto& ma = ovMat->asset;
                        if (ovMat->hasAlbedo) ovMat->albedoTex.Bind(0);
                        else scmd.modelAsset->GetSubMeshTexture(sub).Bind(0);
                        if (ovMat->hasNormal) ovMat->normalTex.Bind(2);
                        if (ovMat->hasOrm) ovMat->ormTex.Bind(3);
                        if (ovMat->hasEmissive) ovMat->emissiveTex.Bind(4);

                        const float cutoff = (ma.alphaMode == AlphaMode::Cutout) ? ma.alphaCutoff : 0.0f;
                        m_skinnedShader.SetVec4(m_uSkinPbrParams, {ma.metallic, ma.roughness, cutoff, ovMat->hasNormal ? 1.0f : 0.0f});
                        m_skinnedShader.SetVec4(m_uSkinPbrFlags, {ovMat->hasOrm ? 1.0f : 0.0f, ovMat->hasEmissive ? 1.0f : 0.0f, ma.uvTiling.x, ma.uvTiling.y});
                        m_skinnedShader.SetVec3(m_uSkinEmissiveColor, ma.emissiveColor);
                        m_skinnedShader.SetVec4(m_uSkinTint, ma.baseColor * scmd.tint);
                    } else {
                        scmd.modelAsset->GetSubMeshTexture(sub).Bind(0);
                        m_skinnedShader.SetVec4(m_uSkinPbrParams, {0.15f, 0.55f, 0.0f, 0.0f});
                        m_skinnedShader.SetVec4(m_uSkinPbrFlags, {0.0f, 0.0f, 1.0f, 1.0f});
                        m_skinnedShader.SetVec3(m_uSkinEmissiveColor, {0.0f, 0.0f, 0.0f});
                        m_skinnedShader.SetVec4(m_uSkinTint, sub.baseColor * scmd.tint);
                    }
                    if (sub.doubleSided) glDisable(GL_CULL_FACE);
                    sub.mesh.Draw();
                    if (sub.doubleSided) glEnable(GL_CULL_FACE);
                    ++m_stats.viewmodelDrawCalls;
                };

                if (scmd.subMeshIndex >= 0 && scmd.subMeshIndex < static_cast<int>(subs.size())) {
                    drawVmSub(subs[scmd.subMeshIndex]);
                } else {
                    for (const GpuSubMesh& sub : subs) {
                        drawVmSub(sub);
                    }
                }
            }
            m_litShader.Bind();
        }
    }
}

void ForwardRenderer::DrawHudRect(float cxNdc, float cyNdc, float wNdc, float hNdc, const glm::vec4& color) {
    m_hudShader.SetVec4(m_uHudRect, {cxNdc, cyNdc, wNdc * 0.5f, hNdc * 0.5f});
    m_hudShader.SetVec4(m_uHudColor, color);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

void ForwardRenderer::RenderHud(const HudParams& hud) {
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_hudShader.Bind();
    glBindVertexArray(m_hudVao);

    const float pxX = 2.0f / static_cast<float>(m_viewportWidth);
    const float pxY = 2.0f / static_cast<float>(m_viewportHeight);

    if (hud.isSniperScope && hud.adsAlpha > 0.72f) {
        const float scopeAlpha = std::clamp((hud.adsAlpha - 0.72f) / 0.28f, 0.0f, 1.0f);
        const glm::vec4 lineCol{0.05f, 0.05f, 0.05f, 0.9f * scopeAlpha};
        DrawHudRect(0.0f, 0.0f, 2.0f, pxY * 2.0f, lineCol);
        DrawHudRect(0.0f, 0.0f, pxX * 2.0f, 2.0f, lineCol);
        DrawHudRect(0.0f, 0.0f, pxX * 5.0f, pxY * 5.0f, {0.95f, 0.15f, 0.15f, scopeAlpha});
    } else {
        const float gapPx = 6.0f + hud.spreadDegrees * 8.0f;
        const float lenPx = 10.0f;
        const float thickPx = 2.0f;
        const float alpha = 0.85f * (1.0f - hud.adsAlpha * 0.65f);
        const glm::vec4 crossCol = hud.aimAssistLocked
            ? glm::vec4{1.0f, 0.35f, 0.28f, alpha}
            : glm::vec4{0.92f, 0.97f, 1.0f, alpha};

        if (alpha > 0.05f) {
            DrawHudRect(-(gapPx + lenPx * 0.5f) * pxX, 0.0f, lenPx * pxX, thickPx * pxY, crossCol);
            DrawHudRect( (gapPx + lenPx * 0.5f) * pxX, 0.0f, lenPx * pxX, thickPx * pxY, crossCol);
            DrawHudRect(0.0f, -(gapPx + lenPx * 0.5f) * pxY, thickPx * pxX, lenPx * pxY, crossCol);
            DrawHudRect(0.0f,  (gapPx + lenPx * 0.5f) * pxY, thickPx * pxX, lenPx * pxY, crossCol);
        }
        DrawHudRect(0.0f, 0.0f, 3.0f * pxX, 3.0f * pxY, crossCol);
    }

    if (hud.hitmarkerAlpha > 0.01f) {
        const glm::vec4 hmCol = hud.hitmarkerHeadshot
            ? glm::vec4{1.0f, 0.18f, 0.18f, hud.hitmarkerAlpha}
            : glm::vec4{1.0f, 1.0f, 1.0f, hud.hitmarkerAlpha};
        const float d = 10.0f;
        const float s = 6.0f;
        const float t = 3.0f;
        DrawHudRect(-d * pxX,  d * pxY, s * pxX, t * pxY, hmCol);
        DrawHudRect( d * pxX,  d * pxY, s * pxX, t * pxY, hmCol);
        DrawHudRect(-d * pxX, -d * pxY, s * pxX, t * pxY, hmCol);
        DrawHudRect( d * pxX, -d * pxY, s * pxX, t * pxY, hmCol);
    }

    // Optional legacy bars (disabled when Phase 8 anchored UIRenderer is active)
    if (hud.drawLegacyBars) {
        const float barW = 0.28f;
        const float barH = 0.028f;
        const float barCx = 0.78f;
        const float barCy = -0.88f;
        DrawHudRect(barCx, barCy, barW + 0.01f, barH + 0.01f, {0.06f, 0.07f, 0.10f, 0.75f});

        if (hud.reloading) {
            const float fillW = barW * std::clamp(hud.reloadProgress, 0.0f, 1.0f);
            DrawHudRect(barCx - (barW - fillW) * 0.5f, barCy, fillW, barH, {0.95f, 0.72f, 0.18f, 0.95f});
        } else {
            const float frac = (hud.magSize > 0)
                ? std::clamp(static_cast<float>(hud.ammoInMag) / static_cast<float>(hud.magSize), 0.0f, 1.0f)
                : 0.0f;
            const float fillW = barW * frac;
            const glm::vec4 ammoCol = (frac <= 0.25f)
                ? glm::vec4{0.95f, 0.25f, 0.22f, 0.95f}
                : glm::vec4{0.30f, 0.85f, 0.55f, 0.95f};
            if (fillW > 0.001f) {
                DrawHudRect(barCx - (barW - fillW) * 0.5f, barCy, fillW, barH, ammoCol);
            }
        }

        const float hpW = 0.30f;
        const float hpH = 0.028f;
        const float hpCx = -0.78f;
        const float hpCy = -0.88f;
        DrawHudRect(hpCx, hpCy, hpW + 0.01f, hpH + 0.01f, {0.06f, 0.07f, 0.10f, 0.75f});
        const float hpFrac = std::clamp(hud.playerHealthFrac, 0.0f, 1.0f);
        const float hpFillW = hpW * hpFrac;
        const glm::vec4 hpCol = (hpFrac <= 0.30f)
            ? glm::vec4{0.95f, 0.22f, 0.20f, 0.95f}
            : glm::vec4{0.25f, 0.85f, 0.45f, 0.95f};
        if (hpFillW > 0.001f) {
            DrawHudRect(hpCx - (hpW - hpFillW) * 0.5f, hpCy, hpFillW, hpH, hpCol);
        }
    }

    // Player damage vignette flash
    if (hud.damageFlashAlpha > 0.01f) {
        const glm::vec4 dmgCol{0.85f, 0.08f, 0.08f, 0.32f * hud.damageFlashAlpha};
        DrawHudRect(0.0f,  0.94f, 2.0f, 0.12f, dmgCol);
        DrawHudRect(0.0f, -0.94f, 2.0f, 0.12f, dmgCol);
        DrawHudRect(-0.96f, 0.0f, 0.08f, 2.0f, dmgCol);
        DrawHudRect( 0.96f, 0.0f, 0.08f, 2.0f, dmgCol);
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void ForwardRenderer::RenderTouchHud(const platform::TouchHudState& touchHud) {
    if (!touchHud.visible) {
        return;
    }

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_hudShader.Bind();
    glBindVertexArray(m_hudVao);

    auto drawNormButton = [&](const platform::TouchButtonRect& r, const glm::vec4& col) {
        const float ndcX = r.cx * 2.0f - 1.0f;
        const float ndcY = 1.0f - r.cy * 2.0f;
        DrawHudRect(ndcX, ndcY, r.w * 2.0f, r.h * 2.0f, col);
    };

    // Floating virtual joystick base + thumb knob
    const float jBaseX = touchHud.joystickOrigin.x * 2.0f - 1.0f;
    const float jBaseY = 1.0f - touchHud.joystickOrigin.y * 2.0f;
    const float jSize = touchHud.joystickRadius * 2.2f;
    DrawHudRect(jBaseX, jBaseY, jSize, jSize * 1.35f, {0.85f, 0.90f, 1.0f, touchHud.joystickActive ? 0.24f : 0.12f});

    const float jKnobX = touchHud.joystickCurrent.x * 2.0f - 1.0f;
    const float jKnobY = 1.0f - touchHud.joystickCurrent.y * 2.0f;
    DrawHudRect(jKnobX, jKnobY, 0.11f, 0.16f, {0.95f, 0.98f, 1.0f, touchHud.joystickActive ? 0.55f : 0.25f});

    // Action buttons
    drawNormButton(touchHud.fireBtn,   touchHud.fireDown ? glm::vec4{0.95f, 0.28f, 0.22f, 0.60f} : glm::vec4{0.95f, 0.35f, 0.28f, 0.28f});
    drawNormButton(touchHud.adsBtn,    touchHud.adsDown  ? glm::vec4{0.30f, 0.72f, 0.95f, 0.58f} : glm::vec4{0.30f, 0.72f, 0.95f, 0.24f});
    drawNormButton(touchHud.reloadBtn, {0.95f, 0.78f, 0.25f, 0.24f});
    drawNormButton(touchHud.jumpBtn,   {0.40f, 0.90f, 0.55f, 0.24f});
    drawNormButton(touchHud.switchBtn, {0.75f, 0.80f, 0.90f, 0.22f});
    drawNormButton(touchHud.autoBtn,   touchHud.autoFireEnabled ? glm::vec4{0.25f, 0.90f, 0.45f, 0.50f} : glm::vec4{0.50f, 0.55f, 0.62f, 0.22f});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

} // namespace fps::renderer
