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
#include <stb_image.h>
#include <algorithm>
#include <chrono>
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
uniform mat4 uLightSpaceMatFar;
uniform int uVertexLightCount;
uniform vec4 uVLightPosRange[16];
uniform vec4 uVLightColorInner[16];
uniform vec4 uVLightDirOuter[16];

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
out vec4 vTint;
out vec4 vLightSpacePos;
out vec4 vLightSpacePosFar;
out vec3 vVertexLight;

void main() {
    mat4 model = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
    vec4 worldPos = model * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vec3 wN = normalize(mat3(model) * aNormal);
    vNormal = wN;
    vUV = aUV;
    vTint = aInstTint;
    vLightSpacePos = uLightSpaceMat * worldPos;
    vLightSpacePosFar = uLightSpaceMatFar * worldPos;

    vec3 vLight = vec3(0.0);
    for (int i = 0; i < uVertexLightCount; ++i) {
        vec3 toL = uVLightPosRange[i].xyz - worldPos.xyz;
        float dist = length(toL);
        float range = max(uVLightPosRange[i].w, 0.01);
        if (dist < range && dist > 1e-4) {
            vec3 L = toL / dist;
            float ndl = max(dot(wN, L), 0.0);
            float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
            float atten = (t * t) / (1.0 + 0.15 * dist * dist);
            float spot = 1.0;
            if (uVLightColorInner[i].w > -1.5) {
                float cosTheta = dot(-L, normalize(uVLightDirOuter[i].xyz));
                spot = smoothstep(uVLightDirOuter[i].w, max(uVLightColorInner[i].w, uVLightDirOuter[i].w + 0.001), cosTheta);
            }
            vLight += uVLightColorInner[i].rgb * ndl * atten * spot;
        }
    }
    vVertexLight = vLight;

    gl_Position = uViewProj * worldPos;
}
)";

constexpr const char* kLitInstancedFragmentShader = R"(
in highp vec3 vWorldPos;
in vec3 vNormal;
in highp vec2 vUV;
in vec4 vTint;
in highp vec4 vLightSpacePos;
in highp vec4 vLightSpacePosFar;
in vec3 vVertexLight;

uniform highp vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform sampler2D uAlbedo;
uniform sampler2D uLightmap;
uniform sampler2D uNormalMap;
uniform sampler2D uOrmMap;
uniform sampler2D uEmissiveMap;
uniform highp sampler2D uShadowMap;
uniform highp sampler2D uShadowMapFar;
uniform highp vec4 uShadowCascadeParams; // x=nearDist, y=farDist
uniform samplerCube uEnvMap;
uniform float uUseLightmap;
uniform float uUseShadows;
uniform highp vec4 uLightmapBounds; // xy = minXZ, zw = invSizeXZ (z > 0 enables world-space XZ lightmap)
uniform vec4 uPbrParams;      // x=metallic, y=roughness, z=alphaCutoff, w=useNormalMap
uniform vec4 uPbrFlags;       // x=useOrmMap, y=useEmissiveMap, z=uvTileX, w=uvTileY
uniform vec3 uEmissiveColor;
uniform vec4 uEnvSkyColor;     // rgb=zenith, w=ambientIntensity
uniform vec4 uEnvHorizonColor; // rgb=horizon, w=reflectionIntensity
uniform vec4 uEnvGroundColor;  // rgb=ground, w=maxEnvMip
uniform vec4 uFogParams;       // rgb=fogColor, w=fogEnabled
uniform highp vec4 uFogRange;  // x=fogStart, y=fogEnd
uniform vec4 uTonemapParams;   // x=enabled, y=exposure, z=saturation, w=temperature
uniform mat4 uInvViewRot;      // Identity in world pass; transpose(mat3(view)) in viewmodel pass
uniform float uUseProbe;
uniform vec3 uProbeFaces[6];
uniform float uProbeSkyVis;
uniform int uPixelLightCount;
uniform highp vec4 uPLightPosRange[16];
uniform vec4 uPLightColorInner[16];
uniform vec4 uPLightDirOuter[16];

out vec4 FragColor;

float SampleShadowNearPCF(highp vec4 lightSpacePos, float ndotl) {
    highp vec3 proj = lightSpacePos.xyz / max(lightSpacePos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) {
        return -1.0;
    }
    highp float bias = max(0.0022 * (1.0 - ndotl), 0.00055);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            highp float pcfDepth = texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r;
            shadow += (proj.z - bias > pcfDepth) ? 1.0 : 0.0;
        }
    }
    return shadow * (1.0 / 9.0);
}

float SampleShadowFarPCF(highp vec4 lightSpacePos, float ndotl) {
    highp vec3 proj = lightSpacePos.xyz / max(lightSpacePos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) {
        return -1.0;
    }
    highp float bias = max(0.0034 * (1.0 - ndotl), 0.00085);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMapFar, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            highp float pcfDepth = texture(uShadowMapFar, proj.xy + vec2(float(x), float(y)) * texelSize).r;
            shadow += (proj.z - bias > pcfDepth) ? 1.0 : 0.0;
        }
    }
    return shadow * (1.0 / 9.0);
}

float SampleShadowPCF(highp vec4 nearPos, highp vec4 farPos, float ndotl) {
    highp float nearDist = max(uShadowCascadeParams.x, 2.0);
    highp float farDist = max(uShadowCascadeParams.y, nearDist + 2.0);
    highp float camDist = length(vWorldPos - uCameraPos);
    if (camDist >= farDist) {
        return 0.0;
    }
    float fadeOut = 1.0 - smoothstep(farDist * 0.85, farDist, camDist);
    if (camDist < nearDist * 0.82) {
        float sNear = SampleShadowNearPCF(nearPos, ndotl);
        if (sNear >= 0.0) return sNear * fadeOut;
    }
    float sFar = SampleShadowFarPCF(farPos, ndotl);
    if (camDist < nearDist) {
        float sNear = SampleShadowNearPCF(nearPos, ndotl);
        if (sNear >= 0.0 && sFar >= 0.0) {
            float blend = smoothstep(nearDist * 0.82, nearDist, camDist);
            return mix(sNear, sFar, blend) * fadeOut;
        }
        if (sNear >= 0.0) return sNear * fadeOut;
    }
    return (sFar >= 0.0) ? (sFar * fadeOut) : 0.0;
}

vec3 PerturbNormal(vec3 N, highp vec3 worldPos, highp vec2 uv) {
    vec3 mapN = texture(uNormalMap, uv).xyz * 2.0 - 1.0;
    // Textures load top-down (v=0 at top, +v down); flip Y for OpenGL/glTF tangent-space normal maps (+Y up)
    mapN.y = -mapN.y;
    highp vec3 dp1 = dFdx(worldPos);
    highp vec3 dp2 = dFdy(worldPos);
    highp vec2 duv1 = dFdx(uv);
    highp vec2 duv2 = dFdy(uv);
    highp vec3 hN = N;
    highp vec3 dp2perp = cross(dp2, hN);
    highp vec3 dp1perp = cross(hN, dp1);
    highp vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    highp vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    highp float maxLen2 = max(dot(T, T), dot(B, B));
    if (maxLen2 < 1e-24) {
        return N;
    }
    highp float invmax = inversesqrt(maxLen2);
    highp mat3 TBN = mat3(T * invmax, B * invmax, hN);
    highp vec3 hMapN = mapN;
    return normalize(vec3(TBN * hMapN));
}

void main() {
    // Complementary 4x4 Bayer screen-door LOD cross-fade encoded in vTint.a:
    //   +(2.0 + t): fading OUT at lodMax | -(2.0 + t): complementary fading IN at lodMin
    float rawTintA = vTint.a;
    if (abs(rawTintA) > 1.5) {
        float lodFade = abs(rawTintA) - 2.0;
        ivec2 px = ivec2(gl_FragCoord.xy) & 3;
        int bIdx = px.y * 4 + px.x;
        const float bayer16[16] = float[16](
            0.0625, 0.5625, 0.1875, 0.6875,
            0.8125, 0.3125, 0.9375, 0.4375,
            0.2500, 0.7500, 0.1250, 0.6250,
            1.0000, 0.5000, 0.8750, 0.3750
        );
        float thresh = bayer16[bIdx];
        if (rawTintA > 0.0) {
            if (thresh > lodFade) discard;
        } else {
            if ((1.0 - thresh) >= lodFade) discard;
        }
        rawTintA = 1.0;
    }

    highp vec2 tiledUV = vUV * uPbrFlags.zw;
    vec4 tex = texture(uAlbedo, tiledUV);
    float alpha = tex.a * rawTintA;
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
    vec3 V = normalize(uCameraPos - vWorldPos);
    float ndotv = max(dot(N, V), 0.001);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    float a = roughness * roughness;
    float a2 = a * a;

    vec3 direct = vec3(0.0);
    vec3 ambient;
    float iblVis = 1.0;
    if (uUseLightmap > 0.5) {
        vec2 lmUV = (uLightmapBounds.z > 0.0)
            ? clamp((vWorldPos.xz - uLightmapBounds.xy) * uLightmapBounds.zw, vec2(0.002), vec2(0.998))
            : fract(vUV);
        vec3 baked = texture(uLightmap, lmUV).rgb;
        ambient = albedo * baked * 1.25 * (1.0 - metallic * 0.45) * ao;
        iblVis = clamp(dot(baked, vec3(0.299, 0.587, 0.114)) * 1.25, 0.08, 1.0);
    } else {
        vec3 L = normalize(-uLightDir);
        vec3 H = normalize(L + V);

        float ndotl = max(dot(N, L), 0.0);
        float ndoth = max(dot(N, H), 0.0);
        float vdoth = max(dot(V, H), 0.0);

        // Mobile PBR-Lite GGX specular + Schlick Fresnel
        float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
        float D = a2 / (3.14159265 * denom * denom + 0.0005);
        vec3 F = F0 + (1.0 - F0) * pow(1.0 - vdoth, 5.0);
        float k = (roughness + 1.0);
        float gK = (k * k) * 0.125;
        float G = (ndotl / (ndotl * (1.0 - gK) + gK)) * (ndotv / (ndotv * (1.0 - gK) + gK));
        vec3 spec = (D * G * F) / (4.0 * ndotv * ndotl + 0.001);

        vec3 kD = (1.0 - F) * (1.0 - metallic);
        float shadow = (uUseShadows > 0.5) ? SampleShadowPCF(vLightSpacePos, vLightSpacePosFar, ndotl) : 0.0;
        float sunVis = (uUseProbe > 0.5) ? clamp(uProbeSkyVis, 0.0, 1.0) : 1.0;
        direct = (kD * albedo / 3.14159265 + spec) * uLightColor * ndotl * 2.1 * (1.0 - shadow * 0.72) * sunVis;

        if (uUseProbe > 0.5) {
            vec3 wN = normalize(mat3(uInvViewRot) * N);
            vec3 n2 = wN * wN;
            vec3 probeIrr =
                n2.x * (wN.x >= 0.0 ? uProbeFaces[0] : uProbeFaces[1]) +
                n2.y * (wN.y >= 0.0 ? uProbeFaces[2] : uProbeFaces[3]) +
                n2.z * (wN.z >= 0.0 ? uProbeFaces[4] : uProbeFaces[5]);
            ambient = albedo * probeIrr * (1.05 * uEnvSkyColor.w) * (1.0 - metallic * 0.55) * ao;
            iblVis = mix(0.10, 1.0, clamp(uProbeSkyVis, 0.0, 1.0));
        } else {
            vec3 wN = normalize(mat3(uInvViewRot) * N);
            vec3 skyGrad = mix(uEnvHorizonColor.rgb, uEnvSkyColor.rgb, clamp(wN.y, 0.0, 1.0));
            vec3 env = mix(skyGrad, uEnvGroundColor.rgb, clamp(-wN.y, 0.0, 1.0));
            ambient = albedo * env * (0.48 * uEnvSkyColor.w) * (1.0 - metallic * 0.65) * ao;
        }
    }

    // Dynamic realtime lamps (per-pixel & per-vertex) affect both baked and dynamic surfaces
    // Mixed lights encode negative range in w so baked static surfaces skip them (no double-lighting)
    vec3 dynKD = vec3(1.0 - metallic);
    for (int i = 0; i < uPixelLightCount; ++i) {
        if (uPLightPosRange[i].w < 0.0 && uUseLightmap > 0.5) continue;
        vec3 toL = uPLightPosRange[i].xyz - vWorldPos;
        float dist = length(toL);
        float range = max(abs(uPLightPosRange[i].w), 0.01);
        if (dist < range && dist > 1e-4) {
            vec3 plL = toL / dist;
            float pNdotL = max(dot(N, plL), 0.0);
            if (pNdotL > 0.0) {
                float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
                float atten = (t * t) / (1.0 + 0.15 * dist * dist);
                float spot = 1.0;
                if (uPLightColorInner[i].w > -1.5) {
                    float cosTheta = dot(-plL, normalize(uPLightDirOuter[i].xyz));
                    spot = smoothstep(uPLightDirOuter[i].w, max(uPLightColorInner[i].w, uPLightDirOuter[i].w + 0.001), cosTheta);
                }
                vec3 plH = normalize(plL + V);
                float pNdotH = max(dot(N, plH), 0.0);
                float pDenom = (pNdotH * pNdotH * (a2 - 1.0) + 1.0);
                float pD = a2 / (3.14159265 * pDenom * pDenom + 0.0005);
                vec3 plSpec = (pD * F0) * 0.25;
                direct += (dynKD * albedo / 3.14159265 + plSpec) * uPLightColorInner[i].rgb * pNdotL * atten * spot * 2.2;
            }
        }
    }
    direct += (albedo / 3.14159265) * vVertexLight * 2.0;

    // Specular IBL Reflection from mipmapped sky/environment cubemap
    vec3 R = normalize(mat3(uInvViewRot) * reflect(-V, N));
    vec3 envSpec = textureLod(uEnvMap, R, roughness * uEnvGroundColor.w).rgb;
    vec3 F_ibl = F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(1.0 - ndotv, 5.0);
    vec3 iblSpec = envSpec * F_ibl * uEnvHorizonColor.w * iblVis * ao;

    vec3 emissive = uEmissiveColor;
    if (uPbrFlags.y > 0.5) {
        emissive *= texture(uEmissiveMap, tiledUV).rgb;
    }

    vec3 color = ambient + direct + iblSpec + emissive;
    if (uFogParams.w > 0.5) {
        float dist = length(uCameraPos - vWorldPos);
        float fogT = clamp((dist - uFogRange.x) / max(uFogRange.y - uFogRange.x, 0.01), 0.0, 1.0);
        color = mix(color, uFogParams.rgb, fogT * fogT);
    }
    // ACES Filmic tonemapping + configurable warm-highlight / cool-shadow color grading
    if (uTonemapParams.x > 0.5) {
        vec3 x = max(color, vec3(0.0)) * uTonemapParams.y;
        vec3 tm = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        float luma = dot(tm, vec3(0.2126, 0.7152, 0.0722));
        vec3 graded = mix(vec3(luma), tm, uTonemapParams.z);
        vec3 cool = mix(vec3(1.0), vec3(0.97, 0.99, 1.03), uTonemapParams.w);
        vec3 warm = mix(vec3(1.0), vec3(1.02, 1.00, 0.97), uTonemapParams.w);
        color = clamp(mix(graded * cool, graded * warm, smoothstep(0.15, 0.85, luma)), 0.0, 1.0);
    }
    FragColor = vec4(color, alpha);
}
)";

constexpr const char* kSkinnedVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in uvec4 aBoneIndices;
layout(location = 4) in vec4 aBoneWeights;
layout(location = 5) in vec2 aUV2;
layout(location = 6) in vec4 aInstM0;
layout(location = 7) in vec4 aInstM1;
layout(location = 8) in vec4 aInstM2;
layout(location = 9) in vec4 aInstM3;
layout(location = 10) in vec4 aInstTint;
layout(location = 11) in vec4 aInstLmST;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMat;
uniform mat4 uLightSpaceMatFar;
uniform mat4 uModel;
uniform vec4 uTint;
uniform float uUseSkinning;
uniform float uUseInstancing;
layout(std140) uniform BoneBlock {
    mat4 uBones[128];
};
uniform vec4 uLightmapST;
uniform int uVertexLightCount;
uniform vec4 uVLightPosRange[16];
uniform vec4 uVLightColorInner[16];
uniform vec4 uVLightDirOuter[16];

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
out vec2 vUV2;
out vec4 vTint;
out vec4 vLightSpacePos;
out vec4 vLightSpacePosFar;
out vec3 vVertexLight;

void main() {
    mat4 worldMat;
    vec4 lmST;
    if (uUseInstancing > 0.5) {
        worldMat = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
        lmST = aInstLmST;
        vTint = aInstTint;
    } else {
        mat4 skinMat = mat4(1.0);
        if (uUseSkinning > 0.5) {
            float wSum = aBoneWeights.x + aBoneWeights.y + aBoneWeights.z + aBoneWeights.w;
            if (wSum > 0.0001) {
                skinMat =
                    uBones[min(aBoneIndices.x, 127u)] * aBoneWeights.x +
                    uBones[min(aBoneIndices.y, 127u)] * aBoneWeights.y +
                    uBones[min(aBoneIndices.z, 127u)] * aBoneWeights.z +
                    uBones[min(aBoneIndices.w, 127u)] * aBoneWeights.w;
            }
        }
        worldMat = uModel * skinMat;
        lmST = uLightmapST;
        vTint = uTint;
    }
    vec4 worldPos = worldMat * vec4(aPos, 1.0);
    vWorldPos = worldPos.xyz;
    vec3 wN = normalize(mat3(worldMat) * aNormal);
    vNormal = wN;
    vUV = aUV;
    vUV2 = aUV2 * lmST.xy + lmST.zw;
    vLightSpacePos = uLightSpaceMat * worldPos;
    vLightSpacePosFar = uLightSpaceMatFar * worldPos;

    vec3 vLight = vec3(0.0);
    for (int i = 0; i < uVertexLightCount; ++i) {
        vec3 toL = uVLightPosRange[i].xyz - worldPos.xyz;
        float dist = length(toL);
        float range = max(uVLightPosRange[i].w, 0.01);
        if (dist < range && dist > 1e-4) {
            vec3 L = toL / dist;
            float ndl = max(dot(wN, L), 0.0);
            float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
            float atten = (t * t) / (1.0 + 0.15 * dist * dist);
            float spot = 1.0;
            if (uVLightColorInner[i].w > -1.5) {
                float cosTheta = dot(-L, normalize(uVLightDirOuter[i].xyz));
                spot = smoothstep(uVLightDirOuter[i].w, max(uVLightColorInner[i].w, uVLightDirOuter[i].w + 0.001), cosTheta);
            }
            vLight += uVLightColorInner[i].rgb * ndl * atten * spot;
        }
    }
    vVertexLight = vLight;

    gl_Position = uViewProj * worldPos;
}
)";

constexpr const char* kSkinnedFragmentShader = R"(
in highp vec3 vWorldPos;
in vec3 vNormal;
in highp vec2 vUV;
in highp vec2 vUV2;
in vec4 vTint;
in highp vec4 vLightSpacePos;
in highp vec4 vLightSpacePosFar;
in vec3 vVertexLight;

uniform highp vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform sampler2D uAlbedo;
uniform sampler2D uLightmap;
uniform float uUseLightmap;
uniform sampler2D uNormalMap;
uniform sampler2D uOrmMap;
uniform sampler2D uEmissiveMap;
uniform highp sampler2D uShadowMap;
uniform highp sampler2D uShadowMapFar;
uniform highp vec4 uShadowCascadeParams; // x=nearDist, y=farDist
uniform samplerCube uEnvMap;
uniform float uUseShadows;
uniform vec4 uPbrParams;     // x=metallic, y=roughness, z=alphaCutoff, w=useNormalMap
uniform vec4 uPbrFlags;      // x=useOrmMap, y=useEmissiveMap, z=uvTileX, w=uvTileY
uniform vec3 uEmissiveColor;
uniform vec4 uEnvSkyColor;     // rgb=zenith, w=ambientIntensity
uniform vec4 uEnvHorizonColor; // rgb=horizon, w=reflectionIntensity
uniform vec4 uEnvGroundColor;  // rgb=ground, w=maxEnvMip
uniform vec4 uFogParams;       // rgb=fogColor, w=fogEnabled
uniform highp vec4 uFogRange;  // x=fogStart, y=fogEnd
uniform vec4 uTonemapParams;   // x=enabled, y=exposure, z=saturation, w=temperature
uniform mat4 uInvViewRot;      // Identity in world pass; transpose(mat3(view)) in viewmodel pass
uniform float uUseProbe;
uniform vec3 uProbeFaces[6];
uniform float uProbeSkyVis;
uniform int uPixelLightCount;
uniform highp vec4 uPLightPosRange[16];
uniform vec4 uPLightColorInner[16];
uniform vec4 uPLightDirOuter[16];

out vec4 FragColor;

vec3 PerturbSkinNormal(vec3 N, highp vec3 worldPos, highp vec2 uv) {
    vec3 mapN = texture(uNormalMap, uv).xyz * 2.0 - 1.0;
    mapN.y = -mapN.y;
    highp vec3 dp1 = dFdx(worldPos);
    highp vec3 dp2 = dFdy(worldPos);
    highp vec2 duv1 = dFdx(uv);
    highp vec2 duv2 = dFdy(uv);
    highp vec3 hN = N;
    highp vec3 dp2perp = cross(dp2, hN);
    highp vec3 dp1perp = cross(hN, dp1);
    highp vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    highp vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
    highp float maxLen2 = max(dot(T, T), dot(B, B));
    if (maxLen2 < 1e-24) {
        return N;
    }
    highp float invmax = inversesqrt(maxLen2);
    highp mat3 TBN = mat3(T * invmax, B * invmax, hN);
    highp vec3 hMapN = mapN;
    return normalize(vec3(TBN * hMapN));
}

float SampleSkinShadowNearPCF(highp vec4 lightSpacePos, float ndotl) {
    highp vec3 proj = lightSpacePos.xyz / max(lightSpacePos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) {
        return -1.0;
    }
    highp float bias = max(0.0022 * (1.0 - ndotl), 0.00055);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            highp float pcfDepth = texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r;
            shadow += (proj.z - bias > pcfDepth) ? 1.0 : 0.0;
        }
    }
    return shadow * (1.0 / 9.0);
}

float SampleSkinShadowFarPCF(highp vec4 lightSpacePos, float ndotl) {
    highp vec3 proj = lightSpacePos.xyz / max(lightSpacePos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) {
        return -1.0;
    }
    highp float bias = max(0.0034 * (1.0 - ndotl), 0.00085);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMapFar, 0));
    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x) {
        for (int y = -1; y <= 1; ++y) {
            highp float pcfDepth = texture(uShadowMapFar, proj.xy + vec2(float(x), float(y)) * texelSize).r;
            shadow += (proj.z - bias > pcfDepth) ? 1.0 : 0.0;
        }
    }
    return shadow * (1.0 / 9.0);
}

float SampleSkinShadowPCF(highp vec4 nearPos, highp vec4 farPos, float ndotl) {
    highp float nearDist = max(uShadowCascadeParams.x, 2.0);
    highp float farDist = max(uShadowCascadeParams.y, nearDist + 2.0);
    highp float camDist = length(vWorldPos - uCameraPos);
    if (camDist >= farDist) {
        return 0.0;
    }
    float fadeOut = 1.0 - smoothstep(farDist * 0.85, farDist, camDist);
    if (camDist < nearDist * 0.82) {
        float sNear = SampleSkinShadowNearPCF(nearPos, ndotl);
        if (sNear >= 0.0) return sNear * fadeOut;
    }
    float sFar = SampleSkinShadowFarPCF(farPos, ndotl);
    if (camDist < nearDist) {
        float sNear = SampleSkinShadowNearPCF(nearPos, ndotl);
        if (sNear >= 0.0 && sFar >= 0.0) {
            float blend = smoothstep(nearDist * 0.82, nearDist, camDist);
            return mix(sNear, sFar, blend) * fadeOut;
        }
        if (sNear >= 0.0) return sNear * fadeOut;
    }
    return (sFar >= 0.0) ? (sFar * fadeOut) : 0.0;
}

void main() {
    // Complementary 4x4 Bayer screen-door LOD cross-fade encoded in vTint.a:
    //   +(2.0 + t): fading OUT at lodMax | -(2.0 + t): complementary fading IN at lodMin
    float rawTintA = vTint.a;
    if (abs(rawTintA) > 1.5) {
        float lodFade = abs(rawTintA) - 2.0;
        ivec2 px = ivec2(gl_FragCoord.xy) & 3;
        int bIdx = px.y * 4 + px.x;
        const float bayer16[16] = float[16](
            0.0625, 0.5625, 0.1875, 0.6875,
            0.8125, 0.3125, 0.9375, 0.4375,
            0.2500, 0.7500, 0.1250, 0.6250,
            1.0000, 0.5000, 0.8750, 0.3750
        );
        float thresh = bayer16[bIdx];
        if (rawTintA > 0.0) {
            if (thresh > lodFade) discard;
        } else {
            if ((1.0 - thresh) >= lodFade) discard;
        }
        rawTintA = 1.0;
    }

    highp vec2 tiledUV = vUV * uPbrFlags.zw;
    vec4 tex = texture(uAlbedo, tiledUV);
    float alpha = tex.a * rawTintA;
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

    vec3 albedo = tex.rgb * vTint.rgb;
    vec3 V = normalize(uCameraPos - vWorldPos);
    float ndotv = max(dot(N, V), 0.001);
    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    float a = roughness * roughness;
    float a2 = a * a;

    vec3 direct = vec3(0.0);
    vec3 ambient;
    float iblVis = 1.0;
    if (uUseLightmap > 0.5) {
        vec3 baked = texture(uLightmap, clamp(vUV2, vec2(0.001), vec2(0.999))).rgb;
        ambient = albedo * baked * 1.25 * (1.0 - metallic * 0.45) * ao;
        iblVis = clamp(dot(baked, vec3(0.299, 0.587, 0.114)) * 1.25, 0.08, 1.0);
    } else {
        vec3 L = normalize(-uLightDir);
        vec3 H = normalize(L + V);

        float ndotl = max(dot(N, L), 0.0);
        float ndoth = max(dot(N, H), 0.0);
        float vdoth = max(dot(V, H), 0.0);

        float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
        float D = a2 / (3.14159265 * denom * denom + 0.0005);
        vec3 F = F0 + (1.0 - F0) * pow(1.0 - vdoth, 5.0);
        float k = (roughness + 1.0);
        float gK = (k * k) * 0.125;
        float G = (ndotl / (ndotl * (1.0 - gK) + gK)) * (ndotv / (ndotv * (1.0 - gK) + gK));
        vec3 spec = (D * G * F) / (4.0 * ndotv * ndotl + 0.001);

        vec3 kD = (1.0 - F) * (1.0 - metallic);
        float shadow = (uUseShadows > 0.5) ? SampleSkinShadowPCF(vLightSpacePos, vLightSpacePosFar, ndotl) : 0.0;
        float sunVis = (uUseProbe > 0.5) ? clamp(uProbeSkyVis, 0.0, 1.0) : 1.0;
        direct = (kD * albedo / 3.14159265 + spec) * uLightColor * ndotl * 2.1 * (1.0 - shadow * 0.70) * sunVis;

        if (uUseProbe > 0.5) {
            vec3 wN = normalize(mat3(uInvViewRot) * N);
            vec3 n2 = wN * wN;
            vec3 probeIrr =
                n2.x * (wN.x >= 0.0 ? uProbeFaces[0] : uProbeFaces[1]) +
                n2.y * (wN.y >= 0.0 ? uProbeFaces[2] : uProbeFaces[3]) +
                n2.z * (wN.z >= 0.0 ? uProbeFaces[4] : uProbeFaces[5]);
            ambient = albedo * probeIrr * (1.05 * uEnvSkyColor.w) * (1.0 - metallic * 0.55) * ao;
            iblVis = mix(0.10, 1.0, clamp(uProbeSkyVis, 0.0, 1.0));
        } else {
            vec3 wN = normalize(mat3(uInvViewRot) * N);
            vec3 skyGrad = mix(uEnvHorizonColor.rgb, uEnvSkyColor.rgb, clamp(wN.y, 0.0, 1.0));
            vec3 env = mix(skyGrad, uEnvGroundColor.rgb, clamp(-wN.y, 0.0, 1.0));
            ambient = albedo * env * (0.48 * uEnvSkyColor.w) * (1.0 - metallic * 0.65) * ao;
        }
    }

    // Dynamic realtime lamps (per-pixel & per-vertex) affect both baked and dynamic surfaces
    // Mixed lights encode negative range in w so baked static surfaces skip them (no double-lighting)
    vec3 dynKD = vec3(1.0 - metallic);
    for (int i = 0; i < uPixelLightCount; ++i) {
        if (uPLightPosRange[i].w < 0.0 && uUseLightmap > 0.5) continue;
        vec3 toL = uPLightPosRange[i].xyz - vWorldPos;
        float dist = length(toL);
        float range = max(abs(uPLightPosRange[i].w), 0.01);
        if (dist < range && dist > 1e-4) {
            vec3 plL = toL / dist;
            float pNdotL = max(dot(N, plL), 0.0);
            if (pNdotL > 0.0) {
                float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
                float atten = (t * t) / (1.0 + 0.15 * dist * dist);
                float spot = 1.0;
                if (uPLightColorInner[i].w > -1.5) {
                    float cosTheta = dot(-plL, normalize(uPLightDirOuter[i].xyz));
                    spot = smoothstep(uPLightDirOuter[i].w, max(uPLightColorInner[i].w, uPLightDirOuter[i].w + 0.001), cosTheta);
                }
                vec3 plH = normalize(plL + V);
                float pNdotH = max(dot(N, plH), 0.0);
                float pDenom = (pNdotH * pNdotH * (a2 - 1.0) + 1.0);
                float pD = a2 / (3.14159265 * pDenom * pDenom + 0.0005);
                vec3 plSpec = (pD * F0) * 0.25;
                direct += (dynKD * albedo / 3.14159265 + plSpec) * uPLightColorInner[i].rgb * pNdotL * atten * spot * 2.2;
            }
        }
    }
    direct += (albedo / 3.14159265) * vVertexLight * 2.0;

    // Specular IBL Reflection from mipmapped sky/environment cubemap
    vec3 R = normalize(mat3(uInvViewRot) * reflect(-V, N));
    vec3 envSpec = textureLod(uEnvMap, R, roughness * uEnvGroundColor.w).rgb;
    vec3 F_ibl = F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(1.0 - ndotv, 5.0);
    vec3 iblSpec = envSpec * F_ibl * uEnvHorizonColor.w * iblVis * ao;

    vec3 emissive = uEmissiveColor;
    if (uPbrFlags.y > 0.5) {
        emissive *= texture(uEmissiveMap, tiledUV).rgb;
    }

    vec3 color = ambient + direct + iblSpec + emissive;
    if (uFogParams.w > 0.5) {
        float dist = length(uCameraPos - vWorldPos);
        float fogT = clamp((dist - uFogRange.x) / max(uFogRange.y - uFogRange.x, 0.01), 0.0, 1.0);
        color = mix(color, uFogParams.rgb, fogT * fogT);
    }
    // ACES Filmic tonemapping + configurable warm-highlight / cool-shadow color grading
    if (uTonemapParams.x > 0.5) {
        vec3 x = max(color, vec3(0.0)) * uTonemapParams.y;
        vec3 tm = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        float luma = dot(tm, vec3(0.2126, 0.7152, 0.0722));
        vec3 graded = mix(vec3(luma), tm, uTonemapParams.z);
        vec3 cool = mix(vec3(1.0), vec3(0.97, 0.99, 1.03), uTonemapParams.w);
        vec3 warm = mix(vec3(1.0), vec3(1.02, 1.00, 0.97), uTonemapParams.w);
        color = clamp(mix(graded * cool, graded * warm, smoothstep(0.15, 0.85, luma)), 0.0, 1.0);
    }
    FragColor = vec4(color, alpha);
}
)";

// Dedicated Mobile-Friendly Diffuse + Lightmap shaders (No Normal/Spec/IBL; opaque variant has zero discard for Early-Z)
constexpr const char* kMobileDiffuseVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 5) in vec2 aUV2;
layout(location = 6) in vec4 aInstM0;
layout(location = 7) in vec4 aInstM1;
layout(location = 8) in vec4 aInstM2;
layout(location = 9) in vec4 aInstM3;
layout(location = 10) in vec4 aInstTint;
layout(location = 11) in vec4 aInstLmST;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMat;
uniform mat4 uLightSpaceMatFar;
uniform vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform float uUseLightmap;
uniform vec4 uUvTiling;
uniform vec4 uEnvSkyColor;     // rgb=zenith, w=ambientIntensity
uniform vec4 uEnvHorizonColor; // rgb=horizon
uniform vec4 uEnvGroundColor;  // rgb=ground
uniform vec4 uFogParams;       // rgb=fogColor, w=fogEnabled
uniform vec4 uFogRange;        // x=fogStart, y=fogEnd
uniform int uVertexLightCount;
uniform vec4 uVLightPosRange[16];
uniform vec4 uVLightColorInner[16];
uniform vec4 uVLightDirOuter[16];

out highp vec3 vWorldPos;
out vec2 vUV;
out vec2 vRawUV;
out vec2 vUV2;
out vec4 vTint;
out vec3 vVertLight;
out vec3 vSunDirect;
out float vNdotL;
out highp vec4 vLightSpacePos;
out highp vec4 vLightSpacePosFar;
out float vFogFactor;

void main() {
    mat4 worldMat = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
    vec4 worldPos = worldMat * vec4(aPos, 1.0);
    vec3 wN = normalize(mat3(worldMat) * aNormal);
    vWorldPos = worldPos.xyz;
    vRawUV = aUV;
    vUV = aUV * uUvTiling.xy;
    vUV2 = aUV2 * aInstLmST.xy + aInstLmST.zw;
    vTint = aInstTint;
    vLightSpacePos = uLightSpaceMat * worldPos;
    vLightSpacePosFar = uLightSpaceMatFar * worldPos;

    vec3 vLight = vec3(0.0);
    for (int i = 0; i < uVertexLightCount; ++i) {
        vec3 toL = uVLightPosRange[i].xyz - worldPos.xyz;
        float dist = length(toL);
        float range = max(abs(uVLightPosRange[i].w), 0.01);
        if (uVLightPosRange[i].w < 0.0 && uUseLightmap > 0.5) continue;
        if (dist < range && dist > 1e-4) {
            vec3 L = toL / dist;
            float ndl = max(dot(wN, L), 0.0);
            float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
            float atten = (t * t) / (1.0 + 0.15 * dist * dist);
            float spot = 1.0;
            if (uVLightColorInner[i].w > -1.5) {
                float cosTheta = dot(-L, normalize(uVLightDirOuter[i].xyz));
                spot = smoothstep(uVLightDirOuter[i].w, max(uVLightColorInner[i].w, uVLightDirOuter[i].w + 0.001), cosTheta);
            }
            vLight += uVLightColorInner[i].rgb * (ndl * atten * spot * 0.63661977);
        }
    }
    vec3 sunDirect = vec3(0.0);
    float ndotl = 0.0;
    if (uUseLightmap < 0.5) {
        vec3 L = normalize(-uLightDir);
        ndotl = max(dot(wN, L), 0.0);
        vec3 skyGrad = mix(uEnvHorizonColor.rgb, uEnvSkyColor.rgb, clamp(wN.y, 0.0, 1.0));
        vec3 env = mix(skyGrad, uEnvGroundColor.rgb, clamp(-wN.y, 0.0, 1.0));
        vLight += env * (0.48 * uEnvSkyColor.w);
        sunDirect = uLightColor * (ndotl * 0.66845076);
    }
    vVertLight = vLight;
    vSunDirect = sunDirect;
    vNdotL = ndotl;

    float fogF = 0.0;
    if (uFogParams.w > 0.5) {
        float dist = length(uCameraPos - worldPos.xyz);
        float fogT = clamp((dist - uFogRange.x) / max(uFogRange.y - uFogRange.x, 0.01), 0.0, 1.0);
        fogF = fogT * fogT;
    }
    vFogFactor = fogF;

    gl_Position = uViewProj * worldPos;
}
)";

constexpr const char* kMobileDiffuseFragmentShader = R"(
in highp vec3 vWorldPos;
in highp vec2 vUV;
in highp vec2 vRawUV;
in highp vec2 vUV2;
in vec4 vTint;
in vec3 vVertLight;
in vec3 vSunDirect;
in float vNdotL;
in highp vec4 vLightSpacePos;
in highp vec4 vLightSpacePosFar;
in float vFogFactor;

uniform highp vec3 uCameraPos;
uniform sampler2D uAlbedo;
uniform sampler2D uLightmap;
uniform highp sampler2D uShadowMap;
uniform highp sampler2D uShadowMapFar;
uniform highp vec4 uShadowCascadeParams;
uniform highp float uUseShadows;
uniform highp float uUseLightmap;
uniform vec3 uEmissiveColor;
uniform vec3 uFogColor;
uniform vec4 uTonemapParams;

out vec4 FragColor;

float SampleMobShadowNear(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0022 * (1.0 - ndotl), 0.00055);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleMobShadowFar(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0034 * (1.0 - ndotl), 0.00085);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMapFar, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMapFar, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleMobShadowPCF(highp vec4 nearPos, highp vec4 farPos, float ndotl) {
    highp float nearDist = max(uShadowCascadeParams.x, 2.0);
    highp float farDist = max(uShadowCascadeParams.y, nearDist + 2.0);
    highp float camDist = length(vWorldPos - uCameraPos);
    if (camDist >= farDist) return 0.0;
    float fadeOut = 1.0 - smoothstep(farDist * 0.85, farDist, camDist);
    if (camDist < nearDist * 0.82) {
        float sn = SampleMobShadowNear(nearPos, ndotl);
        if (sn >= 0.0) return sn * fadeOut;
    }
    float sf = SampleMobShadowFar(farPos, ndotl);
    if (camDist < nearDist) {
        float sn = SampleMobShadowNear(nearPos, ndotl);
        if (sn >= 0.0 && sf >= 0.0) return mix(sn, sf, smoothstep(nearDist * 0.82, nearDist, camDist)) * fadeOut;
        if (sn >= 0.0) return sn * fadeOut;
    }
    return (sf >= 0.0) ? (sf * fadeOut) : 0.0;
}

void main() {
    vec3 albedo = texture(uAlbedo, vUV).rgb * vTint.rgb;
    vec3 lighting;
    if (uUseLightmap > 0.5) {
        lighting = texture(uLightmap, clamp(vUV2, vec2(0.001), vec2(0.999))).rgb * 1.25 + vVertLight;
    } else {
        float shadow = (uUseShadows > 0.5) ? SampleMobShadowPCF(vLightSpacePos, vLightSpacePosFar, vNdotL) : 0.0;
        lighting = vVertLight + vSunDirect * (1.0 - shadow * 0.72);
    }
    vec3 color = albedo * lighting + uEmissiveColor;
    color = mix(color, uFogColor, vFogFactor);
    if (uTonemapParams.x > 0.5) {
        vec3 x = max(color, vec3(0.0)) * uTonemapParams.y;
        vec3 tm = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        float luma = dot(tm, vec3(0.2126, 0.7152, 0.0722));
        vec3 graded = mix(vec3(luma), tm, uTonemapParams.z);
        vec3 cool = mix(vec3(1.0), vec3(0.97, 0.99, 1.03), uTonemapParams.w);
        vec3 warm = mix(vec3(1.0), vec3(1.02, 1.00, 0.97), uTonemapParams.w);
        color = clamp(mix(graded * cool, graded * warm, smoothstep(0.15, 0.85, luma)), 0.0, 1.0);
    }
    FragColor = vec4(color, 1.0);
}
)";

constexpr const char* kMobileDiffuseAlphaFragmentShader = R"(
in highp vec3 vWorldPos;
in highp vec2 vUV;
in highp vec2 vRawUV;
in highp vec2 vUV2;
in vec4 vTint;
in vec3 vVertLight;
in vec3 vSunDirect;
in float vNdotL;
in highp vec4 vLightSpacePos;
in highp vec4 vLightSpacePosFar;
in float vFogFactor;

uniform highp vec3 uCameraPos;
uniform sampler2D uAlbedo;
uniform sampler2D uLightmap;
uniform highp sampler2D uShadowMap;
uniform highp sampler2D uShadowMapFar;
uniform highp vec4 uShadowCascadeParams;
uniform highp float uUseShadows;
uniform highp float uUseLightmap;
uniform highp float uUnlit;
uniform vec4 uUvGradient; // x=enabled, y=darkness [0..1], z=invert
uniform float uAlphaCutoff;
uniform vec3 uEmissiveColor;
uniform vec3 uFogColor;
uniform vec4 uTonemapParams;

out vec4 FragColor;

float SampleMobAShadowNear(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0022 * (1.0 - ndotl), 0.00055);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleMobAShadowFar(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0034 * (1.0 - ndotl), 0.00085);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMapFar, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMapFar, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleMobAShadowPCF(highp vec4 nearPos, highp vec4 farPos, float ndotl) {
    highp float nearDist = max(uShadowCascadeParams.x, 2.0);
    highp float farDist = max(uShadowCascadeParams.y, nearDist + 2.0);
    highp float camDist = length(vWorldPos - uCameraPos);
    if (camDist >= farDist) return 0.0;
    float fadeOut = 1.0 - smoothstep(farDist * 0.85, farDist, camDist);
    if (camDist < nearDist * 0.82) {
        float sn = SampleMobAShadowNear(nearPos, ndotl);
        if (sn >= 0.0) return sn * fadeOut;
    }
    float sf = SampleMobAShadowFar(farPos, ndotl);
    if (camDist < nearDist) {
        float sn = SampleMobAShadowNear(nearPos, ndotl);
        if (sn >= 0.0 && sf >= 0.0) return mix(sn, sf, smoothstep(nearDist * 0.82, nearDist, camDist)) * fadeOut;
        if (sn >= 0.0) return sn * fadeOut;
    }
    return (sf >= 0.0) ? (sf * fadeOut) : 0.0;
}

void main() {
    float rawTintA = vTint.a;
    if (abs(rawTintA) > 1.5) {
        float lodFade = abs(rawTintA) - 2.0;
        ivec2 px = ivec2(gl_FragCoord.xy) & 3;
        int bIdx = px.y * 4 + px.x;
        const float bayer16[16] = float[16](
            0.0625, 0.5625, 0.1875, 0.6875,
            0.8125, 0.3125, 0.9375, 0.4375,
            0.2500, 0.7500, 0.1250, 0.6250,
            1.0000, 0.5000, 0.8750, 0.3750
        );
        float thresh = bayer16[bIdx];
        if (rawTintA > 0.0) {
            if (thresh > lodFade) discard;
        } else {
            if ((1.0 - thresh) >= lodFade) discard;
        }
        rawTintA = 1.0;
    }

    vec4 tex = texture(uAlbedo, vUV);
    float alpha = tex.a * rawTintA;
    if (uAlphaCutoff > 0.0 && alpha < uAlphaCutoff) {
        discard;
    }

    vec3 albedo = tex.rgb * vTint.rgb;
    vec3 lighting;
    if (uUseLightmap > 0.5) {
        lighting = texture(uLightmap, clamp(vUV2, vec2(0.001), vec2(0.999))).rgb * 1.25 + vVertLight;
    } else {
        float shadow = (uUseShadows > 0.5) ? SampleMobAShadowPCF(vLightSpacePos, vLightSpacePosFar, vNdotL) : 0.0;
        lighting = vVertLight + vSunDirect * (1.0 - shadow * 0.72);
    }
    vec3 color = albedo * lighting + uEmissiveColor;
    color = mix(color, uFogColor, vFogFactor);
    if (uTonemapParams.x > 0.5) {
        vec3 x = max(color, vec3(0.0)) * uTonemapParams.y;
        vec3 tm = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        float luma = dot(tm, vec3(0.2126, 0.7152, 0.0722));
        vec3 graded = mix(vec3(luma), tm, uTonemapParams.z);
        vec3 cool = mix(vec3(1.0), vec3(0.97, 0.99, 1.03), uTonemapParams.w);
        vec3 warm = mix(vec3(1.0), vec3(1.02, 1.00, 0.97), uTonemapParams.w);
        color = clamp(mix(graded * cool, graded * warm, smoothstep(0.15, 0.85, luma)), 0.0, 1.0);
    }
    FragColor = vec4(color, alpha);
}
)";

constexpr const char* kLitMobileDiffuseVertexShader = R"(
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
uniform mat4 uLightSpaceMatFar;
uniform vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform float uUseLightmap;
uniform vec4 uUvTiling;
uniform vec4 uEnvSkyColor;
uniform vec4 uEnvHorizonColor;
uniform vec4 uEnvGroundColor;
uniform vec4 uFogParams;
uniform vec4 uFogRange;
uniform int uVertexLightCount;
uniform vec4 uVLightPosRange[16];
uniform vec4 uVLightColorInner[16];
uniform vec4 uVLightDirOuter[16];

out highp vec3 vWorldPos;
out highp vec2 vWorldXZ;
out vec2 vUV;
out vec2 vRawUV;
out vec4 vTint;
out vec3 vVertLight;
out vec3 vSunDirect;
out float vNdotL;
out highp vec4 vLightSpacePos;
out highp vec4 vLightSpacePosFar;
out float vFogFactor;

void main() {
    mat4 model = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
    vec4 worldPos = model * vec4(aPos, 1.0);
    vec3 wN = normalize(mat3(model) * aNormal);
    vWorldPos = worldPos.xyz;
    vWorldXZ = worldPos.xz;
    vRawUV = aUV;
    vUV = aUV * uUvTiling.xy;
    vTint = aInstTint;
    vLightSpacePos = uLightSpaceMat * worldPos;
    vLightSpacePosFar = uLightSpaceMatFar * worldPos;

    vec3 vLight = vec3(0.0);
    for (int i = 0; i < uVertexLightCount; ++i) {
        vec3 toL = uVLightPosRange[i].xyz - worldPos.xyz;
        float dist = length(toL);
        float range = max(abs(uVLightPosRange[i].w), 0.01);
        if (uVLightPosRange[i].w < 0.0 && uUseLightmap > 0.5) continue;
        if (dist < range && dist > 1e-4) {
            vec3 L = toL / dist;
            float ndl = max(dot(wN, L), 0.0);
            float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
            float atten = (t * t) / (1.0 + 0.15 * dist * dist);
            float spot = 1.0;
            if (uVLightColorInner[i].w > -1.5) {
                float cosTheta = dot(-L, normalize(uVLightDirOuter[i].xyz));
                spot = smoothstep(uVLightDirOuter[i].w, max(uVLightColorInner[i].w, uVLightDirOuter[i].w + 0.001), cosTheta);
            }
            vLight += uVLightColorInner[i].rgb * (ndl * atten * spot * 0.63661977);
        }
    }
    vec3 sunDirect = vec3(0.0);
    float ndotl = 0.0;
    if (uUseLightmap < 0.5) {
        vec3 L = normalize(-uLightDir);
        ndotl = max(dot(wN, L), 0.0);
        vec3 skyGrad = mix(uEnvHorizonColor.rgb, uEnvSkyColor.rgb, clamp(wN.y, 0.0, 1.0));
        vec3 env = mix(skyGrad, uEnvGroundColor.rgb, clamp(-wN.y, 0.0, 1.0));
        vLight += env * (0.48 * uEnvSkyColor.w);
        sunDirect = uLightColor * (ndotl * 0.66845076);
    }
    vVertLight = vLight;
    vSunDirect = sunDirect;
    vNdotL = ndotl;

    float fogF = 0.0;
    if (uFogParams.w > 0.5) {
        float dist = length(uCameraPos - worldPos.xyz);
        float fogT = clamp((dist - uFogRange.x) / max(uFogRange.y - uFogRange.x, 0.01), 0.0, 1.0);
        fogF = fogT * fogT;
    }
    vFogFactor = fogF;

    gl_Position = uViewProj * worldPos;
}
)";

constexpr const char* kLitMobileDiffuseFragmentShader = R"(
in highp vec3 vWorldPos;
in highp vec2 vWorldXZ;
in highp vec2 vUV;
in vec2 vRawUV;
in vec4 vTint;
in vec3 vVertLight;
in vec3 vSunDirect;
in float vNdotL;
in highp vec4 vLightSpacePos;
in highp vec4 vLightSpacePosFar;
in float vFogFactor;

uniform highp vec3 uCameraPos;
uniform sampler2D uAlbedo;
uniform sampler2D uLightmap;
uniform highp sampler2D uShadowMap;
uniform highp sampler2D uShadowMapFar;
uniform highp vec4 uShadowCascadeParams;
uniform highp float uUseShadows;
uniform highp float uUseLightmap;
uniform highp vec4 uLightmapBounds;
uniform float uAlphaCutoff;
uniform vec3 uEmissiveColor;
uniform vec3 uFogColor;
uniform vec4 uTonemapParams;

out vec4 FragColor;

float SampleLitMobShadowNear(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0022 * (1.0 - ndotl), 0.00055);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleLitMobShadowFar(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0034 * (1.0 - ndotl), 0.00085);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMapFar, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMapFar, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleLitMobShadowPCF(highp vec4 nearPos, highp vec4 farPos, float ndotl) {
    highp float nearDist = max(uShadowCascadeParams.x, 2.0);
    highp float farDist = max(uShadowCascadeParams.y, nearDist + 2.0);
    highp float camDist = length(vWorldPos - uCameraPos);
    if (camDist >= farDist) return 0.0;
    float fadeOut = 1.0 - smoothstep(farDist * 0.85, farDist, camDist);
    if (camDist < nearDist * 0.82) {
        float sn = SampleLitMobShadowNear(nearPos, ndotl);
        if (sn >= 0.0) return sn * fadeOut;
    }
    float sf = SampleLitMobShadowFar(farPos, ndotl);
    if (camDist < nearDist) {
        float sn = SampleLitMobShadowNear(nearPos, ndotl);
        if (sn >= 0.0 && sf >= 0.0) return mix(sn, sf, smoothstep(nearDist * 0.82, nearDist, camDist)) * fadeOut;
        if (sn >= 0.0) return sn * fadeOut;
    }
    return (sf >= 0.0) ? (sf * fadeOut) : 0.0;
}

void main() {
    vec4 tex = texture(uAlbedo, vUV);
    float alpha = tex.a * vTint.a;
    if (uAlphaCutoff > 0.0 && alpha < uAlphaCutoff) {
        discard;
    }
    vec3 albedo = tex.rgb * vTint.rgb;
    vec3 lighting;
    if (uUseLightmap > 0.5) {
        vec2 lmUV = (uLightmapBounds.z > 0.0)
            ? clamp((vWorldXZ - uLightmapBounds.xy) * uLightmapBounds.zw, vec2(0.002), vec2(0.998))
            : fract(vRawUV);
        lighting = texture(uLightmap, lmUV).rgb * 1.25 + vVertLight;
    } else {
        float shadow = (uUseShadows > 0.5) ? SampleLitMobShadowPCF(vLightSpacePos, vLightSpacePosFar, vNdotL) : 0.0;
        lighting = vVertLight + vSunDirect * (1.0 - shadow * 0.72);
    }
    vec3 color = albedo * lighting + uEmissiveColor;
    color = mix(color, uFogColor, vFogFactor);
    if (uTonemapParams.x > 0.5) {
        vec3 x = max(color, vec3(0.0)) * uTonemapParams.y;
        vec3 tm = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        float luma = dot(tm, vec3(0.2126, 0.7152, 0.0722));
        vec3 graded = mix(vec3(luma), tm, uTonemapParams.z);
        vec3 cool = mix(vec3(1.0), vec3(0.97, 0.99, 1.03), uTonemapParams.w);
        vec3 warm = mix(vec3(1.0), vec3(1.02, 1.00, 0.97), uTonemapParams.w);
        color = clamp(mix(graded * cool, graded * warm, smoothstep(0.15, 0.85, luma)), 0.0, 1.0);
    }
    FragColor = vec4(color, alpha);
}
)";

constexpr const char* kFoliageVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 5) in vec2 aUV2;
layout(location = 6) in vec4 aInstM0;
layout(location = 7) in vec4 aInstM1;
layout(location = 8) in vec4 aInstM2;
layout(location = 9) in vec4 aInstM3;
layout(location = 10) in vec4 aInstTint;
layout(location = 11) in vec4 aInstLmST;

uniform mat4 uViewProj;
uniform mat4 uLightSpaceMat;
uniform mat4 uLightSpaceMatFar;
uniform vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform float uUseLightmap;
uniform vec4 uUvTiling;
uniform vec4 uEnvSkyColor;
uniform vec4 uEnvHorizonColor;
uniform vec4 uEnvGroundColor;
uniform vec4 uFogParams;
uniform vec4 uFogRange;
uniform float uTime;
uniform int uVertexLightCount;
uniform vec4 uVLightPosRange[16];
uniform vec4 uVLightColorInner[16];
uniform vec4 uVLightDirOuter[16];

out highp vec3 vWorldPos;
out vec2 vUV;
out vec2 vRawUV;
out vec2 vUV2;
out vec4 vTint;
out vec3 vNormal;
out vec3 vVertLight;
out vec3 vSunColor;
out float vNdotL;
out float vLeafRand;
out highp vec4 vLightSpacePos;
out highp vec4 vLightSpacePosFar;
out float vFogFactor;

void main() {
    mat4 worldMat = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
    vec4 worldPos = worldMat * vec4(aPos, 1.0);

    // Subtle multi-frequency wind sway weighted by local height so tree trunks/bases stay anchored
    float swayWeight = clamp(aPos.y * 0.25 + 0.15, 0.0, 1.0);
    float phase = worldPos.x * 0.43 + worldPos.z * 0.37 + worldPos.y * 0.19;
    float gust = sin(uTime * 1.35 + phase) + 0.45 * sin(uTime * 2.7 + phase * 1.7);
    worldPos.x += gust * 0.055 * swayWeight;
    worldPos.z += cos(uTime * 1.15 + phase * 0.9) * 0.045 * swayWeight;
    worldPos.y += sin(uTime * 2.1 + phase * 1.3) * 0.015 * swayWeight;

    vec3 rawN = normalize(mat3(worldMat) * aNormal);
    // Blend toward upward hemisphere normal so intersecting flat leaf cards shade like a lush canopy
    vec3 wN = normalize(mix(rawN, vec3(0.0, 1.0, 0.0), 0.45));

    vWorldPos = worldPos.xyz;
    vNormal = wN;
    vRawUV = aUV;
    vUV = aUV * uUvTiling.xy;
    vUV2 = aUV2 * aInstLmST.xy + aInstLmST.zw;
    vTint = aInstTint;
    vLeafRand = fract(sin(dot(vec2(aInstM3.x, aInstM3.z), vec2(12.9898, 78.233))) * 43758.5453);
    vLightSpacePos = uLightSpaceMat * worldPos;
    vLightSpacePosFar = uLightSpaceMatFar * worldPos;

    vec3 vLight = vec3(0.0);
    for (int i = 0; i < uVertexLightCount; ++i) {
        vec3 toL = uVLightPosRange[i].xyz - worldPos.xyz;
        float dist = length(toL);
        float range = max(abs(uVLightPosRange[i].w), 0.01);
        if (uVLightPosRange[i].w < 0.0 && uUseLightmap > 0.5) continue;
        if (dist < range && dist > 1e-4) {
            vec3 L = toL / dist;
            float ndl = clamp((abs(dot(rawN, L)) + 0.35) / 1.35, 0.0, 1.0);
            float t = clamp(1.0 - (dist / range) * (dist / range), 0.0, 1.0);
            float atten = (t * t) / (1.0 + 0.15 * dist * dist);
            float spot = 1.0;
            if (uVLightColorInner[i].w > -1.5) {
                float cosTheta = dot(-L, normalize(uVLightDirOuter[i].xyz));
                spot = smoothstep(uVLightDirOuter[i].w, max(uVLightColorInner[i].w, uVLightDirOuter[i].w + 0.001), cosTheta);
            }
            vLight += uVLightColorInner[i].rgb * (ndl * atten * spot * 0.65);
        }
    }
    if (uUseLightmap < 0.5) {
        vec3 skyGrad = mix(uEnvHorizonColor.rgb, uEnvSkyColor.rgb, clamp(wN.y, 0.0, 1.0));
        vec3 env = mix(skyGrad, uEnvGroundColor.rgb, clamp(-wN.y, 0.0, 1.0));
        vLight += env * (0.58 * uEnvSkyColor.w);
    }
    vVertLight = vLight;
    vSunColor = uLightColor;
    vNdotL = max(dot(wN, normalize(-uLightDir)), 0.0);

    float fogF = 0.0;
    if (uFogParams.w > 0.5) {
        float dist = length(uCameraPos - worldPos.xyz);
        float fogT = clamp((dist - uFogRange.x) / max(uFogRange.y - uFogRange.x, 0.01), 0.0, 1.0);
        fogF = fogT * fogT;
    }
    vFogFactor = fogF;

    gl_Position = uViewProj * worldPos;
}
)";

constexpr const char* kFoliageFragmentShader = R"(
in highp vec3 vWorldPos;
in highp vec2 vUV;
in highp vec2 vRawUV;
in highp vec2 vUV2;
in vec4 vTint;
in vec3 vNormal;
in vec3 vVertLight;
in vec3 vSunColor;
in float vNdotL;
in float vLeafRand;
in highp vec4 vLightSpacePos;
in highp vec4 vLightSpacePosFar;
in float vFogFactor;

uniform highp vec3 uCameraPos;
uniform highp vec3 uLightDir;
uniform sampler2D uAlbedo;
uniform sampler2D uLightmap;
uniform highp sampler2D uShadowMap;
uniform highp sampler2D uShadowMapFar;
uniform highp vec4 uShadowCascadeParams;
uniform highp float uUseShadows;
uniform highp float uUseLightmap;
uniform highp float uUnlit;
uniform vec4 uUvGradient; // x=enabled, y=darkness [0..1], z=invert
uniform float uAlphaCutoff;
uniform vec3 uEmissiveColor;
uniform vec3 uFogColor;
uniform vec4 uTonemapParams;

out vec4 FragColor;

float SampleFolShadowNear(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0028 * (1.0 - ndotl), 0.0008);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMap, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMap, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleFolShadowFar(highp vec4 lsPos, float ndotl) {
    highp vec3 proj = lsPos.xyz / max(lsPos.w, 1e-5);
    proj = proj * 0.5 + 0.5;
    if (proj.z <= 0.0 || proj.z >= 1.0 || proj.x <= 0.0 || proj.x >= 1.0 || proj.y <= 0.0 || proj.y >= 1.0) return -1.0;
    highp float bias = max(0.0040 * (1.0 - ndotl), 0.0012);
    highp vec2 texelSize = 1.0 / vec2(textureSize(uShadowMapFar, 0));
    float s = 0.0;
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y)
            s += (proj.z - bias > texture(uShadowMapFar, proj.xy + vec2(float(x), float(y)) * texelSize).r) ? 1.0 : 0.0;
    return s * (1.0 / 9.0);
}

float SampleFolShadowPCF(highp vec4 nearPos, highp vec4 farPos, float ndotl) {
    highp float nearDist = max(uShadowCascadeParams.x, 2.0);
    highp float farDist = max(uShadowCascadeParams.y, nearDist + 2.0);
    highp float camDist = length(vWorldPos - uCameraPos);
    if (camDist >= farDist) return 0.0;
    float fadeOut = 1.0 - smoothstep(farDist * 0.85, farDist, camDist);
    if (camDist < nearDist * 0.82) {
        float sn = SampleFolShadowNear(nearPos, ndotl);
        if (sn >= 0.0) return sn * fadeOut;
    }
    float sf = SampleFolShadowFar(farPos, ndotl);
    if (camDist < nearDist) {
        float sn = SampleFolShadowNear(nearPos, ndotl);
        if (sn >= 0.0 && sf >= 0.0) return mix(sn, sf, smoothstep(nearDist * 0.82, nearDist, camDist)) * fadeOut;
        if (sn >= 0.0) return sn * fadeOut;
    }
    return (sf >= 0.0) ? (sf * fadeOut) : 0.0;
}

void main() {
    float rawTintA = vTint.a;
    if (abs(rawTintA) > 1.5) {
        float lodFade = abs(rawTintA) - 2.0;
        ivec2 px = ivec2(gl_FragCoord.xy) & 3;
        int bIdx = px.y * 4 + px.x;
        const float bayer16[16] = float[16](
            0.0625, 0.5625, 0.1875, 0.6875,
            0.8125, 0.3125, 0.9375, 0.4375,
            0.2500, 0.7500, 0.1250, 0.6250,
            1.0000, 0.5000, 0.8750, 0.3750
        );
        float thresh = bayer16[bIdx];
        if (rawTintA > 0.0) {
            if (thresh > lodFade) discard;
        } else {
            if ((1.0 - thresh) >= lodFade) discard;
        }
        rawTintA = 1.0;
    }

    vec4 tex = texture(uAlbedo, vUV);
    float cutoff = max(uAlphaCutoff, 0.01);
    if (tex.a * rawTintA < cutoff) {
        discard;
    }

    // Subtle per-tree hue/brightness variation so repeated instances feel organic
    vec3 varTint = mix(vec3(0.92, 0.98, 0.90), vec3(1.06, 1.03, 0.94), vLeafRand);
    vec3 albedo = tex.rgb * vTint.rgb * varTint;
    if (uUvGradient.x > 0.5) {
        // Engine loads textures top-down (v=0 top, v=1 bottom); invert flag flips if mesh uses v=0 bottom
        float gradT = clamp(vRawUV.y, 0.0, 1.0);
        if (uUvGradient.z > 0.5) {
            gradT = 1.0 - gradT;
        }
        // gradT = 0 (top/bright) -> 1.0, gradT = 1 (bottom/dark) -> (1.0 - darkness)
        float shade = mix(1.0, 1.0 - clamp(uUvGradient.y, 0.0, 1.0), gradT);
        albedo *= shade;
    }

    vec3 color;
    if (uUnlit > 0.5) {
        color = albedo + uEmissiveColor;
    } else {
        vec3 L = normalize(-uLightDir);
        vec3 V = normalize(uCameraPos - vWorldPos);
        vec3 N = normalize(vNormal);

        // Two-sided wrapped diffuse + warm backlit subsurface translucency (SSS)
        float wrapNdotL = clamp((dot(N, L) + 0.45) / 1.45, 0.0, 1.0);
        float backLit = pow(clamp(dot(V, -L), 0.0, 1.0), 3.0);
        vec3 sssTint = mix(vec3(1.0), vec3(1.18, 1.28, 0.62), 0.55);

        vec3 lighting;
        if (uUseLightmap > 0.5) {
            vec3 lm = texture(uLightmap, clamp(vUV2, vec2(0.001), vec2(0.999))).rgb * 1.25;
            vec3 sss = vSunColor * (backLit * 0.28) * sssTint;
            lighting = lm + vVertLight + sss;
        } else {
            float shadow = (uUseShadows > 0.5) ? SampleFolShadowPCF(vLightSpacePos, vLightSpacePosFar, vNdotL) : 0.0;
            float shadowVis = 1.0 - shadow * 0.62;
            vec3 sunDiff = vSunColor * (wrapNdotL * 0.78 * shadowVis);
            vec3 sss = vSunColor * (backLit * 0.42 * mix(0.35, 1.0, shadowVis)) * sssTint;
            lighting = vVertLight + sunDiff + sss;
        }

        color = albedo * lighting + uEmissiveColor;
    }
    color = mix(color, uFogColor, vFogFactor);
    if (uTonemapParams.x > 0.5) {
        vec3 x = max(color, vec3(0.0)) * uTonemapParams.y;
        vec3 tm = clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
        float luma = dot(tm, vec3(0.2126, 0.7152, 0.0722));
        vec3 graded = mix(vec3(luma), tm, uTonemapParams.z);
        vec3 cool = mix(vec3(1.0), vec3(0.97, 0.99, 1.03), uTonemapParams.w);
        vec3 warm = mix(vec3(1.0), vec3(1.02, 1.00, 0.97), uTonemapParams.w);
        color = clamp(mix(graded * cool, graded * warm, smoothstep(0.15, 0.85, luma)), 0.0, 1.0);
    }
    FragColor = vec4(color, 1.0);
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
layout(std140) uniform BoneBlock {
    mat4 uBones[128];
};

void main() {
    mat4 skinMat = mat4(1.0);
    if (uUseSkinning > 0.5) {
        float wSum = aBoneWeights.x + aBoneWeights.y + aBoneWeights.z + aBoneWeights.w;
        if (wSum > 0.0001) {
            skinMat =
                uBones[min(aBoneIndices.x, 127u)] * aBoneWeights.x +
                uBones[min(aBoneIndices.y, 127u)] * aBoneWeights.y +
                uBones[min(aBoneIndices.z, 127u)] * aBoneWeights.z +
                uBones[min(aBoneIndices.w, 127u)] * aBoneWeights.w;
        }
    }
    gl_Position = uLightSpaceMat * uModel * skinMat * vec4(aPos, 1.0);
}
)";

constexpr const char* kShadowFragmentShader = R"(
void main() {
    // Depth-only pass
}
)";

constexpr const char* kShadowCutoutInstancedVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aInstM0;
layout(location = 4) in vec4 aInstM1;
layout(location = 5) in vec4 aInstM2;
layout(location = 6) in vec4 aInstM3;

uniform mat4 uLightSpaceMat;
uniform vec4 uUvTiling;
uniform float uTime;
uniform float uWindStrength;

out vec2 vUV;

void main() {
    mat4 model = mat4(aInstM0, aInstM1, aInstM2, aInstM3);
    vec4 wp = model * vec4(aPos, 1.0);
    if (uWindStrength > 0.0) {
        float swayWeight = clamp(aPos.y * 0.25 + 0.15, 0.0, 1.0);
        float phase = wp.x * 0.43 + wp.z * 0.37 + wp.y * 0.19;
        wp.x += (sin(uTime * 1.35 + phase) + 0.45 * sin(uTime * 2.7 + phase * 1.7)) * uWindStrength * swayWeight;
        wp.z += cos(uTime * 1.15 + phase * 0.9) * (uWindStrength * 0.82) * swayWeight;
    }
    vUV = aUV * uUvTiling.xy;
    gl_Position = uLightSpaceMat * wp;
}
)";

constexpr const char* kShadowCutoutSkinnedVertexShader = R"(
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
layout(location = 3) in uvec4 aBoneIndices;
layout(location = 4) in vec4 aBoneWeights;

uniform mat4 uLightSpaceMat;
uniform mat4 uModel;
uniform float uUseSkinning;
uniform vec4 uUvTiling;
uniform float uTime;
uniform float uWindStrength;
layout(std140) uniform BoneBlock {
    mat4 uBones[128];
};

out vec2 vUV;

void main() {
    mat4 skinMat = mat4(1.0);
    if (uUseSkinning > 0.5) {
        float wSum = aBoneWeights.x + aBoneWeights.y + aBoneWeights.z + aBoneWeights.w;
        if (wSum > 0.0001) {
            skinMat =
                uBones[min(aBoneIndices.x, 127u)] * aBoneWeights.x +
                uBones[min(aBoneIndices.y, 127u)] * aBoneWeights.y +
                uBones[min(aBoneIndices.z, 127u)] * aBoneWeights.z +
                uBones[min(aBoneIndices.w, 127u)] * aBoneWeights.w;
        }
    }
    vec4 wp = uModel * skinMat * vec4(aPos, 1.0);
    if (uWindStrength > 0.0) {
        float swayWeight = clamp(aPos.y * 0.25 + 0.15, 0.0, 1.0);
        float phase = wp.x * 0.43 + wp.z * 0.37 + wp.y * 0.19;
        wp.x += (sin(uTime * 1.35 + phase) + 0.45 * sin(uTime * 2.7 + phase * 1.7)) * uWindStrength * swayWeight;
        wp.z += cos(uTime * 1.15 + phase * 0.9) * (uWindStrength * 0.82) * swayWeight;
    }
    vUV = aUV * uUvTiling.xy;
    gl_Position = uLightSpaceMat * wp;
}
)";

constexpr const char* kShadowCutoutFragmentShader = R"(
in highp vec2 vUV;
uniform sampler2D uAlbedo;
uniform float uAlphaCutoff;

void main() {
    if (texture(uAlbedo, vUV).a < uAlphaCutoff) {
        discard;
    }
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

constexpr const char* kVfxVertexShader = R"(
layout(location = 0) in vec2 aPos;

uniform mat4 uViewProj;
uniform vec3 uPos;
uniform vec3 uRight;
uniform vec3 uUp;
uniform vec4 uUvRect;

out vec2 vUV;

void main() {
    vec3 wp = uPos + uRight * (aPos.x * 0.5) + uUp * (aPos.y * 0.5);
    vec2 uv01 = vec2(aPos.x * 0.5 + 0.5, 0.5 - aPos.y * 0.5);
    vUV = uUvRect.xy + uv01 * uUvRect.zw;
    gl_Position = uViewProj * vec4(wp, 1.0);
}
)";

constexpr const char* kVfxFragmentShader = R"(
in highp vec2 vUV;

uniform sampler2D uTex;
uniform vec4 uTint;
uniform float uAdditive;

out vec4 FragColor;

void main() {
    vec4 tex = texture(uTex, vUV);
    vec4 outCol;
    if (uAdditive > 0.5) {
        float mask = max(tex.r, max(tex.g, tex.b)) * tex.a;
        outCol = vec4(uTint.rgb * mask, mask * uTint.a);
    } else {
        outCol = tex * uTint;
    }
    if (outCol.a < 0.01) {
        discard;
    }
    FragColor = outCol;
}
)";

constexpr const char* kSkyboxVertexShader = R"(
layout(location = 0) in vec3 aPos;
uniform mat4 uSkyViewProj;
out vec3 vDir;
void main() {
    vDir = aPos;
    vec4 pos = uSkyViewProj * vec4(aPos, 1.0);
    gl_Position = pos.xyww;
}
)";

constexpr const char* kSkyboxFragmentShader = R"(
in vec3 vDir;
uniform samplerCube uEnvMap;
out vec4 FragColor;
void main() {
    vec3 col = textureLod(uEnvMap, normalize(vDir), 0.0).rgb;
    FragColor = vec4(col, 1.0);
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
    m_uLightSpaceMatFar = m_litShader.GetUniformLocation("uLightSpaceMatFar");
    m_uCameraPos = m_litShader.GetUniformLocation("uCameraPos");
    m_uLightDir = m_litShader.GetUniformLocation("uLightDir");
    m_uLightColor = m_litShader.GetUniformLocation("uLightColor");
    m_uAlbedo = m_litShader.GetUniformLocation("uAlbedo");
    m_uLightmap = m_litShader.GetUniformLocation("uLightmap");
    m_uNormalMap = m_litShader.GetUniformLocation("uNormalMap");
    m_uOrmMap = m_litShader.GetUniformLocation("uOrmMap");
    m_uEmissiveMap = m_litShader.GetUniformLocation("uEmissiveMap");
    m_uShadowMap = m_litShader.GetUniformLocation("uShadowMap");
    m_uShadowMapFar = m_litShader.GetUniformLocation("uShadowMapFar");
    m_uShadowCascadeParams = m_litShader.GetUniformLocation("uShadowCascadeParams");
    m_uUseLightmap = m_litShader.GetUniformLocation("uUseLightmap");
    m_uUseShadows = m_litShader.GetUniformLocation("uUseShadows");
    m_uLightmapBounds = m_litShader.GetUniformLocation("uLightmapBounds");
    m_uPbrParams = m_litShader.GetUniformLocation("uPbrParams");
    m_uPbrFlags = m_litShader.GetUniformLocation("uPbrFlags");
    m_uEmissiveColor = m_litShader.GetUniformLocation("uEmissiveColor");
    m_uVLightCount = m_litShader.GetUniformLocation("uVertexLightCount");
    m_uVLightPosRange = m_litShader.GetUniformLocation("uVLightPosRange[0]");
    m_uVLightColorInner = m_litShader.GetUniformLocation("uVLightColorInner[0]");
    m_uVLightDirOuter = m_litShader.GetUniformLocation("uVLightDirOuter[0]");
    m_uPLightCount = m_litShader.GetUniformLocation("uPixelLightCount");
    m_uPLightPosRange = m_litShader.GetUniformLocation("uPLightPosRange[0]");
    m_uPLightColorInner = m_litShader.GetUniformLocation("uPLightColorInner[0]");
    m_uPLightDirOuter = m_litShader.GetUniformLocation("uPLightDirOuter[0]");
    m_uEnvMap = m_litShader.GetUniformLocation("uEnvMap");
    m_uEnvSkyColor = m_litShader.GetUniformLocation("uEnvSkyColor");
    m_uEnvHorizonColor = m_litShader.GetUniformLocation("uEnvHorizonColor");
    m_uEnvGroundColor = m_litShader.GetUniformLocation("uEnvGroundColor");
    m_uFogParams = m_litShader.GetUniformLocation("uFogParams");
    m_uFogRange = m_litShader.GetUniformLocation("uFogRange");
    m_uTonemapParams = m_litShader.GetUniformLocation("uTonemapParams");
    m_uInvViewRot = m_litShader.GetUniformLocation("uInvViewRot");
    m_uUseProbe = m_litShader.GetUniformLocation("uUseProbe");
    m_uProbeFaces = m_litShader.GetUniformLocation("uProbeFaces[0]");
    m_uProbeSkyVis = m_litShader.GetUniformLocation("uProbeSkyVis");

    if (!m_skinnedShader.Compile(kSkinnedVertexShader, kSkinnedFragmentShader)) {
        return false;
    }
    m_uSkinViewProj = m_skinnedShader.GetUniformLocation("uViewProj");
    m_uSkinLightSpaceMat = m_skinnedShader.GetUniformLocation("uLightSpaceMat");
    m_uSkinLightSpaceMatFar = m_skinnedShader.GetUniformLocation("uLightSpaceMatFar");
    m_uSkinModel = m_skinnedShader.GetUniformLocation("uModel");
    m_uSkinCameraPos = m_skinnedShader.GetUniformLocation("uCameraPos");
    m_uSkinLightDir = m_skinnedShader.GetUniformLocation("uLightDir");
    m_uSkinLightColor = m_skinnedShader.GetUniformLocation("uLightColor");
    m_uSkinTint = m_skinnedShader.GetUniformLocation("uTint");
    m_uSkinAlbedo = m_skinnedShader.GetUniformLocation("uAlbedo");
    m_uSkinLightmap = m_skinnedShader.GetUniformLocation("uLightmap");
    m_uSkinUseLightmap = m_skinnedShader.GetUniformLocation("uUseLightmap");
    m_uSkinLightmapST = m_skinnedShader.GetUniformLocation("uLightmapST");
    m_uSkinNormalMap = m_skinnedShader.GetUniformLocation("uNormalMap");
    m_uSkinOrmMap = m_skinnedShader.GetUniformLocation("uOrmMap");
    m_uSkinEmissiveMap = m_skinnedShader.GetUniformLocation("uEmissiveMap");
    m_uSkinShadowMap = m_skinnedShader.GetUniformLocation("uShadowMap");
    m_uSkinShadowMapFar = m_skinnedShader.GetUniformLocation("uShadowMapFar");
    m_uSkinShadowCascadeParams = m_skinnedShader.GetUniformLocation("uShadowCascadeParams");
    m_uSkinUseShadows = m_skinnedShader.GetUniformLocation("uUseShadows");
    m_uSkinPbrParams = m_skinnedShader.GetUniformLocation("uPbrParams");
    m_uSkinPbrFlags = m_skinnedShader.GetUniformLocation("uPbrFlags");
    m_uSkinEmissiveColor = m_skinnedShader.GetUniformLocation("uEmissiveColor");
    m_uSkinUseBones = m_skinnedShader.GetUniformLocation("uUseSkinning");
    m_uSkinUseInstancing = m_skinnedShader.GetUniformLocation("uUseInstancing");
    m_skinnedShader.BindUniformBlock("BoneBlock", 0);
    m_uSkinVLightCount = m_skinnedShader.GetUniformLocation("uVertexLightCount");
    m_uSkinVLightPosRange = m_skinnedShader.GetUniformLocation("uVLightPosRange[0]");
    m_uSkinVLightColorInner = m_skinnedShader.GetUniformLocation("uVLightColorInner[0]");
    m_uSkinVLightDirOuter = m_skinnedShader.GetUniformLocation("uVLightDirOuter[0]");
    m_uSkinPLightCount = m_skinnedShader.GetUniformLocation("uPixelLightCount");
    m_uSkinPLightPosRange = m_skinnedShader.GetUniformLocation("uPLightPosRange[0]");
    m_uSkinPLightColorInner = m_skinnedShader.GetUniformLocation("uPLightColorInner[0]");
    m_uSkinPLightDirOuter = m_skinnedShader.GetUniformLocation("uPLightDirOuter[0]");
    m_uSkinEnvMap = m_skinnedShader.GetUniformLocation("uEnvMap");
    m_uSkinEnvSkyColor = m_skinnedShader.GetUniformLocation("uEnvSkyColor");
    m_uSkinEnvHorizonColor = m_skinnedShader.GetUniformLocation("uEnvHorizonColor");
    m_uSkinEnvGroundColor = m_skinnedShader.GetUniformLocation("uEnvGroundColor");
    m_uSkinFogParams = m_skinnedShader.GetUniformLocation("uFogParams");
    m_uSkinFogRange = m_skinnedShader.GetUniformLocation("uFogRange");
    m_uSkinTonemapParams = m_skinnedShader.GetUniformLocation("uTonemapParams");
    m_uSkinInvViewRot = m_skinnedShader.GetUniformLocation("uInvViewRot");
    m_uSkinUseProbe = m_skinnedShader.GetUniformLocation("uUseProbe");
    m_uSkinProbeFaces = m_skinnedShader.GetUniformLocation("uProbeFaces[0]");
    m_uSkinProbeSkyVis = m_skinnedShader.GetUniformLocation("uProbeSkyVis");

    auto fetchMobileDiffuseUniforms = [](Shader& sh, MobileDiffuseUniforms& u) {
        u.viewProj        = sh.GetUniformLocation("uViewProj");
        u.lightSpaceMat   = sh.GetUniformLocation("uLightSpaceMat");
        u.lightSpaceMatFar = sh.GetUniformLocation("uLightSpaceMatFar");
        u.cameraPos       = sh.GetUniformLocation("uCameraPos");
        u.lightDir        = sh.GetUniformLocation("uLightDir");
        u.lightColor      = sh.GetUniformLocation("uLightColor");
        u.albedo          = sh.GetUniformLocation("uAlbedo");
        u.lightmap        = sh.GetUniformLocation("uLightmap");
        u.shadowMap       = sh.GetUniformLocation("uShadowMap");
        u.shadowMapFar    = sh.GetUniformLocation("uShadowMapFar");
        u.shadowCascadeParams = sh.GetUniformLocation("uShadowCascadeParams");
        u.useShadows      = sh.GetUniformLocation("uUseShadows");
        u.useLightmap     = sh.GetUniformLocation("uUseLightmap");
        u.lightmapBounds  = sh.GetUniformLocation("uLightmapBounds");
        u.uvTiling        = sh.GetUniformLocation("uUvTiling");
        u.alphaCutoff     = sh.GetUniformLocation("uAlphaCutoff");
        u.emissiveColor   = sh.GetUniformLocation("uEmissiveColor");
        u.envSkyColor     = sh.GetUniformLocation("uEnvSkyColor");
        u.envHorizonColor = sh.GetUniformLocation("uEnvHorizonColor");
        u.envGroundColor  = sh.GetUniformLocation("uEnvGroundColor");
        u.fogParams       = sh.GetUniformLocation("uFogParams");
        u.fogRange        = sh.GetUniformLocation("uFogRange");
        u.fogColor        = sh.GetUniformLocation("uFogColor");
        u.tonemapParams   = sh.GetUniformLocation("uTonemapParams");
        u.vLightCount     = sh.GetUniformLocation("uVertexLightCount");
        u.vLightPosRange  = sh.GetUniformLocation("uVLightPosRange[0]");
        u.vLightColorInner = sh.GetUniformLocation("uVLightColorInner[0]");
        u.vLightDirOuter  = sh.GetUniformLocation("uVLightDirOuter[0]");
    };

    if (!m_mobileDiffuseShader.Compile(kMobileDiffuseVertexShader, kMobileDiffuseFragmentShader)) {
        return false;
    }
    fetchMobileDiffuseUniforms(m_mobileDiffuseShader, m_uMobDiff);

    if (!m_mobileDiffuseAlphaShader.Compile(kMobileDiffuseVertexShader, kMobileDiffuseAlphaFragmentShader)) {
        return false;
    }
    fetchMobileDiffuseUniforms(m_mobileDiffuseAlphaShader, m_uMobDiffAlpha);

    if (!m_litMobileDiffuseShader.Compile(kLitMobileDiffuseVertexShader, kLitMobileDiffuseFragmentShader)) {
        return false;
    }
    fetchMobileDiffuseUniforms(m_litMobileDiffuseShader, m_uLitMobDiff);

    if (!m_foliageShader.Compile(kFoliageVertexShader, kFoliageFragmentShader)) {
        return false;
    }
    m_uFoliage.viewProj            = m_foliageShader.GetUniformLocation("uViewProj");
    m_uFoliage.lightSpaceMat       = m_foliageShader.GetUniformLocation("uLightSpaceMat");
    m_uFoliage.lightSpaceMatFar    = m_foliageShader.GetUniformLocation("uLightSpaceMatFar");
    m_uFoliage.cameraPos           = m_foliageShader.GetUniformLocation("uCameraPos");
    m_uFoliage.lightDir            = m_foliageShader.GetUniformLocation("uLightDir");
    m_uFoliage.lightColor          = m_foliageShader.GetUniformLocation("uLightColor");
    m_uFoliage.albedo              = m_foliageShader.GetUniformLocation("uAlbedo");
    m_uFoliage.lightmap            = m_foliageShader.GetUniformLocation("uLightmap");
    m_uFoliage.shadowMap           = m_foliageShader.GetUniformLocation("uShadowMap");
    m_uFoliage.shadowMapFar        = m_foliageShader.GetUniformLocation("uShadowMapFar");
    m_uFoliage.shadowCascadeParams = m_foliageShader.GetUniformLocation("uShadowCascadeParams");
    m_uFoliage.useShadows          = m_foliageShader.GetUniformLocation("uUseShadows");
    m_uFoliage.useLightmap         = m_foliageShader.GetUniformLocation("uUseLightmap");
    m_uFoliage.uvTiling            = m_foliageShader.GetUniformLocation("uUvTiling");
    m_uFoliage.alphaCutoff         = m_foliageShader.GetUniformLocation("uAlphaCutoff");
    m_uFoliage.emissiveColor       = m_foliageShader.GetUniformLocation("uEmissiveColor");
    m_uFoliage.envSkyColor         = m_foliageShader.GetUniformLocation("uEnvSkyColor");
    m_uFoliage.envHorizonColor     = m_foliageShader.GetUniformLocation("uEnvHorizonColor");
    m_uFoliage.envGroundColor      = m_foliageShader.GetUniformLocation("uEnvGroundColor");
    m_uFoliage.fogParams           = m_foliageShader.GetUniformLocation("uFogParams");
    m_uFoliage.fogRange            = m_foliageShader.GetUniformLocation("uFogRange");
    m_uFoliage.fogColor            = m_foliageShader.GetUniformLocation("uFogColor");
    m_uFoliage.tonemapParams       = m_foliageShader.GetUniformLocation("uTonemapParams");
    m_uFoliage.time                = m_foliageShader.GetUniformLocation("uTime");
    m_uFoliage.unlit               = m_foliageShader.GetUniformLocation("uUnlit");
    m_uFoliage.uvGradient          = m_foliageShader.GetUniformLocation("uUvGradient");
    m_uFoliage.vLightCount         = m_foliageShader.GetUniformLocation("uVertexLightCount");
    m_uFoliage.vLightPosRange      = m_foliageShader.GetUniformLocation("uVLightPosRange[0]");
    m_uFoliage.vLightColorInner    = m_foliageShader.GetUniformLocation("uVLightColorInner[0]");
    m_uFoliage.vLightDirOuter      = m_foliageShader.GetUniformLocation("uVLightDirOuter[0]");

    if (!m_shadowShader.Compile(kShadowInstancedVertexShader, kShadowFragmentShader)) {
        return false;
    }
    m_uShadowLightSpaceMat = m_shadowShader.GetUniformLocation("uLightSpaceMat");

    if (!m_shadowCutoutShader.Compile(kShadowCutoutInstancedVertexShader, kShadowCutoutFragmentShader)) {
        return false;
    }
    m_uShadowCutLightSpaceMat = m_shadowCutoutShader.GetUniformLocation("uLightSpaceMat");
    m_uShadowCutAlbedo        = m_shadowCutoutShader.GetUniformLocation("uAlbedo");
    m_uShadowCutUvTiling      = m_shadowCutoutShader.GetUniformLocation("uUvTiling");
    m_uShadowCutAlphaCutoff   = m_shadowCutoutShader.GetUniformLocation("uAlphaCutoff");
    m_uShadowCutTime          = m_shadowCutoutShader.GetUniformLocation("uTime");
    m_uShadowCutWindStrength  = m_shadowCutoutShader.GetUniformLocation("uWindStrength");

    if (!m_shadowSkinnedShader.Compile(kShadowSkinnedVertexShader, kShadowFragmentShader)) {
        return false;
    }
    m_uShadowSkinLightSpaceMat = m_shadowSkinnedShader.GetUniformLocation("uLightSpaceMat");
    m_uShadowSkinModel = m_shadowSkinnedShader.GetUniformLocation("uModel");
    m_uShadowSkinUseBones = m_shadowSkinnedShader.GetUniformLocation("uUseSkinning");
    m_shadowSkinnedShader.BindUniformBlock("BoneBlock", 0);

    if (!m_shadowCutoutSkinnedShader.Compile(kShadowCutoutSkinnedVertexShader, kShadowCutoutFragmentShader)) {
        return false;
    }
    m_uShadowCutSkinLightSpaceMat = m_shadowCutoutSkinnedShader.GetUniformLocation("uLightSpaceMat");
    m_uShadowCutSkinModel         = m_shadowCutoutSkinnedShader.GetUniformLocation("uModel");
    m_uShadowCutSkinUseBones      = m_shadowCutoutSkinnedShader.GetUniformLocation("uUseSkinning");
    m_uShadowCutSkinAlbedo        = m_shadowCutoutSkinnedShader.GetUniformLocation("uAlbedo");
    m_uShadowCutSkinUvTiling      = m_shadowCutoutSkinnedShader.GetUniformLocation("uUvTiling");
    m_uShadowCutSkinAlphaCutoff   = m_shadowCutoutSkinnedShader.GetUniformLocation("uAlphaCutoff");
    m_uShadowCutSkinTime          = m_shadowCutoutSkinnedShader.GetUniformLocation("uTime");
    m_uShadowCutSkinWindStrength  = m_shadowCutoutSkinnedShader.GetUniformLocation("uWindStrength");
    m_shadowCutoutSkinnedShader.BindUniformBlock("BoneBlock", 0);

    // Ring-buffered UBOs for skinned bone matrices (avoids Mali/TBDR stalls from overwriting an in-flight UBO)
    {
        std::vector<glm::mat4> identityBones(assets::kMaxBones, glm::mat4(1.0f));
        glGenBuffers(kBoneUboRingSize, m_boneUbos);
        for (int i = 0; i < kBoneUboRingSize; ++i) {
            glBindBuffer(GL_UNIFORM_BUFFER, m_boneUbos[i]);
            glBufferData(GL_UNIFORM_BUFFER,
                         static_cast<GLsizeiptr>(identityBones.size() * sizeof(glm::mat4)),
                         identityBones.data(),
                         GL_STREAM_DRAW);
        }
        m_boneUboRingIdx = 0;
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_boneUbos[0]);
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }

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

    // Pre-allocated GPU instance buffer for static glTF/FBX models
    glGenBuffers(1, &m_modelInstanceVbo);
    glBindBuffer(GL_ARRAY_BUFFER, m_modelInstanceVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(kMaxInstancesPerBatch * sizeof(ModelInstanceData)),
                 nullptr,
                 GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    m_modelInstanceScratch.reserve(kMaxInstancesPerBatch);
    m_staticModelBatchScratch.reserve(256);

    if (!m_hudShader.Compile(kHudVertexShader, kHudFragmentShader)) {
        return false;
    }
    m_uHudRect = m_hudShader.GetUniformLocation("uRect");
    m_uHudColor = m_hudShader.GetUniformLocation("uColor");

    if (!m_vfxShader.Compile(kVfxVertexShader, kVfxFragmentShader)) {
        return false;
    }
    m_uVfxViewProj = m_vfxShader.GetUniformLocation("uViewProj");
    m_uVfxPos = m_vfxShader.GetUniformLocation("uPos");
    m_uVfxRight = m_vfxShader.GetUniformLocation("uRight");
    m_uVfxUp = m_vfxShader.GetUniformLocation("uUp");
    m_uVfxUvRect = m_vfxShader.GetUniformLocation("uUvRect");
    m_uVfxTint = m_vfxShader.GetUniformLocation("uTint");
    m_uVfxTex = m_vfxShader.GetUniformLocation("uTex");
    m_uVfxAdditive = m_vfxShader.GetUniformLocation("uAdditive");
    m_vfxWorldQueue.reserve(256);
    m_vfxViewmodelQueue.reserve(32);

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
    m_skinnedQueue.reserve(128);
    m_skinnedSortScratch.reserve(128);
    m_viewmodelQueue.reserve(32);
    m_viewmodelSkinnedQueue.reserve(16);

    InitializeSkyboxAndEnv();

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
    m_modelInstanceScratch.clear();
    m_staticModelBatchScratch.clear();

    if (m_modelInstanceVbo != 0) {
        glDeleteBuffers(1, &m_modelInstanceVbo);
        m_modelInstanceVbo = 0;
    }
    if (m_boneUbos[0] != 0) {
        glDeleteBuffers(kBoneUboRingSize, m_boneUbos);
        for (int i = 0; i < kBoneUboRingSize; ++i) m_boneUbos[i] = 0;
    }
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
    DestroyScaleFbo();
    DestroySkyboxAndEnv();
    DestroyShadowMap();
    m_shadowCutoutSkinnedShader.Destroy();
    m_shadowSkinnedShader.Destroy();
    m_shadowCutoutShader.Destroy();
    m_shadowShader.Destroy();
    m_vfxShader.Destroy();
    m_hudShader.Destroy();
    m_foliageShader.Destroy();
    m_litMobileDiffuseShader.Destroy();
    m_mobileDiffuseAlphaShader.Destroy();
    m_mobileDiffuseShader.Destroy();
    m_skinnedShader.Destroy();
    m_litShader.Destroy();
}

bool ForwardRenderer::InitializeSkyboxAndEnv() {
    DestroySkyboxAndEnv();
    if (!m_skyboxShader.Compile(kSkyboxVertexShader, kSkyboxFragmentShader)) {
        FPS_LOG_WARN("Skybox shader compilation failed");
        return false;
    }
    m_uSkyViewProj = m_skyboxShader.GetUniformLocation("uSkyViewProj");
    m_uSkyEnvMap = m_skyboxShader.GetUniformLocation("uEnvMap");

    static constexpr float kCubeVerts[108] = {
        -1.0f,  1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f, -1.0f, -1.0f,
         1.0f, -1.0f, -1.0f,  1.0f,  1.0f, -1.0f, -1.0f,  1.0f, -1.0f,
        -1.0f, -1.0f,  1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f, -1.0f,
        -1.0f,  1.0f, -1.0f, -1.0f,  1.0f,  1.0f, -1.0f, -1.0f,  1.0f,
         1.0f, -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f,
         1.0f,  1.0f,  1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f, -1.0f,
        -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f,  1.0f,
         1.0f,  1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f,
        -1.0f,  1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f,
         1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f,
        -1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f,  1.0f, -1.0f, -1.0f,
         1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f
    };
    glGenVertexArrays(1, &m_skyboxVao);
    glGenBuffers(1, &m_skyboxVbo);
    glBindVertexArray(m_skyboxVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_skyboxVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kCubeVerts), kCubeVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
    glBindVertexArray(0);

    glGenTextures(1, &m_envCubemap);
    m_envDirty = true;
    RebuildEnvCubemap();
    return true;
}

void ForwardRenderer::DestroySkyboxAndEnv() {
    if (m_envCubemap != 0) {
        glDeleteTextures(1, &m_envCubemap);
        m_envCubemap = 0;
    }
    if (m_skyboxVbo != 0) {
        glDeleteBuffers(1, &m_skyboxVbo);
        m_skyboxVbo = 0;
    }
    if (m_skyboxVao != 0) {
        glDeleteVertexArrays(1, &m_skyboxVao);
        m_skyboxVao = 0;
    }
    m_skyboxShader.Destroy();
}

void ForwardRenderer::SetEnvironment(const EnvironmentConfig& env) {
    auto vecChanged = [](const glm::vec3& a, const glm::vec3& b) {
        return glm::dot(a - b, a - b) > 1e-6f;
    };
    const bool cubemapChanged =
        (env.usePanorama != m_env.usePanorama) ||
        (env.panoramaPath != m_env.panoramaPath) ||
        vecChanged(env.skyZenithColor, m_env.skyZenithColor) ||
        vecChanged(env.skyHorizonColor, m_env.skyHorizonColor) ||
        vecChanged(env.groundColor, m_env.groundColor) ||
        vecChanged(env.sunDirection, m_env.sunDirection) ||
        vecChanged(env.sunColor, m_env.sunColor) ||
        std::abs(env.skyExposure - m_env.skyExposure) > 1e-4f ||
        std::abs(env.skyRotationDeg - m_env.skyRotationDeg) > 1e-3f;

    m_env = env;
    SetDirectionalLight(env.sunDirection, env.sunColor * std::max(env.sunIntensity, 0.0f));
    if (cubemapChanged) {
        m_envDirty = true;
    }
}

void ForwardRenderer::RebuildEnvCubemap() {
    if (m_envCubemap == 0) return;
    m_envDirty = false;

    constexpr int kFaceSize = 128;
    m_envMaxMip = 7.0f; // log2(128) = 7

    // Optional equirectangular panorama load (supports .hdr via stbi_loadf or .png/.jpg via stbi_load)
    int panoW = 0, panoH = 0, panoCh = 0;
    std::vector<float> panoFloat;
    bool hasPano = false;
    if (m_env.usePanorama && !m_env.panoramaPath.empty()) {
        stbi_set_flip_vertically_on_load(0);
        if (stbi_is_hdr(m_env.panoramaPath.c_str())) {
            if (float* hdr = stbi_loadf(m_env.panoramaPath.c_str(), &panoW, &panoH, &panoCh, 3)) {
                panoFloat.assign(hdr, hdr + static_cast<size_t>(panoW) * static_cast<size_t>(panoH) * 3u);
                stbi_image_free(hdr);
                hasPano = (panoW > 0 && panoH > 0);
            }
        } else if (unsigned char* ldr = stbi_load(m_env.panoramaPath.c_str(), &panoW, &panoH, &panoCh, 3)) {
            const size_t total = static_cast<size_t>(panoW) * static_cast<size_t>(panoH) * 3u;
            panoFloat.resize(total);
            for (size_t i = 0; i < total; ++i) {
                panoFloat[i] = static_cast<float>(ldr[i]) / 255.0f;
            }
            stbi_image_free(ldr);
            hasPano = (panoW > 0 && panoH > 0);
        }
    }

    const float sunLen = glm::length(m_env.sunDirection);
    const glm::vec3 toSun = (sunLen > 1e-4f) ? (-m_env.sunDirection / sunLen) : glm::normalize(glm::vec3{0.45f, 0.85f, 0.35f});
    const float rotRad = glm::radians(m_env.skyRotationDeg);
    const float cosR = std::cos(rotRad);
    const float sinR = std::sin(rotRad);
    const float exposure = std::max(m_env.skyExposure, 0.05f);

    auto sampleSky = [&](glm::vec3 d) -> glm::vec3 {
        // Apply horizontal sky yaw rotation
        const glm::vec3 dir{d.x * cosR - d.z * sinR, d.y, d.x * sinR + d.z * cosR};
        if (hasPano) {
            constexpr float kInvTwoPi = 0.159154943f;
            constexpr float kInvPi = 0.318309886f;
            float u = std::atan2(dir.z, dir.x) * kInvTwoPi + 0.5f;
            float v = std::acos(std::clamp(dir.y, -1.0f, 1.0f)) * kInvPi;
            u = u - std::floor(u);
            v = std::clamp(v, 0.0f, 1.0f);
            const int px = std::clamp(static_cast<int>(u * static_cast<float>(panoW - 1)), 0, panoW - 1);
            const int py = std::clamp(static_cast<int>(v * static_cast<float>(panoH - 1)), 0, panoH - 1);
            const size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(panoW) + static_cast<size_t>(px)) * 3u;
            glm::vec3 c{panoFloat[idx], panoFloat[idx + 1], panoFloat[idx + 2]};
            c *= exposure;
            // Soft Reinhard tone-map so HDR peaks fit cleanly in RGBA8 cubemap
            return c / (glm::vec3(1.0f) + c * 0.45f);
        }

        // Analytic Procedural Sky + Ground + Sun Disc/Halo
        const float y = dir.y;
        glm::vec3 col;
        if (y >= 0.0f) {
            const float t = std::pow(std::clamp(y, 0.0f, 1.0f), 0.55f);
            col = glm::mix(m_env.skyHorizonColor, m_env.skyZenithColor, t);
        } else {
            const float t = std::pow(std::clamp(-y, 0.0f, 1.0f), 0.45f);
            col = glm::mix(m_env.skyHorizonColor * 0.65f, m_env.groundColor, t);
        }
        const float sunCos = std::max(glm::dot(dir, toSun), 0.0f);
        const float sunHalo = std::pow(sunCos, 16.0f) * 0.35f;
        const float sunDisc = std::pow(sunCos, 320.0f) * 1.85f;
        col += m_env.sunColor * (sunHalo + sunDisc);
        col *= exposure;
        return glm::clamp(col, glm::vec3(0.0f), glm::vec3(1.0f));
    };

    auto faceDir = [](int face, float u, float v) -> glm::vec3 {
        // Standard OpenGL cubemap face orientation (u, v in [-1, 1])
        switch (face) {
            case 0: return glm::normalize(glm::vec3{ 1.0f, -v, -u}); // +X
            case 1: return glm::normalize(glm::vec3{-1.0f, -v,  u}); // -X
            case 2: return glm::normalize(glm::vec3{ u,  1.0f,  v}); // +Y
            case 3: return glm::normalize(glm::vec3{ u, -1.0f, -v}); // -Y
            case 4: return glm::normalize(glm::vec3{ u, -v,  1.0f}); // +Z
            default: return glm::normalize(glm::vec3{-u, -v, -1.0f}); // -Z
        }
    };

    glBindTexture(GL_TEXTURE_CUBE_MAP, m_envCubemap);
    std::vector<uint8_t> facePixels(static_cast<size_t>(kFaceSize) * static_cast<size_t>(kFaceSize) * 4u);
    for (int face = 0; face < 6; ++face) {
        for (int y = 0; y < kFaceSize; ++y) {
            const float v = ((static_cast<float>(y) + 0.5f) / static_cast<float>(kFaceSize)) * 2.0f - 1.0f;
            for (int x = 0; x < kFaceSize; ++x) {
                const float u = ((static_cast<float>(x) + 0.5f) / static_cast<float>(kFaceSize)) * 2.0f - 1.0f;
                const glm::vec3 c = glm::clamp(sampleSky(faceDir(face, u, v)), glm::vec3(0.0f), glm::vec3(1.0f));
                const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(kFaceSize) + static_cast<size_t>(x)) * 4u;
                facePixels[o + 0] = static_cast<uint8_t>(c.r * 255.0f + 0.5f);
                facePixels[o + 1] = static_cast<uint8_t>(c.g * 255.0f + 0.5f);
                facePixels[o + 2] = static_cast<uint8_t>(c.b * 255.0f + 0.5f);
                facePixels[o + 3] = 255;
            }
        }
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA8, kFaceSize, kFaceSize, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, facePixels.data());
    }
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
}

void ForwardRenderer::RenderSkybox(const Camera& camera) {
    if (!m_skyboxEnabled || m_envCubemap == 0 || m_skyboxVao == 0 || !m_skyboxShader.IsValid()) return;

    const glm::mat4 rotView = glm::mat4(glm::mat3(camera.GetViewMatrix()));
    const glm::mat4 skyVP = camera.GetProjectionMatrix() * rotView;

    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);

    m_skyboxShader.Bind();
    m_skyboxShader.SetMat4(m_uSkyViewProj, skyVP);
    m_skyboxShader.SetInt(m_uSkyEnvMap, 6);
    glActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_CUBE_MAP, m_envCubemap);

    glBindVertexArray(m_skyboxVao);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glBindVertexArray(0);

    glEnable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
}

bool ForwardRenderer::InitializeShadowMap() {
#if defined(FPS_USE_GLES3)
    const int initNear = std::clamp(m_env.shadowNearResolution, 256, 1024);
    const int initFar = std::clamp(m_env.shadowFarResolution, 256, 512);
#else
    const int initNear = std::clamp(m_env.shadowNearResolution, 256, 4096);
    const int initFar = std::clamp(m_env.shadowFarResolution, 256, 4096);
#endif
    return EnsureShadowMaps(initNear, initFar);
}

bool ForwardRenderer::EnsureShadowMaps(int nearRes, int farRes) {
    GLint maxTexSize = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexSize);
    const int maxAllowed = std::max(256, std::min(static_cast<int>(maxTexSize), 4096));
    nearRes = std::clamp(nearRes, 256, maxAllowed);
    farRes = std::clamp(farRes, 256, maxAllowed);

    if (m_shadowFbo != 0 && m_shadowDepthTex != 0 &&
        m_shadowFarFbo != 0 && m_shadowFarDepthTex != 0 &&
        m_shadowNearRes == nearRes && m_shadowFarRes == farRes) {
        return true;
    }

    DestroyShadowMap();

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    auto createDepthFbo = [](uint32_t& outFbo, uint32_t& outTex, int size) -> bool {
        glGenFramebuffers(1, &outFbo);
        glGenTextures(1, &outTex);

        glBindTexture(GL_TEXTURE_2D, outTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24,
                     size, size, 0,
                     GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glBindFramebuffer(GL_FRAMEBUFFER, outFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, outTex, 0);
#if defined(FPS_USE_GLES3)
        const GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        glReadBuffer(GL_NONE);
#else
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
#endif
        return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    };

    const bool okNear = createDepthFbo(m_shadowFbo, m_shadowDepthTex, nearRes);
    const bool okFar = okNear && createDepthFbo(m_shadowFarFbo, m_shadowFarDepthTex, farRes);

    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glBindTexture(GL_TEXTURE_2D, 0);

    if (!okFar) {
        DestroyShadowMap();
        return false;
    }
    m_shadowNearRes = nearRes;
    m_shadowFarRes = farRes;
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
    if (m_shadowFarDepthTex != 0) {
        glDeleteTextures(1, &m_shadowFarDepthTex);
        m_shadowFarDepthTex = 0;
    }
    if (m_shadowFarFbo != 0) {
        glDeleteFramebuffers(1, &m_shadowFarFbo);
        m_shadowFarFbo = 0;
    }
    m_shadowNearRes = 0;
    m_shadowFarRes = 0;
}

uint32_t ForwardRenderer::FlushShadowQueue(std::vector<DrawCommand>& queue) {
    if (queue.empty()) {
        return 0;
    }

    auto isCutoutDraw = [](const DrawCommand& dc) -> bool {
        if (!dc.material) return false;
        return dc.material->asset.alphaMode == AlphaMode::Cutout ||
               dc.material->asset.shadingModel == ShadingModel::Foliage;
    };

    std::sort(queue.begin(), queue.end(), [&](const DrawCommand& a, const DrawCommand& b) {
        if (a.castShadow != b.castShadow) return a.castShadow > b.castShadow;
        const bool ca = isCutoutDraw(a);
        const bool cb = isCutoutDraw(b);
        if (ca != cb) return ca < cb;
        if (ca && a.material != b.material) return a.material < b.material;
        return a.mesh < b.mesh;
    });

    // Upload only shadow-casting instances in ONE streaming buffer orphan per pass (zero Mali glBufferSubData stalls)
    m_instanceScratch.clear();
    m_instanceScratch.reserve(queue.size());
    size_t casterCount = 0;
    for (const DrawCommand& dc : queue) {
        if (!dc.castShadow) break;
        m_instanceScratch.push_back({dc.model, dc.tint});
        ++casterCount;
    }
    if (casterCount == 0) {
        return 0;
    }
    glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(m_instanceScratch.size() * sizeof(InstanceData)),
                 m_instanceScratch.data(),
                 GL_STREAM_DRAW);

    uint32_t drawCalls = 0;
    bool usingCutoutSh = false;
    uint32_t lastCutAlbedo = 0xFFFFFFFFu;
    size_t i = 0;
    while (i < casterCount) {
        const DrawCommand& head = queue[i];
        const Mesh* batchMesh = head.mesh;
        if (!batchMesh) {
            ++i;
            continue;
        }
        const bool cutout = isCutoutDraw(head);
        const GpuMaterial* batchMat = cutout ? head.material : nullptr;
        const size_t batchStart = i;
        while (i < casterCount && queue[i].mesh == batchMesh &&
               isCutoutDraw(queue[i]) == cutout &&
               (!cutout || queue[i].material == batchMat)) {
            ++i;
        }
        const size_t batchCount = i - batchStart;
        if (cutout) {
            if (!usingCutoutSh) {
                m_shadowCutoutShader.Bind();
                m_shadowCutoutShader.SetInt(m_uShadowCutAlbedo, 0);
                m_shadowCutoutShader.SetFloat(m_uShadowCutTime, m_elapsedTime);
                usingCutoutSh = true;
            }
            const Texture* tex = (batchMat && batchMat->hasAlbedo) ? &batchMat->albedoTex : head.texture;
            if (tex && tex->GetId() != lastCutAlbedo) {
                tex->Bind(0);
                lastCutAlbedo = tex->GetId();
            }
            const bool isFol = (batchMat && batchMat->asset.shadingModel == ShadingModel::Foliage);
            const glm::vec2 tiling = batchMat ? batchMat->asset.uvTiling : glm::vec2{1.0f, 1.0f};
            const float cutoff = batchMat ? std::max(batchMat->asset.alphaCutoff, 0.01f) : 0.5f;
            m_shadowCutoutShader.SetVec4(m_uShadowCutUvTiling, {tiling.x, tiling.y, 0.0f, 0.0f});
            m_shadowCutoutShader.SetFloat(m_uShadowCutAlphaCutoff, cutoff);
            m_shadowCutoutShader.SetFloat(m_uShadowCutWindStrength, isFol ? 0.055f : 0.0f);
        }
        batchMesh->DrawInstanced(m_instanceVbo,
                                 static_cast<uint32_t>(batchCount),
                                 static_cast<uint32_t>(sizeof(InstanceData)),
                                 batchStart * sizeof(InstanceData));
        ++drawCalls;
    }
    return drawCalls;
}

void ForwardRenderer::SetRenderScale(float scale) {
    m_renderScale = std::clamp(scale, 0.50f, 1.0f);
    if (m_renderScale >= 0.99f) {
        DestroyScaleFbo();
    }
}

void ForwardRenderer::DestroyScaleFbo() {
    if (m_scaleDepthRbo != 0) {
        glDeleteRenderbuffers(1, &m_scaleDepthRbo);
        m_scaleDepthRbo = 0;
    }
    if (m_scaleColorTex != 0) {
        glDeleteTextures(1, &m_scaleColorTex);
        m_scaleColorTex = 0;
    }
    if (m_scaleFbo != 0) {
        glDeleteFramebuffers(1, &m_scaleFbo);
        m_scaleFbo = 0;
    }
    m_scaleFboW = 0;
    m_scaleFboH = 0;
}

bool ForwardRenderer::EnsureScaleFbo(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (m_scaleFbo != 0 && m_scaleFboW == width && m_scaleFboH == height) {
        return true;
    }
    DestroyScaleFbo();

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    glGenFramebuffers(1, &m_scaleFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_scaleFbo);

    glGenTextures(1, &m_scaleColorTex);
    glBindTexture(GL_TEXTURE_2D, m_scaleColorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_scaleColorTex, 0);

    glGenRenderbuffers(1, &m_scaleDepthRbo);
    glBindRenderbuffer(GL_RENDERBUFFER, m_scaleDepthRbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, width, height);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_scaleDepthRbo);

    const bool ok = (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    if (!ok) {
        DestroyScaleFbo();
        return false;
    }
    m_scaleFboW = width;
    m_scaleFboH = height;
    return true;
}

void ForwardRenderer::UploadBoneMatrices(const glm::mat4* matrices, int count) {
    if (m_boneUbos[0] == 0 || !matrices || count <= 0) return;
    const int uploadCount = std::min(count, assets::kMaxBones);
    m_boneUboRingIdx = (m_boneUboRingIdx + 1) % kBoneUboRingSize;
    const uint32_t ubo = m_boneUbos[m_boneUboRingIdx];
    glBindBuffer(GL_UNIFORM_BUFFER, ubo);
    glBufferData(GL_UNIFORM_BUFFER,
                 static_cast<GLsizeiptr>(uploadCount) * static_cast<GLsizeiptr>(sizeof(glm::mat4)),
                 matrices,
                 GL_STREAM_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubo);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
}

glm::mat4 ForwardRenderer::RenderShadowCascade(const Camera& camera, uint32_t fbo, int mapSize, float extent) {
    if (fbo == 0 || mapSize <= 0 || extent <= 0.1f) {
        return glm::mat4(1.0f);
    }

    // Center shadow frustum around camera (including Y height) and snap in light-space to texel increments
    const glm::vec3 camPos = camera.GetPosition();
    const glm::vec3 upAxis = (std::abs(m_lightDir.y) > 0.96f) ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
    const float backDist = std::max(extent * 2.2f, 95.0f);
    const float farPlane = std::max(extent * 4.8f, 260.0f);
    const glm::mat4 lightView = glm::lookAt(camPos - m_lightDir * backDist, camPos, upAxis);

    const float texelWorld = (extent * 2.0f) / static_cast<float>(mapSize);
    const glm::vec4 originLS = lightView * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    const float snapX = std::round(originLS.x / texelWorld) * texelWorld - originLS.x;
    const float snapY = std::round(originLS.y / texelWorld) * texelWorld - originLS.y;

    glm::mat4 lightProj = glm::ortho(-extent, extent, -extent, extent, 0.5f, farPlane);
    lightProj[3][0] += snapX / extent;
    lightProj[3][1] += snapY / extent;
    const glm::mat4 lightSpaceMat = lightProj * lightView;

    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, mapSize, mapSize);
    glClear(GL_DEPTH_BUFFER_BIT);

    // Static instanced casters
    m_shadowCutoutShader.Bind();
    m_shadowCutoutShader.SetMat4(m_uShadowCutLightSpaceMat, lightSpaceMat);
    m_shadowShader.Bind();
    m_shadowShader.SetMat4(m_uShadowLightSpaceMat, lightSpaceMat);
    m_stats.shadowDrawCalls += FlushShadowQueue(m_drawQueue);

    // Skinned & custom model casters (culled to cascade bounds with generous vertical tolerance for tall buildings)
    if (!m_skinnedQueue.empty()) {
        const float cullLimitBase = extent * 1.45f;
        int activeShadowSh = -1; // 0 = opaque, 1 = cutout
        uint32_t lastCutAlbedoId = 0xFFFFFFFFu;
        for (const SkinnedDrawCommand& scmd : m_skinnedQueue) {
            if (!scmd.modelAsset) continue;
            // Skip alpha-blended transparent meshes (glass, water, etc.) from casting opaque shadows
            const GpuMaterial* ovMat = scmd.materialOverride;
            if (ovMat && ovMat->asset.alphaMode == AlphaMode::Blend) continue;
            const auto& subs = scmd.modelAsset->GetSubMeshes();
            if (subs.empty()) continue;

            const bool isFoliage = (ovMat && ovMat->asset.shadingModel == ShadingModel::Foliage);
            const bool isCutout = isFoliage || (ovMat && ovMat->asset.alphaMode == AlphaMode::Cutout);
            const bool hasBones = scmd.modelAsset->HasSkinning() && scmd.boneMatrices != nullptr && scmd.boneCount > 0;
            const glm::vec3 col0{scmd.model[0]};
            const glm::vec3 col1{scmd.model[1]};
            const glm::vec3 col2{scmd.model[2]};
            const float maxScale = std::max({glm::length(col0), glm::length(col1), glm::length(col2), 0.001f});

            auto isInsideShadowFrustum = [&](const GpuSubMesh& sub) -> bool {
                const glm::vec3 localCenter = (sub.aabbMin + sub.aabbMax) * 0.5f;
                const glm::vec3 worldCenter = glm::vec3(scmd.model * glm::vec4(localCenter, 1.0f));
                const float worldRadius = glm::length(sub.aabbMax - sub.aabbMin) * 0.5f * maxScale + (hasBones ? 1.5f : 0.25f);
                const float limit = cullLimitBase + worldRadius;
                return std::abs(worldCenter.x - camPos.x) <= limit &&
                       std::abs(worldCenter.z - camPos.z) <= limit;
            };

            bool uploadedModelState = false;
            auto drawShadowSub = [&](const GpuSubMesh& sub) {
                if (!isInsideShadowFrustum(sub)) return;
                if (isCutout) {
                    if (activeShadowSh != 1) {
                        m_shadowCutoutSkinnedShader.Bind();
                        m_shadowCutoutSkinnedShader.SetMat4(m_uShadowCutSkinLightSpaceMat, lightSpaceMat);
                        m_shadowCutoutSkinnedShader.SetInt(m_uShadowCutSkinAlbedo, 0);
                        m_shadowCutoutSkinnedShader.SetFloat(m_uShadowCutSkinTime, m_elapsedTime);
                        activeShadowSh = 1;
                    }
                    if (!uploadedModelState) {
                        m_shadowCutoutSkinnedShader.SetMat4(m_uShadowCutSkinModel, scmd.model);
                        if (hasBones) {
                            UploadBoneMatrices(scmd.boneMatrices, scmd.boneCount);
                        }
                        uploadedModelState = true;
                    }
                    const Texture* albedoTex = (ovMat && ovMat->hasAlbedo) ? &ovMat->albedoTex : &scmd.modelAsset->GetSubMeshTexture(sub);
                    if (albedoTex && albedoTex->GetId() != lastCutAlbedoId) {
                        albedoTex->Bind(0);
                        lastCutAlbedoId = albedoTex->GetId();
                    }
                    const glm::vec2 tiling = ovMat ? ovMat->asset.uvTiling : glm::vec2{1.0f, 1.0f};
                    const float cutoff = ovMat ? std::max(ovMat->asset.alphaCutoff, 0.01f) : 0.5f;
                    m_shadowCutoutSkinnedShader.SetVec4(m_uShadowCutSkinUvTiling, {tiling.x, tiling.y, 0.0f, 0.0f});
                    m_shadowCutoutSkinnedShader.SetFloat(m_uShadowCutSkinAlphaCutoff, cutoff);
                    m_shadowCutoutSkinnedShader.SetFloat(m_uShadowCutSkinWindStrength, isFoliage ? 0.055f : 0.0f);
                    m_shadowCutoutSkinnedShader.SetFloat(m_uShadowCutSkinUseBones, (hasBones && sub.isSkinned) ? 1.0f : 0.0f);
                } else {
                    if (activeShadowSh != 0) {
                        m_shadowSkinnedShader.Bind();
                        m_shadowSkinnedShader.SetMat4(m_uShadowSkinLightSpaceMat, lightSpaceMat);
                        activeShadowSh = 0;
                    }
                    if (!uploadedModelState) {
                        m_shadowSkinnedShader.SetMat4(m_uShadowSkinModel, scmd.model);
                        if (hasBones) {
                            UploadBoneMatrices(scmd.boneMatrices, scmd.boneCount);
                        }
                        uploadedModelState = true;
                    }
                    m_shadowSkinnedShader.SetFloat(m_uShadowSkinUseBones, (hasBones && sub.isSkinned) ? 1.0f : 0.0f);
                }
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

    return lightSpaceMat;
}

ForwardRenderer::ShadowCascadeResult ForwardRenderer::RenderShadowPass(const Camera& camera) {
    ShadowCascadeResult result{};
    if (!m_shadowsEnabled) {
        return result;
    }

    const int reqNearRes = std::clamp(m_env.shadowNearResolution, 256, 4096);
    const int reqFarRes = std::clamp(m_env.shadowFarResolution, 256, 4096);
    if (!EnsureShadowMaps(reqNearRes, reqFarRes)) {
        return result;
    }

    const float nearExtent = std::clamp(m_env.shadowNearDistance, 5.0f, 200.0f);
    const float farExtent = std::max(std::clamp(m_env.shadowFarDistance, 15.0f, 400.0f), nearExtent + 5.0f);

    GLint prevFbo = 0;
    GLint prevViewport[4] = {0, 0, m_viewportWidth, m_viewportHeight};
    GLboolean prevCull = glIsEnabled(GL_CULL_FACE);
    GLboolean prevDepth = glIsEnabled(GL_DEPTH_TEST);
    GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean prevDepthMask = GL_TRUE;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &prevDepthMask);

    // Force deterministic depth-only state regardless of prior ImGui/HUD/VFX passes
    // Disable backface culling so single-sided walls, roofs, and props reliably cast shadows
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.8f, 3.5f);

    m_stats.shadowDrawCalls = 0;
    result.nearMat = RenderShadowCascade(camera, m_shadowFbo, m_shadowNearRes, nearExtent);
    result.farMat = RenderShadowCascade(camera, m_shadowFarFbo, m_shadowFarRes, farExtent);

    glDisable(GL_POLYGON_OFFSET_FILL);
    if (prevCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (prevScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    glDepthMask(prevDepthMask);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    return result;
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
    m_vertexLights.clear();
    m_pixelLights.clear();
    m_vfxWorldQueue.clear();
    m_vfxViewmodelQueue.clear();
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

void ForwardRenderer::SubmitLight(const SceneLight& light) {
    if (light.intensity <= 0.0001f || light.range <= 0.01f) {
        return;
    }
    if (light.vertexOnly) {
        m_vertexLights.push_back(light);
    } else {
        m_pixelLights.push_back(light);
    }
}

void ForwardRenderer::SubmitVfx(const VfxDrawCommand& cmd) {
    if (!cmd.texture || cmd.texture->GetId() == 0) return;
    if (cmd.isViewmodel) {
        m_vfxViewmodelQueue.push_back(cmd);
    } else {
        m_vfxWorldQueue.push_back(cmd);
    }
}

uint32_t ForwardRenderer::FlushBatchedQueue(std::vector<DrawCommand>& queue) {
    if (queue.empty()) {
        return 0;
    }

    // Sort opaque batches before alpha-blended batches, then by (shadingModel, mesh, material, texture, lightmap)
    std::sort(queue.begin(), queue.end(), [](const DrawCommand& a, const DrawCommand& b) {
        const bool blendA = (a.material && a.material->asset.alphaMode == AlphaMode::Blend) || (a.tint.a < 0.99f);
        const bool blendB = (b.material && b.material->asset.alphaMode == AlphaMode::Blend) || (b.tint.a < 0.99f);
        if (blendA != blendB) return blendA < blendB;
        const bool ma = (a.material && a.material->asset.shadingModel == ShadingModel::MobileDiffuse);
        const bool mb = (b.material && b.material->asset.shadingModel == ShadingModel::MobileDiffuse);
        if (ma != mb) return ma < mb;
        if (a.mesh != b.mesh) return a.mesh < b.mesh;
        if (a.material != b.material) return a.material < b.material;
        if (a.texture != b.texture) return a.texture < b.texture;
        return a.lightmap < b.lightmap;
    });

    // Upload all primitive instances in ONE streaming buffer orphan per pass (zero Mali glBufferSubData stalls)
    m_instanceScratch.clear();
    m_instanceScratch.reserve(queue.size());
    for (const DrawCommand& dc : queue) {
        const glm::vec4 finalTint = dc.material ? (dc.tint * dc.material->asset.baseColor) : dc.tint;
        m_instanceScratch.push_back({dc.model, finalTint});
    }
    glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(m_instanceScratch.size() * sizeof(InstanceData)),
                 m_instanceScratch.data(),
                 GL_STREAM_DRAW);

    uint32_t drawCalls = 0;
    bool boundMobileDiff = false;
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

        const bool useMobileDiff = (batchMat && batchMat->asset.shadingModel == ShadingModel::MobileDiffuse && m_litMobileDiffuseShader.IsValid());
        if (useMobileDiff != boundMobileDiff) {
            if (useMobileDiff) {
                m_litMobileDiffuseShader.Bind();
            } else {
                m_litShader.Bind();
            }
            boundMobileDiff = useMobileDiff;
        }

        const size_t batchStart = i;
        bool hasTranslucentTint = false;
        while (i < queue.size() &&
               queue[i].mesh == batchMesh &&
               queue[i].material == batchMat &&
               queue[i].texture == batchTex &&
               queue[i].lightmap == batchLm) {
            if (m_instanceScratch[i].tint.a < 0.99f) {
                hasTranslucentTint = true;
            }
            ++i;
        }
        const size_t batchCount = i - batchStart;

        if (batchMat && batchMat->hasAlbedo) {
            batchMat->albedoTex.Bind(0);
        } else if (batchTex) {
            batchTex->Bind(0);
        }

        if (boundMobileDiff) {
            if (batchLm) {
                batchLm->Bind(1);
                m_litMobileDiffuseShader.SetFloat(m_uLitMobDiff.useLightmap, 1.0f);
            } else {
                m_litMobileDiffuseShader.SetFloat(m_uLitMobDiff.useLightmap, 0.0f);
            }
            const auto& ma = batchMat->asset;
            const float cutoff = (ma.alphaMode == AlphaMode::Cutout) ? ma.alphaCutoff : 0.0f;
            m_litMobileDiffuseShader.SetVec4(m_uLitMobDiff.uvTiling, {ma.uvTiling.x, ma.uvTiling.y, 0.0f, 0.0f});
            m_litMobileDiffuseShader.SetFloat(m_uLitMobDiff.alphaCutoff, cutoff);
            m_litMobileDiffuseShader.SetVec3(m_uLitMobDiff.emissiveColor, ma.emissiveColor);
        } else {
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
        }

        const bool isBlend = (batchMat && batchMat->asset.alphaMode == AlphaMode::Blend) || hasTranslucentTint;
        const bool isCutout = (batchMat && batchMat->asset.alphaMode == AlphaMode::Cutout);
        if (isBlend) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
        }
        if (isCutout) {
            glDisable(GL_CULL_FACE);
        }

        batchMesh->DrawInstanced(m_instanceVbo,
                                 static_cast<uint32_t>(batchCount),
                                 static_cast<uint32_t>(sizeof(InstanceData)),
                                 batchStart * sizeof(InstanceData));

        if (isCutout) {
            glEnable(GL_CULL_FACE);
        }
        if (isBlend) {
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }
        ++drawCalls;
    }

    if (boundMobileDiff) {
        m_litShader.Bind();
    }

    return drawCalls;
}

void ForwardRenderer::Flush(const Camera& camera, float viewmodelFovDegrees) {
    // Advance foliage wind timer cleanly without requiring extra caller plumbing
    {
        const int64_t nowTicks = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (m_lastTimeTicks == 0) {
            m_lastTimeTicks = nowTicks;
        } else {
            const float dt = std::clamp(static_cast<float>(nowTicks - m_lastTimeTicks) * 0.001f, 0.0f, 0.1f);
            m_elapsedTime += dt;
            if (m_elapsedTime > 10000.0f) m_elapsedTime -= 10000.0f;
            m_lastTimeTicks = nowTicks;
        }
    }

    // Pass 0: Directional Shadow Maps (2-Cascade Near + Far PCF)
    const ShadowCascadeResult shadowCascades = RenderShadowPass(camera);
    const glm::mat4& lightSpaceMat = shadowCascades.nearMat;
    const glm::mat4& lightSpaceMatFar = shadowCascades.farMat;
    const bool useShadows = m_shadowsEnabled && (m_shadowDepthTex != 0) && (m_shadowFarDepthTex != 0);
    const float shadowNearDist = std::clamp(m_env.shadowNearDistance, 5.0f, 200.0f);
    const float shadowFarDist = std::max(std::clamp(m_env.shadowFarDistance, 15.0f, 400.0f), shadowNearDist + 5.0f);
    const glm::vec4 shadowCascadeParamsU{shadowNearDist, shadowFarDist, 0.0f, 0.0f};

    // Optional Dynamic Resolution Scaling (renders 3D world + viewmodel at scaledW x scaledH, then hardware-blits to native viewport)
    GLint targetFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &targetFbo);
    bool usingScaleFbo = false;
    if (m_renderScale < 0.99f && targetFbo == 0 && m_viewportWidth > 0 && m_viewportHeight > 0) {
        const int scaledW = std::max(64, static_cast<int>(static_cast<float>(m_viewportWidth) * m_renderScale + 0.5f));
        const int scaledH = std::max(64, static_cast<int>(static_cast<float>(m_viewportHeight) * m_renderScale + 0.5f));
        if (EnsureScaleFbo(scaledW, scaledH)) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_scaleFbo);
            glViewport(0, 0, scaledW, scaledH);
            glClearColor(0.08f, 0.11f, 0.16f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            usingScaleFbo = true;
        }
    }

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

    // Bind shadow depth maps: Near -> unit 5, Far -> unit 7
    if (useShadows) {
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, m_shadowDepthTex);
        glActiveTexture(GL_TEXTURE7);
        glBindTexture(GL_TEXTURE_2D, m_shadowFarDepthTex);
        glActiveTexture(GL_TEXTURE0);
    }

    // Prepare dynamic Vertex Lights and Per-Pixel Lights (nearest to camera prioritized if > 16)
    const glm::vec3 camPos = camera.GetPosition();
    auto packLights = [&](std::vector<SceneLight>& src, int maxCount,
                          glm::vec4* outPosRange, glm::vec4* outColorInner, glm::vec4* outDirOuter) -> int {
        if (static_cast<int>(src.size()) > maxCount) {
            std::partial_sort(src.begin(), src.begin() + maxCount, src.end(),
                [&](const SceneLight& a, const SceneLight& b) {
                    const glm::vec3 da = a.position - camPos;
                    const glm::vec3 db = b.position - camPos;
                    const float sa = glm::dot(da, da) / std::max(a.range * a.range, 1.0f);
                    const float sb = glm::dot(db, db) / std::max(b.range * b.range, 1.0f);
                    return sa < sb;
                });
        }
        const int count = std::min(static_cast<int>(src.size()), maxCount);
        for (int i = 0; i < count; ++i) {
            const SceneLight& l = src[i];
            const float signedRange = l.dynamicOnly ? -std::max(l.range, 0.5f) : std::max(l.range, 0.5f);
            outPosRange[i] = {l.position.x, l.position.y, l.position.z, signedRange};
            outColorInner[i] = {l.color.r * l.intensity, l.color.g * l.intensity, l.color.b * l.intensity, l.cosInner};
            outDirOuter[i] = {l.direction.x, l.direction.y, l.direction.z, l.cosOuter};
        }
        return count;
    };

    glm::vec4 vPosRange[kMaxVertexLights]{};
    glm::vec4 vColorInner[kMaxVertexLights]{};
    glm::vec4 vDirOuter[kMaxVertexLights]{};
    const int vLightCount = packLights(m_vertexLights, kMaxVertexLights, vPosRange, vColorInner, vDirOuter);

    glm::vec4 pPosRange[kMaxPixelLights]{};
    glm::vec4 pColorInner[kMaxPixelLights]{};
    glm::vec4 pDirOuter[kMaxPixelLights]{};
    const int pLightCount = packLights(m_pixelLights, kMaxPixelLights, pPosRange, pColorInner, pDirOuter);

    auto uploadLights = [&](Shader& sh, int32_t uVC, int32_t uVP, int32_t uVCol, int32_t uVD,
                            int32_t uPC, int32_t uPP, int32_t uPCol, int32_t uPD) {
        sh.SetInt(uVC, vLightCount);
        if (vLightCount > 0) {
            if (uVP >= 0)   glUniform4fv(uVP, vLightCount, glm::value_ptr(vPosRange[0]));
            if (uVCol >= 0) glUniform4fv(uVCol, vLightCount, glm::value_ptr(vColorInner[0]));
            if (uVD >= 0)   glUniform4fv(uVD, vLightCount, glm::value_ptr(vDirOuter[0]));
        }
        sh.SetInt(uPC, pLightCount);
        if (pLightCount > 0) {
            if (uPP >= 0)   glUniform4fv(uPP, pLightCount, glm::value_ptr(pPosRange[0]));
            if (uPCol >= 0) glUniform4fv(uPCol, pLightCount, glm::value_ptr(pColorInner[0]));
            if (uPD >= 0)   glUniform4fv(uPD, pLightCount, glm::value_ptr(pDirOuter[0]));
        }
    };

    // Rebuild environment cubemap if settings changed, then bind to unit 6 for IBL reflections & skybox
    if (m_envDirty) {
        RebuildEnvCubemap();
    }
    if (m_envCubemap != 0) {
        glActiveTexture(GL_TEXTURE6);
        glBindTexture(GL_TEXTURE_CUBE_MAP, m_envCubemap);
    }
    const glm::mat4 identityMat4(1.0f);
    const glm::vec4 envSkyU{m_env.skyZenithColor.r, m_env.skyZenithColor.g, m_env.skyZenithColor.b, m_env.ambientIntensity};
    const glm::vec4 envHorizU{m_env.skyHorizonColor.r, m_env.skyHorizonColor.g, m_env.skyHorizonColor.b, m_env.reflectionIntensity};
    const glm::vec4 envGroundU{m_env.groundColor.r, m_env.groundColor.g, m_env.groundColor.b, m_envMaxMip};
    const glm::vec4 fogParamsU{m_env.fogColor.r, m_env.fogColor.g, m_env.fogColor.b, m_env.fogEnabled ? 1.0f : 0.0f};
    const glm::vec4 fogRangeU{m_env.fogStart, m_env.fogEnd, 0.0f, 0.0f};
    const glm::vec4 tonemapParamsU{
        m_env.tonemapEnabled ? 1.0f : 0.0f,
        std::max(m_env.tonemapExposure, 0.05f),
        std::max(m_env.colorSaturation, 0.0f),
        std::clamp(m_env.colorTemperature, 0.0f, 2.5f)
    };

    auto setupMobileDiffuseFrame = [&](Shader& sh, const MobileDiffuseUniforms& u) {
        sh.Bind();
        sh.SetMat4(u.viewProj, worldViewProj);
        sh.SetMat4(u.lightSpaceMat, lightSpaceMat);
        sh.SetMat4(u.lightSpaceMatFar, lightSpaceMatFar);
        sh.SetVec3(u.cameraPos, camera.GetPosition());
        sh.SetVec3(u.lightDir, m_lightDir);
        sh.SetVec3(u.lightColor, m_lightColor);
        sh.SetInt(u.albedo, 0);
        sh.SetInt(u.lightmap, 1);
        sh.SetInt(u.shadowMap, 5);
        sh.SetInt(u.shadowMapFar, 7);
        sh.SetVec4(u.shadowCascadeParams, shadowCascadeParamsU);
        sh.SetFloat(u.useShadows, useShadows ? 1.0f : 0.0f);
        sh.SetVec4(u.lightmapBounds, m_lightmapBounds);
        sh.SetVec4(u.envSkyColor, envSkyU);
        sh.SetVec4(u.envHorizonColor, envHorizU);
        sh.SetVec4(u.envGroundColor, envGroundU);
        sh.SetVec4(u.fogParams, fogParamsU);
        sh.SetVec4(u.fogRange, fogRangeU);
        sh.SetVec3(u.fogColor, m_env.fogColor);
        sh.SetVec4(u.tonemapParams, tonemapParamsU);
        sh.SetInt(u.vLightCount, vLightCount);
        if (vLightCount > 0) {
            if (u.vLightPosRange >= 0)   glUniform4fv(u.vLightPosRange, vLightCount, glm::value_ptr(vPosRange[0]));
            if (u.vLightColorInner >= 0) glUniform4fv(u.vLightColorInner, vLightCount, glm::value_ptr(vColorInner[0]));
            if (u.vLightDirOuter >= 0)   glUniform4fv(u.vLightDirOuter, vLightCount, glm::value_ptr(vDirOuter[0]));
        }
    };

    // Pass 1: Batched / Instanced 3D World
    for (const DrawCommand& cmd : m_visibleQueue) {
        if (cmd.material && cmd.material->asset.shadingModel == ShadingModel::MobileDiffuse) {
            setupMobileDiffuseFrame(m_litMobileDiffuseShader, m_uLitMobDiff);
            break;
        }
    }
    m_litShader.Bind();
    m_litShader.SetMat4(m_uViewProj, worldViewProj);
    m_litShader.SetMat4(m_uLightSpaceMat, lightSpaceMat);
    m_litShader.SetMat4(m_uLightSpaceMatFar, lightSpaceMatFar);
    m_litShader.SetVec3(m_uCameraPos, camera.GetPosition());
    m_litShader.SetVec3(m_uLightDir, m_lightDir);
    m_litShader.SetVec3(m_uLightColor, m_lightColor);
    m_litShader.SetInt(m_uAlbedo, 0);
    m_litShader.SetInt(m_uLightmap, 1);
    m_litShader.SetInt(m_uNormalMap, 2);
    m_litShader.SetInt(m_uOrmMap, 3);
    m_litShader.SetInt(m_uEmissiveMap, 4);
    m_litShader.SetInt(m_uShadowMap, 5);
    m_litShader.SetInt(m_uEnvMap, 6);
    m_litShader.SetInt(m_uShadowMapFar, 7);
    m_litShader.SetVec4(m_uShadowCascadeParams, shadowCascadeParamsU);
    m_litShader.SetVec4(m_uEnvSkyColor, envSkyU);
    m_litShader.SetVec4(m_uEnvHorizonColor, envHorizU);
    m_litShader.SetVec4(m_uEnvGroundColor, envGroundU);
    m_litShader.SetVec4(m_uFogParams, fogParamsU);
    m_litShader.SetVec4(m_uFogRange, fogRangeU);
    m_litShader.SetVec4(m_uTonemapParams, tonemapParamsU);
    m_litShader.SetMat4(m_uInvViewRot, identityMat4);
    m_litShader.SetFloat(m_uUseProbe, 0.0f);
    m_litShader.SetFloat(m_uProbeSkyVis, 1.0f);
    m_litShader.SetFloat(m_uUseShadows, useShadows ? 1.0f : 0.0f);
    m_litShader.SetVec4(m_uLightmapBounds, m_lightmapBounds);
    uploadLights(m_litShader, m_uVLightCount, m_uVLightPosRange, m_uVLightColorInner, m_uVLightDirOuter,
                 m_uPLightCount, m_uPLightPosRange, m_uPLightColorInner, m_uPLightDirOuter);

    m_stats.worldDrawCalls = FlushBatchedQueue(m_visibleQueue);

    // Pass 1b: Custom FBX/glTF Skinned & Animated Models
    if (!m_skinnedQueue.empty()) {
        bool skinnedFrameUploaded = false;
        auto ensureSkinnedFrameUploaded = [&]() {
            if (skinnedFrameUploaded) {
                m_skinnedShader.Bind();
                return;
            }
            skinnedFrameUploaded = true;
            m_skinnedShader.Bind();
            m_skinnedShader.SetMat4(m_uSkinViewProj, worldViewProj);
            m_skinnedShader.SetMat4(m_uSkinLightSpaceMat, lightSpaceMat);
            m_skinnedShader.SetMat4(m_uSkinLightSpaceMatFar, lightSpaceMatFar);
            m_skinnedShader.SetVec3(m_uSkinCameraPos, camera.GetPosition());
            m_skinnedShader.SetVec3(m_uSkinLightDir, m_lightDir);
            m_skinnedShader.SetVec3(m_uSkinLightColor, m_lightColor);
            m_skinnedShader.SetInt(m_uSkinAlbedo, 0);
            m_skinnedShader.SetInt(m_uSkinLightmap, 1);
            m_skinnedShader.SetInt(m_uSkinNormalMap, 2);
            m_skinnedShader.SetInt(m_uSkinOrmMap, 3);
            m_skinnedShader.SetInt(m_uSkinEmissiveMap, 4);
            m_skinnedShader.SetInt(m_uSkinShadowMap, 5);
            m_skinnedShader.SetInt(m_uSkinEnvMap, 6);
            m_skinnedShader.SetInt(m_uSkinShadowMapFar, 7);
            m_skinnedShader.SetVec4(m_uSkinShadowCascadeParams, shadowCascadeParamsU);
            m_skinnedShader.SetVec4(m_uSkinEnvSkyColor, envSkyU);
            m_skinnedShader.SetVec4(m_uSkinEnvHorizonColor, envHorizU);
            m_skinnedShader.SetVec4(m_uSkinEnvGroundColor, envGroundU);
            m_skinnedShader.SetVec4(m_uSkinFogParams, fogParamsU);
            m_skinnedShader.SetVec4(m_uSkinFogRange, fogRangeU);
            m_skinnedShader.SetVec4(m_uSkinTonemapParams, tonemapParamsU);
            m_skinnedShader.SetMat4(m_uSkinInvViewRot, identityMat4);
            m_skinnedShader.SetFloat(m_uSkinUseShadows, useShadows ? 1.0f : 0.0f);
            m_skinnedShader.SetFloat(m_uSkinUseInstancing, 0.0f);
            uploadLights(m_skinnedShader, m_uSkinVLightCount, m_uSkinVLightPosRange, m_uSkinVLightColorInner, m_uSkinVLightDirOuter,
                         m_uSkinPLightCount, m_uSkinPLightPosRange, m_uSkinPLightColorInner, m_uSkinPLightDirOuter);
        };

        // Partition m_skinnedQueue into:
        //  (A) Static opaque/cutout glTF/FBX submeshes without per-entity light probes -> GPU-instanced batches!
        //  (B) Truly skinned, probe-lit, or alpha-blended submeshes -> individual sorted draws.
        m_staticModelBatchScratch.clear();
        m_skinnedSortScratch.clear();
        m_skinnedSortScratch.reserve(m_skinnedQueue.size());
        for (uint32_t qi = 0; qi < static_cast<uint32_t>(m_skinnedQueue.size()); ++qi) {
            const SkinnedDrawCommand& sc = m_skinnedQueue[qi];
            if (!sc.modelAsset) continue;
            const bool hasBones = sc.modelAsset->HasSkinning() && sc.boneMatrices != nullptr && sc.boneCount > 0;
            const bool isBlend = (sc.materialOverride && sc.materialOverride->asset.alphaMode == AlphaMode::Blend);
            const bool useLm = (sc.lightmap != nullptr && sc.lightmap->GetId() != 0 && sc.lightmapScaleOffset.x > 0.0f);
            const bool useProbe = (!useLm && sc.lightProbe.valid);

            const auto& subs = sc.modelAsset->GetSubMeshes();
            if (!hasBones && !isBlend && !useProbe) {
                const float maxAxisScale = std::max({
                    glm::length(glm::vec3(sc.model[0])),
                    glm::length(glm::vec3(sc.model[1])),
                    glm::length(glm::vec3(sc.model[2]))
                });
                const glm::vec3 d = glm::vec3(sc.model[3]) - camPos;
                const float distSq = glm::dot(d, d);
                const GpuMaterial* ovMat = sc.materialOverride;
                const bool isFoliage = (ovMat && ovMat->asset.shadingModel == ShadingModel::Foliage);
                const bool isCutout = isFoliage || (ovMat && ovMat->asset.alphaMode == AlphaMode::Cutout);
                const bool isMobileDiff = (ovMat && ovMat->asset.shadingModel == ShadingModel::MobileDiffuse);
                const bool isLodFade = (std::abs(sc.tint.a) > 1.5f);
                auto queueStaticSub = [&](const GpuSubMesh& sub) {
                    ++m_stats.submittedWorld;
                    const glm::vec3 localCenter = (sub.aabbMin + sub.aabbMax) * 0.5f;
                    const float localRadius = glm::length(sub.aabbMax - sub.aabbMin) * 0.5f;
                    if (localRadius > 0.0f) {
                        const glm::vec3 worldCenter = glm::vec3(sc.model * glm::vec4(localCenter, 1.0f));
                        const float worldRadius = localRadius * std::max(maxAxisScale, 0.001f) * 1.05f;
                        if (!m_frustum.IntersectsSphere(worldCenter, worldRadius)) {
                            ++m_stats.culledWorld;
                            return;
                        }
                    }
                    StaticModelBatchItem item{};
                    item.mesh = &sub.mesh;
                    item.ovMat = ovMat;
                    item.albedoTex = (ovMat && ovMat->hasAlbedo) ? &ovMat->albedoTex : &sc.modelAsset->GetSubMeshTexture(sub);
                    item.lightmapTex = useLm ? sc.lightmap : nullptr;
                    item.useLightmap = useLm;
                    item.doubleSided = sub.doubleSided || isCutout || isFoliage;
                    item.isCutout = isCutout;
                    item.mobileDiffuse = isMobileDiff;
                    item.isFoliage = isFoliage;
                    item.needsAlphaPass = isCutout || isLodFade;
                    item.distSq = distSq;
                    item.inst.model = sc.model;
                    const glm::vec4 baseCol = ovMat ? ovMat->asset.baseColor : sub.baseColor;
                    item.inst.tint = {baseCol.r * sc.tint.r, baseCol.g * sc.tint.g, baseCol.b * sc.tint.b,
                                      isLodFade ? sc.tint.a : (baseCol.a * sc.tint.a)};
                    item.inst.lightmapST = useLm ? sc.lightmapScaleOffset : glm::vec4{1.0f, 1.0f, 0.0f, 0.0f};
                    m_staticModelBatchScratch.push_back(item);
                };
                if (sc.subMeshIndex >= 0 && sc.subMeshIndex < static_cast<int>(subs.size())) {
                    queueStaticSub(subs[sc.subMeshIndex]);
                } else {
                    for (const GpuSubMesh& sub : subs) {
                        queueStaticSub(sub);
                    }
                }
                continue;
            }

            const glm::vec3 d = glm::vec3(sc.model[3]) - camPos;
            const float distSq = glm::dot(d, d);
            const uint32_t distQuant = static_cast<uint32_t>(std::min(distSq * 4.0f, 16777215.0f));
            const uint32_t orderDist = isBlend ? (16777215u - distQuant) : distQuant;
            const uint64_t matTag = (reinterpret_cast<uintptr_t>(sc.materialOverride) >> 4) & 0xFFFFFu;
            const uint64_t key = (static_cast<uint64_t>(isBlend ? 1u : 0u) << 63) |
                                 (static_cast<uint64_t>(orderDist) << 24) | matTag;
            m_skinnedSortScratch.emplace_back(key, qi);
        }

        // Flush static glTF/FBX GPU-instanced batches!
        // Shader buckets:
        //   0 = MobileDiffuse Opaque (zero discard -> hardware Early-Z!)
        //   1 = MobileDiffuse Cutout / LOD-fading (no normal/spec/IBL)
        //   2 = Full PBR-Lite (Normal + Spec + IBL)
        //   3 = Foliage / Tree Leaves (Double-sided cutout, wind sway, wrapped diffuse + SSS)
        if (!m_staticModelBatchScratch.empty() && m_modelInstanceVbo != 0) {
            auto getBucket = [](const StaticModelBatchItem& it) -> int {
                if (it.isFoliage) return 3;
                if (!it.mobileDiffuse) return 2;
                return it.needsAlphaPass ? 1 : 0;
            };
            std::sort(m_staticModelBatchScratch.begin(), m_staticModelBatchScratch.end(),
                      [&](const StaticModelBatchItem& a, const StaticModelBatchItem& b) {
                          const int ba = getBucket(a);
                          const int bb = getBucket(b);
                          if (ba != bb) return ba < bb;
                          if (a.mesh != b.mesh) return a.mesh < b.mesh;
                          if (a.ovMat != b.ovMat) return a.ovMat < b.ovMat;
                          if (a.albedoTex != b.albedoTex) return a.albedoTex < b.albedoTex;
                          if (a.lightmapTex != b.lightmapTex) return a.lightmapTex < b.lightmapTex;
                          if (a.doubleSided != b.doubleSided) return a.doubleSided < b.doubleSided;
                          return a.distSq < b.distSq;
                      });

            // Upload ALL static model instances for the entire frame in ONE streaming orphan call!
            // Eliminates hundreds of per-batch glBufferSubData(0, ...) pipeline stalls on ARM Mali GPUs.
            const size_t total = m_staticModelBatchScratch.size();
            m_modelInstanceScratch.clear();
            m_modelInstanceScratch.reserve(total);
            for (const StaticModelBatchItem& item : m_staticModelBatchScratch) {
                m_modelInstanceScratch.push_back(item.inst);
            }
            glBindBuffer(GL_ARRAY_BUFFER, m_modelInstanceVbo);
            glBufferData(GL_ARRAY_BUFFER,
                         static_cast<GLsizeiptr>(m_modelInstanceScratch.size() * sizeof(ModelInstanceData)),
                         m_modelInstanceScratch.data(),
                         GL_STREAM_DRAW);

            int activeBucket = -1;
            uint32_t lastAlbedoId = 0xFFFFFFFFu;
            uint32_t lastNormalId = 0xFFFFFFFFu;
            uint32_t lastLightmapId = 0xFFFFFFFFu;

            size_t idx = 0;
            while (idx < total) {
                const StaticModelBatchItem& head = m_staticModelBatchScratch[idx];
                const int bucket = getBucket(head);
                if (bucket != activeBucket) {
                    activeBucket = bucket;
                    if (bucket == 0) {
                        setupMobileDiffuseFrame(m_mobileDiffuseShader, m_uMobDiff);
                    } else if (bucket == 1) {
                        setupMobileDiffuseFrame(m_mobileDiffuseAlphaShader, m_uMobDiffAlpha);
                    } else if (bucket == 3) {
                        m_foliageShader.Bind();
                        m_foliageShader.SetMat4(m_uFoliage.viewProj, worldViewProj);
                        m_foliageShader.SetMat4(m_uFoliage.lightSpaceMat, lightSpaceMat);
                        m_foliageShader.SetMat4(m_uFoliage.lightSpaceMatFar, lightSpaceMatFar);
                        m_foliageShader.SetVec3(m_uFoliage.cameraPos, camera.GetPosition());
                        m_foliageShader.SetVec3(m_uFoliage.lightDir, m_lightDir);
                        m_foliageShader.SetVec3(m_uFoliage.lightColor, m_lightColor);
                        m_foliageShader.SetInt(m_uFoliage.albedo, 0);
                        m_foliageShader.SetInt(m_uFoliage.lightmap, 1);
                        m_foliageShader.SetInt(m_uFoliage.shadowMap, 5);
                        m_foliageShader.SetInt(m_uFoliage.shadowMapFar, 7);
                        m_foliageShader.SetVec4(m_uFoliage.shadowCascadeParams, shadowCascadeParamsU);
                        m_foliageShader.SetFloat(m_uFoliage.useShadows, useShadows ? 1.0f : 0.0f);
                        m_foliageShader.SetVec4(m_uFoliage.envSkyColor, envSkyU);
                        m_foliageShader.SetVec4(m_uFoliage.envHorizonColor, envHorizU);
                        m_foliageShader.SetVec4(m_uFoliage.envGroundColor, envGroundU);
                        m_foliageShader.SetVec4(m_uFoliage.fogParams, fogParamsU);
                        m_foliageShader.SetVec4(m_uFoliage.fogRange, fogRangeU);
                        m_foliageShader.SetVec3(m_uFoliage.fogColor, m_env.fogColor);
                        m_foliageShader.SetVec4(m_uFoliage.tonemapParams, tonemapParamsU);
                        m_foliageShader.SetFloat(m_uFoliage.time, m_elapsedTime);
                        m_foliageShader.SetInt(m_uFoliage.vLightCount, vLightCount);
                        if (vLightCount > 0) {
                            if (m_uFoliage.vLightPosRange >= 0)   glUniform4fv(m_uFoliage.vLightPosRange, vLightCount, glm::value_ptr(vPosRange[0]));
                            if (m_uFoliage.vLightColorInner >= 0) glUniform4fv(m_uFoliage.vLightColorInner, vLightCount, glm::value_ptr(vColorInner[0]));
                            if (m_uFoliage.vLightDirOuter >= 0)   glUniform4fv(m_uFoliage.vLightDirOuter, vLightCount, glm::value_ptr(vDirOuter[0]));
                        }
                    } else {
                        ensureSkinnedFrameUploaded();
                        m_skinnedShader.SetFloat(m_uSkinUseInstancing, 1.0f);
                        m_skinnedShader.SetFloat(m_uSkinUseBones, 0.0f);
                        m_skinnedShader.SetFloat(m_uSkinUseProbe, 0.0f);
                        m_skinnedShader.SetFloat(m_uSkinProbeSkyVis, 1.0f);
                    }
                }

                const size_t batchStart = idx;
                while (idx < total) {
                    const StaticModelBatchItem& cur = m_staticModelBatchScratch[idx];
                    if (getBucket(cur) != bucket || cur.mesh != head.mesh || cur.ovMat != head.ovMat ||
                        cur.albedoTex != head.albedoTex || cur.lightmapTex != head.lightmapTex ||
                        cur.doubleSided != head.doubleSided) {
                        break;
                    }
                    ++idx;
                }
                const size_t batchCount = idx - batchStart;

                if (head.useLightmap && head.lightmapTex && head.lightmapTex->GetId() != lastLightmapId) {
                    head.lightmapTex->Bind(1);
                    lastLightmapId = head.lightmapTex->GetId();
                }
                if (head.albedoTex && head.albedoTex->GetId() != lastAlbedoId) {
                    head.albedoTex->Bind(0);
                    lastAlbedoId = head.albedoTex->GetId();
                }

                if (bucket == 0 || bucket == 1) {
                    Shader& sh = (bucket == 0) ? m_mobileDiffuseShader : m_mobileDiffuseAlphaShader;
                    const MobileDiffuseUniforms& u = (bucket == 0) ? m_uMobDiff : m_uMobDiffAlpha;
                    sh.SetFloat(u.useLightmap, head.useLightmap ? 1.0f : 0.0f);
                    const auto& ma = head.ovMat->asset;
                    sh.SetVec4(u.uvTiling, {ma.uvTiling.x, ma.uvTiling.y, 0.0f, 0.0f});
                    sh.SetVec3(u.emissiveColor, ma.emissiveColor);
                    if (bucket == 1) {
                        const float cutoff = (ma.alphaMode == AlphaMode::Cutout) ? ma.alphaCutoff : 0.0f;
                        sh.SetFloat(u.alphaCutoff, cutoff);
                    }
                } else if (bucket == 3) {
                    m_foliageShader.SetFloat(m_uFoliage.useLightmap, head.useLightmap ? 1.0f : 0.0f);
                    const auto& ma = head.ovMat->asset;
                    m_foliageShader.SetFloat(m_uFoliage.unlit, ma.foliageUnlit ? 1.0f : 0.0f);
                    m_foliageShader.SetVec4(m_uFoliage.uvGradient, {
                        ma.foliageUvGradient ? 1.0f : 0.0f,
                        std::clamp(ma.foliageUvDarkness, 0.0f, 1.0f),
                        ma.foliageUvGradientInvert ? 1.0f : 0.0f,
                        0.0f
                    });
                    m_foliageShader.SetVec4(m_uFoliage.uvTiling, {ma.uvTiling.x, ma.uvTiling.y, 0.0f, 0.0f});
                    m_foliageShader.SetVec3(m_uFoliage.emissiveColor, ma.emissiveColor);
                    m_foliageShader.SetFloat(m_uFoliage.alphaCutoff, std::max(ma.alphaCutoff, 0.01f));
                } else {
                    m_skinnedShader.SetFloat(m_uSkinUseLightmap, head.useLightmap ? 1.0f : 0.0f);
                    if (head.ovMat) {
                        const auto& ma = head.ovMat->asset;
                        if (head.ovMat->hasNormal && head.ovMat->normalTex.GetId() != lastNormalId) {
                            head.ovMat->normalTex.Bind(2);
                            lastNormalId = head.ovMat->normalTex.GetId();
                        }
                        if (head.ovMat->hasOrm) head.ovMat->ormTex.Bind(3);
                        if (head.ovMat->hasEmissive) head.ovMat->emissiveTex.Bind(4);
                        const float cutoff = (ma.alphaMode == AlphaMode::Cutout) ? ma.alphaCutoff : 0.0f;
                        m_skinnedShader.SetVec4(m_uSkinPbrParams, {ma.metallic, ma.roughness, cutoff, head.ovMat->hasNormal ? 1.0f : 0.0f});
                        m_skinnedShader.SetVec4(m_uSkinPbrFlags, {head.ovMat->hasOrm ? 1.0f : 0.0f, head.ovMat->hasEmissive ? 1.0f : 0.0f, ma.uvTiling.x, ma.uvTiling.y});
                        m_skinnedShader.SetVec3(m_uSkinEmissiveColor, ma.emissiveColor);
                    } else {
                        m_skinnedShader.SetVec4(m_uSkinPbrParams, {0.05f, 0.68f, 0.0f, 0.0f});
                        m_skinnedShader.SetVec4(m_uSkinPbrFlags, {0.0f, 0.0f, 1.0f, 1.0f});
                        m_skinnedShader.SetVec3(m_uSkinEmissiveColor, {0.0f, 0.0f, 0.0f});
                    }
                }

                if (head.doubleSided) glDisable(GL_CULL_FACE);
                head.mesh->DrawInstanced(m_modelInstanceVbo,
                                         static_cast<uint32_t>(batchCount),
                                         static_cast<uint32_t>(sizeof(ModelInstanceData)),
                                         batchStart * sizeof(ModelInstanceData));
                if (head.doubleSided) glEnable(GL_CULL_FACE);
                ++m_stats.worldDrawCalls;
            }
            if (activeBucket == 2) {
                m_skinnedShader.SetFloat(m_uSkinUseInstancing, 0.0f);
            }
        }

        if (!m_skinnedSortScratch.empty()) {
            ensureSkinnedFrameUploaded();
            m_skinnedShader.SetFloat(m_uSkinUseInstancing, 0.0f);
        }

        std::sort(m_skinnedSortScratch.begin(), m_skinnedSortScratch.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        uint32_t lastAlbedoId = 0xFFFFFFFFu;
        uint32_t lastNormalId = 0xFFFFFFFFu;
        uint32_t lastLightmapId = 0xFFFFFFFFu;
        for (const auto& [sortKey, qi] : m_skinnedSortScratch) {
            (void)sortKey;
            const SkinnedDrawCommand& scmd = m_skinnedQueue[qi];
            if (!scmd.modelAsset) continue;
            m_skinnedShader.SetMat4(m_uSkinModel, scmd.model);
            const bool useLm = (scmd.lightmap != nullptr && scmd.lightmap->GetId() != 0 && scmd.lightmapScaleOffset.x > 0.0f);
            m_skinnedShader.SetFloat(m_uSkinUseLightmap, useLm ? 1.0f : 0.0f);
            m_skinnedShader.SetVec4(m_uSkinLightmapST, useLm ? scmd.lightmapScaleOffset : glm::vec4{1.0f, 1.0f, 0.0f, 0.0f});
            if (useLm && scmd.lightmap->GetId() != lastLightmapId) {
                scmd.lightmap->Bind(1);
                lastLightmapId = scmd.lightmap->GetId();
            }
            if (!useLm && scmd.lightProbe.valid) {
                m_skinnedShader.SetFloat(m_uSkinUseProbe, 1.0f);
                m_skinnedShader.SetFloat(m_uSkinProbeSkyVis, scmd.lightProbe.skyVisibility);
                if (m_uSkinProbeFaces >= 0) {
                    glUniform3fv(m_uSkinProbeFaces, 6, glm::value_ptr(scmd.lightProbe.faces[0]));
                }
            } else {
                m_skinnedShader.SetFloat(m_uSkinUseProbe, 0.0f);
                m_skinnedShader.SetFloat(m_uSkinProbeSkyVis, 1.0f);
            }

            const bool hasBones = scmd.modelAsset->HasSkinning() && scmd.boneMatrices != nullptr && scmd.boneCount > 0;
            if (hasBones) {
                UploadBoneMatrices(scmd.boneMatrices, scmd.boneCount);
            }

            const GpuMaterial* ovMat = scmd.materialOverride;
            const auto& subs = scmd.modelAsset->GetSubMeshes();
            const float maxAxisScale = std::max({
                glm::length(glm::vec3(scmd.model[0])),
                glm::length(glm::vec3(scmd.model[1])),
                glm::length(glm::vec3(scmd.model[2]))
            });
            auto drawSub = [&](const GpuSubMesh& sub) {
                ++m_stats.submittedWorld;
                const glm::vec3 localCenter = (sub.aabbMin + sub.aabbMax) * 0.5f;
                const float localRadius = glm::length(sub.aabbMax - sub.aabbMin) * 0.5f;
                if (localRadius > 0.0f) {
                    const glm::vec3 worldCenter = glm::vec3(scmd.model * glm::vec4(localCenter, 1.0f));
                    const float worldRadius = localRadius * std::max(maxAxisScale, 0.001f) * (sub.isSkinned ? 1.5f : 1.05f);
                    if (!m_frustum.IntersectsSphere(worldCenter, worldRadius)) {
                        ++m_stats.culledWorld;
                        return;
                    }
                }
                m_skinnedShader.SetFloat(m_uSkinUseBones, (hasBones && sub.isSkinned) ? 1.0f : 0.0f);

                if (ovMat) {
                    const auto& ma = ovMat->asset;
                    const Texture& albTex = ovMat->hasAlbedo ? ovMat->albedoTex : scmd.modelAsset->GetSubMeshTexture(sub);
                    if (albTex.GetId() != lastAlbedoId) {
                        albTex.Bind(0);
                        lastAlbedoId = albTex.GetId();
                    }
                    if (ovMat->hasNormal && ovMat->normalTex.GetId() != lastNormalId) {
                        ovMat->normalTex.Bind(2);
                        lastNormalId = ovMat->normalTex.GetId();
                    }
                    if (ovMat->hasOrm) ovMat->ormTex.Bind(3);
                    if (ovMat->hasEmissive) ovMat->emissiveTex.Bind(4);

                    const float cutoff = (ma.alphaMode == AlphaMode::Cutout) ? ma.alphaCutoff : 0.0f;
                    m_skinnedShader.SetVec4(m_uSkinPbrParams, {ma.metallic, ma.roughness, cutoff, ovMat->hasNormal ? 1.0f : 0.0f});
                    m_skinnedShader.SetVec4(m_uSkinPbrFlags, {ovMat->hasOrm ? 1.0f : 0.0f, ovMat->hasEmissive ? 1.0f : 0.0f, ma.uvTiling.x, ma.uvTiling.y});
                    m_skinnedShader.SetVec3(m_uSkinEmissiveColor, ma.emissiveColor);
                    const glm::vec4 tintOut = {ma.baseColor.r * scmd.tint.r, ma.baseColor.g * scmd.tint.g,
                                               ma.baseColor.b * scmd.tint.b,
                                               (std::abs(scmd.tint.a) > 1.5f) ? scmd.tint.a : (ma.baseColor.a * scmd.tint.a)};
                    m_skinnedShader.SetVec4(m_uSkinTint, tintOut);
                } else {
                    const Texture& subTex = scmd.modelAsset->GetSubMeshTexture(sub);
                    if (subTex.GetId() != lastAlbedoId) {
                        subTex.Bind(0);
                        lastAlbedoId = subTex.GetId();
                    }
                    m_skinnedShader.SetVec4(m_uSkinPbrParams, {0.05f, 0.68f, 0.0f, 0.0f});
                    m_skinnedShader.SetVec4(m_uSkinPbrFlags, {0.0f, 0.0f, 1.0f, 1.0f});
                    m_skinnedShader.SetVec3(m_uSkinEmissiveColor, {0.0f, 0.0f, 0.0f});
                    const glm::vec4 tintOut = {sub.baseColor.r * scmd.tint.r, sub.baseColor.g * scmd.tint.g,
                                               sub.baseColor.b * scmd.tint.b,
                                               (std::abs(scmd.tint.a) > 1.5f) ? scmd.tint.a : (sub.baseColor.a * scmd.tint.a)};
                    m_skinnedShader.SetVec4(m_uSkinTint, tintOut);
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

    // Pass 1c: Skybox (rendered at far plane with GL_LEQUAL after opaque world so occluded sky pixels are skipped)
    RenderSkybox(camera);

    auto flushVfxQueue = [&](const std::vector<VfxDrawCommand>& q, const glm::mat4& vp,
                             const glm::vec3& camR, const glm::vec3& camU) {
        if (q.empty() || !m_vfxShader.IsValid() || m_hudVao == 0) return;
        m_vfxShader.Bind();
        m_vfxShader.SetMat4(m_uVfxViewProj, vp);
        m_vfxShader.SetInt(m_uVfxTex, 0);
        glEnable(GL_BLEND);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glBindVertexArray(m_hudVao);

        uint32_t lastTexId = 0xFFFFFFFFu;
        int lastAddMode = -1;
        for (const VfxDrawCommand& vc : q) {
            if (!vc.texture || vc.texture->GetId() == 0) continue;
            const int addMode = vc.additive ? 1 : 0;
            if (addMode != lastAddMode) {
                if (vc.additive) glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                m_vfxShader.SetFloat(m_uVfxAdditive, vc.additive ? 1.0f : 0.0f);
                lastAddMode = addMode;
            }
            if (vc.texture->GetId() != lastTexId) {
                vc.texture->Bind(0);
                lastTexId = vc.texture->GetId();
            }
            glm::vec3 rAxis = vc.right;
            glm::vec3 uAxis = vc.up;
            if (vc.billboard) {
                const float cs = std::cos(vc.rollRad);
                const float sn = std::sin(vc.rollRad);
                rAxis = camR * cs + camU * sn;
                uAxis = -camR * sn + camU * cs;
            }
            m_vfxShader.SetVec3(m_uVfxPos, vc.position);
            m_vfxShader.SetVec3(m_uVfxRight, rAxis * vc.size.x);
            m_vfxShader.SetVec3(m_uVfxUp, uAxis * vc.size.y);
            m_vfxShader.SetVec4(m_uVfxUvRect, vc.uvRect);
            m_vfxShader.SetVec4(m_uVfxTint, vc.tint);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }

        glBindVertexArray(0);
        glEnable(GL_CULL_FACE);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    };

    // Pass 1d: World VFX (textured bullet holes, sparks, smoke, fire, blood splash flipbooks)
    flushVfxQueue(m_vfxWorldQueue, worldViewProj, camera.GetRight(), camera.GetUp());

    // Pass 2: Clear depth buffer only, render viewmodel (procedural & custom FBX/glTF skinned) with dedicated Viewmodel FOV
    if (!m_viewmodelQueue.empty() || !m_viewmodelSkinnedQueue.empty() || !m_vfxViewmodelQueue.empty()) {
        glClear(GL_DEPTH_BUFFER_BIT);

        const glm::mat4 vmProj = glm::perspective(
            glm::radians(viewmodelFovDegrees),
            camera.GetAspect(),
            0.01f,
            15.0f);

        // Transform the main directional light and realtime scene point/spot lights into camera/view space
        // so weapons & hands receive accurate realtime lighting matching the world!
        const glm::mat4 viewMat = camera.GetViewMatrix();
        const glm::mat3 viewRot = glm::mat3(viewMat);
        const glm::mat4 invViewRot(glm::transpose(viewRot));
        const glm::vec4 noFogU{0.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 vmLightDir = viewRot * m_lightDir;
        const float vmDirLen = glm::length(vmLightDir);
        vmLightDir = (vmDirLen > 1e-5f) ? (vmLightDir / vmDirLen) : glm::normalize(glm::vec3{-0.35f, -0.75f, -0.55f});

        SceneLight vmVLights[kMaxVertexLights];
        SceneLight vmPLights[kMaxPixelLights];
        const int vmVCount = std::min(static_cast<int>(m_vertexLights.size()), kMaxVertexLights);
        const int vmPCount = std::min(static_cast<int>(m_pixelLights.size()), kMaxPixelLights);
        auto transformLightsToView = [&](const std::vector<SceneLight>& src, SceneLight* dst, int count) {
            for (int i = 0; i < count; ++i) {
                dst[i] = src[static_cast<size_t>(i)];
                dst[i].position = glm::vec3(viewMat * glm::vec4(dst[i].position, 1.0f));
                glm::vec3 d = viewRot * dst[i].direction;
                const float dl = glm::length(d);
                dst[i].direction = (dl > 1e-5f) ? (d / dl) : glm::vec3{0.0f, -1.0f, 0.0f};
            }
        };
        transformLightsToView(m_vertexLights, vmVLights, vmVCount);
        transformLightsToView(m_pixelLights, vmPLights, vmPCount);

        auto uploadVmLights = [&](const Shader& shader,
                                  int32_t uVCount, int32_t uVPos, int32_t uVCol, int32_t uVDir,
                                  int32_t uPCount, int32_t uPPos, int32_t uPCol, int32_t uPDir) {
            const int vc = vmVCount;
            const int pc = vmPCount;
            shader.SetInt(uVCount, vc);
            shader.SetInt(uPCount, pc);
            if (vc > 0 && uVPos >= 0 && uVCol >= 0 && uVDir >= 0) {
                glm::vec4 posRange[kMaxVertexLights];
                glm::vec4 colInner[kMaxVertexLights];
                glm::vec4 dirOuter[kMaxVertexLights];
                for (int i = 0; i < vc; ++i) {
                    const auto& l = vmVLights[i];
                    posRange[i] = {l.position.x, l.position.y, l.position.z, std::max(l.range, 0.5f)};
                    colInner[i] = {l.color.r * l.intensity, l.color.g * l.intensity, l.color.b * l.intensity, l.cosInner};
                    dirOuter[i] = {l.direction.x, l.direction.y, l.direction.z, l.cosOuter};
                }
                glUniform4fv(uVPos, vc, glm::value_ptr(posRange[0]));
                glUniform4fv(uVCol, vc, glm::value_ptr(colInner[0]));
                glUniform4fv(uVDir, vc, glm::value_ptr(dirOuter[0]));
            }
            if (pc > 0 && uPPos >= 0 && uPCol >= 0 && uPDir >= 0) {
                glm::vec4 posRange[kMaxPixelLights];
                glm::vec4 colInner[kMaxPixelLights];
                glm::vec4 dirOuter[kMaxPixelLights];
                for (int i = 0; i < pc; ++i) {
                    const auto& l = vmPLights[i];
                    posRange[i] = {l.position.x, l.position.y, l.position.z, std::max(l.range, 0.5f)};
                    colInner[i] = {l.color.r * l.intensity, l.color.g * l.intensity, l.color.b * l.intensity, l.cosInner};
                    dirOuter[i] = {l.direction.x, l.direction.y, l.direction.z, l.cosOuter};
                }
                glUniform4fv(uPPos, pc, glm::value_ptr(posRange[0]));
                glUniform4fv(uPCol, pc, glm::value_ptr(colInner[0]));
                glUniform4fv(uPDir, pc, glm::value_ptr(dirOuter[0]));
            }
        };

        if (!m_viewmodelQueue.empty()) {
            m_litShader.Bind();
            m_litShader.SetMat4(m_uViewProj, vmProj);
            m_litShader.SetVec3(m_uCameraPos, glm::vec3{0.0f, 0.0f, 0.0f});
            m_litShader.SetVec3(m_uLightDir, vmLightDir);
            m_litShader.SetVec3(m_uLightColor, m_lightColor);
            m_litShader.SetFloat(m_uUseShadows, 0.0f);
            m_litShader.SetInt(m_uEnvMap, 6);
            m_litShader.SetVec4(m_uEnvSkyColor, envSkyU);
            m_litShader.SetVec4(m_uEnvHorizonColor, envHorizU);
            m_litShader.SetVec4(m_uEnvGroundColor, envGroundU);
            m_litShader.SetVec4(m_uFogParams, noFogU);
            m_litShader.SetVec4(m_uTonemapParams, tonemapParamsU);
            m_litShader.SetMat4(m_uInvViewRot, invViewRot);
            if (m_viewmodelProbe.valid) {
                m_litShader.SetFloat(m_uUseProbe, 1.0f);
                m_litShader.SetFloat(m_uProbeSkyVis, m_viewmodelProbe.skyVisibility);
                if (m_uProbeFaces >= 0) glUniform3fv(m_uProbeFaces, 6, glm::value_ptr(m_viewmodelProbe.faces[0]));
            } else {
                m_litShader.SetFloat(m_uUseProbe, 0.0f);
                m_litShader.SetFloat(m_uProbeSkyVis, 1.0f);
            }
            uploadVmLights(m_litShader, m_uVLightCount, m_uVLightPosRange, m_uVLightColorInner, m_uVLightDirOuter,
                           m_uPLightCount, m_uPLightPosRange, m_uPLightColorInner, m_uPLightDirOuter);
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
            m_skinnedShader.SetInt(m_uSkinLightmap, 1);
            m_skinnedShader.SetFloat(m_uSkinUseLightmap, 0.0f);
            m_skinnedShader.SetVec4(m_uSkinLightmapST, glm::vec4{1.0f, 1.0f, 0.0f, 0.0f});
            m_skinnedShader.SetInt(m_uSkinNormalMap, 2);
            m_skinnedShader.SetInt(m_uSkinOrmMap, 3);
            m_skinnedShader.SetInt(m_uSkinEmissiveMap, 4);
            m_skinnedShader.SetInt(m_uSkinShadowMap, 5);
            m_skinnedShader.SetInt(m_uSkinEnvMap, 6);
            m_skinnedShader.SetVec4(m_uSkinEnvSkyColor, envSkyU);
            m_skinnedShader.SetVec4(m_uSkinEnvHorizonColor, envHorizU);
            m_skinnedShader.SetVec4(m_uSkinEnvGroundColor, envGroundU);
            m_skinnedShader.SetVec4(m_uSkinFogParams, noFogU);
            m_skinnedShader.SetVec4(m_uSkinTonemapParams, tonemapParamsU);
            m_skinnedShader.SetMat4(m_uSkinInvViewRot, invViewRot);
            if (m_viewmodelProbe.valid) {
                m_skinnedShader.SetFloat(m_uSkinUseProbe, 1.0f);
                m_skinnedShader.SetFloat(m_uSkinProbeSkyVis, m_viewmodelProbe.skyVisibility);
                if (m_uSkinProbeFaces >= 0) glUniform3fv(m_uSkinProbeFaces, 6, glm::value_ptr(m_viewmodelProbe.faces[0]));
            } else {
                m_skinnedShader.SetFloat(m_uSkinUseProbe, 0.0f);
                m_skinnedShader.SetFloat(m_uSkinProbeSkyVis, 1.0f);
            }
            m_skinnedShader.SetFloat(m_uSkinUseShadows, 0.0f);
            m_skinnedShader.SetFloat(m_uSkinUseInstancing, 0.0f);
            uploadVmLights(m_skinnedShader, m_uSkinVLightCount, m_uSkinVLightPosRange, m_uSkinVLightColorInner, m_uSkinVLightDirOuter,
                           m_uSkinPLightCount, m_uSkinPLightPosRange, m_uSkinPLightColorInner, m_uSkinPLightDirOuter);

            for (const SkinnedDrawCommand& scmd : m_viewmodelSkinnedQueue) {
                if (!scmd.modelAsset) continue;
                m_skinnedShader.SetMat4(m_uSkinModel, scmd.model);

                const bool hasBones = scmd.modelAsset->HasSkinning() && scmd.boneMatrices != nullptr && scmd.boneCount > 0;
                if (hasBones) {
                    UploadBoneMatrices(scmd.boneMatrices, scmd.boneCount);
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

        // Pass 2b: Viewmodel VFX (crossed additive muzzle flash + muzzle sparks on barrel tip)
        flushVfxQueue(m_vfxViewmodelQueue, vmProj, glm::vec3{1.0f, 0.0f, 0.0f}, glm::vec3{0.0f, 1.0f, 0.0f});
    }

    if (usingScaleFbo) {
#if defined(FPS_USE_GLES3)
        // Discard offscreen depth/stencil in Mali TBDR tile memory before blitting color (saves ~10MB/frame DDR write)
        const GLenum discDepth = GL_DEPTH_STENCIL_ATTACHMENT;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &discDepth);
#endif
        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_scaleFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glBlitFramebuffer(0, 0, m_scaleFboW, m_scaleFboH,
                          0, 0, m_viewportWidth, m_viewportHeight,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
#if defined(FPS_USE_GLES3)
        const GLenum discColor = GL_COLOR_ATTACHMENT0;
        glInvalidateFramebuffer(GL_READ_FRAMEBUFFER, 1, &discColor);
#endif
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glViewport(0, 0, m_viewportWidth, m_viewportHeight);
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
