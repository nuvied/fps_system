#include "Renderer/Material.h"
#include "Assets/ModelLoader.h"
#include "Core/Log.h"

#include <SDL3/SDL_filesystem.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fps::renderer {

namespace {

std::string ResolveTexPath(const std::string& path, const std::string& assetsRoot) {
    if (path.empty()) return {};
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(path, ec)) return path;

    // Normalize slashes and strip dev-machine prefixes like "build/.../Assets/..." or "E:/.../Assets/..."
    std::string rel = path;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    const size_t assetsPos = rel.find("/Assets/");
    if (assetsPos != std::string::npos) {
        rel = rel.substr(assetsPos + 1);
        if (fs::exists(rel, ec)) return rel;
    }

    if (!assetsRoot.empty()) {
        const fs::path assetsDir(assetsRoot);
        const fs::path projRoot = assetsDir.parent_path();
        if (fs::exists(projRoot / rel, ec)) return (projRoot / rel).generic_string();
        if (fs::exists(assetsDir / rel, ec)) return (assetsDir / rel).generic_string();
        if (rel.rfind("Assets/", 0) == 0) {
            if (fs::exists(assetsDir / rel.substr(7), ec)) return (assetsDir / rel.substr(7)).generic_string();
        }
        // Fallback: look up by filename inside <assetsRoot>/Textures/ (handles external dev paths like E:/Work/Weapons3D/...)
        const fs::path fileName = fs::path(rel).filename();
        if (!fileName.empty()) {
            const fs::path inTextures = assetsDir / "Textures" / fileName;
            if (fs::exists(inTextures, ec)) return inTextures.generic_string();
        }
    }
    if (const char* base = SDL_GetBasePath()) {
        const fs::path p1 = fs::path(base) / rel;
        if (fs::exists(p1, ec)) return p1.string();
        const fs::path p2 = fs::path(base) / ".." / ".." / ".." / rel;
        if (fs::exists(p2, ec)) return p2.string();
    }
    const fs::path up3 = fs::path("..") / ".." / ".." / rel;
    if (fs::exists(up3, ec)) return up3.string();
    return path;
}

} // namespace

void GpuMaterial::ReloadTextures(const std::string& assetsRoot) {
    hasAlbedo = false;
    hasNormal = false;
    hasOrm = false;
    hasEmissive = false;

    if (!asset.albedoPath.empty()) {
        hasAlbedo = assets::LoadTextureFromFile(ResolveTexPath(asset.albedoPath, assetsRoot), albedoTex);
    }
    if (asset.shadingModel == ShadingModel::MobileDiffuse || asset.shadingModel == ShadingModel::Foliage) {
        normalTex.Destroy();
        ormTex.Destroy();
        emissiveTex.Destroy();
    } else {
        if (!asset.normalPath.empty()) {
            hasNormal = assets::LoadTextureFromFile(ResolveTexPath(asset.normalPath, assetsRoot), normalTex);
        }
        if (!asset.ormPath.empty()) {
            hasOrm = assets::LoadTextureFromFile(ResolveTexPath(asset.ormPath, assetsRoot), ormTex);
        }
        if (!asset.emissivePath.empty()) {
            hasEmissive = assets::LoadTextureFromFile(ResolveTexPath(asset.emissivePath, assetsRoot), emissiveTex);
        }
    }
}

void GpuMaterial::Destroy() {
    albedoTex.Destroy();
    normalTex.Destroy();
    ormTex.Destroy();
    emissiveTex.Destroy();
    hasAlbedo = hasNormal = hasOrm = hasEmissive = false;
}

bool LoadMaterialJson(const std::string& path, MaterialAsset& outAsset) {
    std::ifstream is(path);
    if (!is.is_open()) {
        FPS_LOG_ERROR("Failed to open material JSON: %s", path.c_str());
        return false;
    }

    nlohmann::json j;
    try {
        is >> j;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("Material JSON parse error in %s: %s", path.c_str(), e.what());
        return false;
    }

    MaterialAsset m{};
    m.id = j.value("id", "material");
    m.name = j.value("name", m.id);
    m.albedoPath = j.value("albedo_path", "");
    m.normalPath = j.value("normal_path", "");
    m.ormPath = j.value("orm_path", "");
    m.emissivePath = j.value("emissive_path", "");

    if (j.contains("base_color") && j["base_color"].size() == 4) {
        m.baseColor = {j["base_color"][0], j["base_color"][1], j["base_color"][2], j["base_color"][3]};
    }
    if (j.contains("emissive_color") && j["emissive_color"].size() == 3) {
        m.emissiveColor = {j["emissive_color"][0], j["emissive_color"][1], j["emissive_color"][2]};
    }
    m.metallic = j.value("metallic", m.metallic);
    m.roughness = j.value("roughness", m.roughness);
    if (j.contains("uv_tiling") && j["uv_tiling"].size() == 2) {
        m.uvTiling = {j["uv_tiling"][0], j["uv_tiling"][1]};
    }
    m.alphaMode = static_cast<AlphaMode>(j.value("alpha_mode", 0));
    m.alphaCutoff = j.value("alpha_cutoff", m.alphaCutoff);
    m.surfaceType = static_cast<uint8_t>(j.value("surface_type", 0));
    m.shadingModel = static_cast<ShadingModel>(j.value("shading_model", 0));
    m.foliageUnlit = j.value("foliage_unlit", false);
    m.foliageUvGradient = j.value("foliage_uv_gradient", false);
    m.foliageUvDarkness = j.value("foliage_uv_darkness", 0.45f);
    m.foliageUvGradientInvert = j.value("foliage_uv_gradient_invert", false);

    outAsset = std::move(m);
    FPS_LOG_INFO("Loaded material '%s' from %s", outAsset.name.c_str(), path.c_str());
    return true;
}

bool SaveMaterialJson(const std::string& path, const MaterialAsset& asset) {
    namespace fs = std::filesystem;
    try {
        const fs::path p(path);
        std::error_code ec;
        if (p.has_parent_path()) {
            fs::create_directories(p.parent_path(), ec);
            if (ec) {
                FPS_LOG_ERROR("Failed to create directory for material '%s': %s", path.c_str(), ec.message().c_str());
                return false;
            }
        }
    } catch (const std::exception& ex) {
        FPS_LOG_ERROR("Exception preparing path for material '%s': %s", path.c_str(), ex.what());
        return false;
    }

    nlohmann::json j = {
        {"id", asset.id},
        {"name", asset.name},
        {"albedo_path", asset.albedoPath},
        {"normal_path", asset.normalPath},
        {"orm_path", asset.ormPath},
        {"emissive_path", asset.emissivePath},
        {"base_color", {asset.baseColor.r, asset.baseColor.g, asset.baseColor.b, asset.baseColor.a}},
        {"emissive_color", {asset.emissiveColor.r, asset.emissiveColor.g, asset.emissiveColor.b}},
        {"metallic", asset.metallic},
        {"roughness", asset.roughness},
        {"uv_tiling", {asset.uvTiling.x, asset.uvTiling.y}},
        {"alpha_mode", static_cast<int>(asset.alphaMode)},
        {"alpha_cutoff", asset.alphaCutoff},
        {"surface_type", static_cast<int>(asset.surfaceType)},
        {"shading_model", static_cast<int>(asset.shadingModel)},
        {"foliage_unlit", asset.foliageUnlit},
        {"foliage_uv_gradient", asset.foliageUvGradient},
        {"foliage_uv_darkness", asset.foliageUvDarkness},
        {"foliage_uv_gradient_invert", asset.foliageUvGradientInvert}
    };

    std::ofstream os(path);
    if (!os.is_open()) {
        FPS_LOG_ERROR("Failed to save material JSON: %s", path.c_str());
        return false;
    }
    os << j.dump(2);
    FPS_LOG_INFO("Saved material '%s' to %s", asset.name.c_str(), path.c_str());
    return true;
}

} // namespace fps::renderer
