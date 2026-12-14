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
