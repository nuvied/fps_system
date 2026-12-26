#pragma once

#include "Renderer/Texture.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <string>

namespace fps::renderer {

enum class AlphaMode : uint8_t {
    Opaque = 0,
    Cutout = 1,
    Blend  = 2
};

enum class ShadingModel : uint8_t {
    PbrLit = 0,        // Full PBR-Lite (Normal, ORM, GGX Specular, Cubemap IBL) - ideal for Viewmodels & Hero Props
    MobileDiffuse = 1, // Lightweight Diffuse + Lightmap only (No Normal/Spec/IBL, Early-Z friendly) - ideal for Static World
    Foliage = 2        // Tree Leaves / Vegetation (Cutout, Double-Sided, Wind Sway, Subsurface Translucency)
};

inline const char* GetShadingModelName(ShadingModel mode) {
    switch (mode) {
        case ShadingModel::PbrLit:        return "PBR-Lite (Normal + Spec + IBL)";
        case ShadingModel::MobileDiffuse: return "Mobile Diffuse (Lightmap Only)";
        case ShadingModel::Foliage:       return "Foliage / Tree Leaves (Cutout + Sway)";
    }
    return "PBR-Lite";
}

inline const char* GetAlphaModeName(AlphaMode mode) {
    switch (mode) {
        case AlphaMode::Opaque: return "Opaque";
        case AlphaMode::Cutout: return "Cutout";
        case AlphaMode::Blend:  return "Blend";
    }
    return "Opaque";
}

struct MaterialAsset {
    std::string id = "default_mat";
    std::string name = "Default Material";

    std::string albedoPath;
    std::string normalPath;
    std::string ormPath;      // R=AO, G=Roughness, B=Metallic
    std::string emissivePath;

    glm::vec4 baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    glm::vec3 emissiveColor{0.0f, 0.0f, 0.0f};
    float metallic = 0.0f;
    float roughness = 0.65f;
    glm::vec2 uvTiling{1.0f, 1.0f};
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    uint8_t surfaceType = 0; // Mirrors physics::SurfaceType (0=Generic, 1=Concrete, 2=Metal, 3=Wood, 4=Flesh)
    ShadingModel shadingModel = ShadingModel::PbrLit;
    bool foliageUnlit = false; // When shadingModel == Foliage, skip lighting & shadows (keep cutout + wind sway)
    bool foliageUvGradient = false;       // Darken bottom of leaf cards based on V coordinate
    float foliageUvDarkness = 0.45f;      // 0 = none, 1 = full darkening at bottom
    bool foliageUvGradientInvert = false; // Flip gradient direction if V=0 is bottom instead of top
};

struct GpuMaterial {
    MaterialAsset asset{};
    Texture albedoTex;
    Texture normalTex;
    Texture ormTex;
    Texture emissiveTex;

    bool hasAlbedo = false;
    bool hasNormal = false;
    bool hasOrm = false;
    bool hasEmissive = false;

    void ReloadTextures(const std::string& assetsRoot = "");
    void Destroy();
};

bool LoadMaterialJson(const std::string& path, MaterialAsset& outAsset);
bool SaveMaterialJson(const std::string& path, const MaterialAsset& asset);

} // namespace fps::renderer
