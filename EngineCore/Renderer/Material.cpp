#include "Renderer/Material.h"
#include "Assets/ModelLoader.h"
#include "Core/Log.h"

#include <SDL3/SDL_filesystem.h>
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>

namespace fps::renderer {

namespace {

std::string ResolveTexPath(const std::string& path, const std::string& assetsRoot) {
    if (path.empty()) return {};
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(path, ec)) return path;
    if (!assetsRoot.empty()) {
        const fs::path assetsDir(assetsRoot);
        const fs::path projRoot = assetsDir.parent_path();
        if (fs::exists(projRoot / path, ec)) return (projRoot / path).generic_string();
        if (fs::exists(assetsDir / path, ec)) return (assetsDir / path).generic_string();
        if (path.rfind("Assets/", 0) == 0 || path.rfind("Assets\\", 0) == 0) {
            if (fs::exists(assetsDir / path.substr(7), ec)) return (assetsDir / path.substr(7)).generic_string();
        }
    }
    if (const char* base = SDL_GetBasePath()) {
        const fs::path p1 = fs::path(base) / path;
        if (fs::exists(p1, ec)) return p1.string();
        const fs::path p2 = fs::path(base) / ".." / ".." / ".." / path;
        if (fs::exists(p2, ec)) return p2.string();
    }
    const fs::path up3 = fs::path("..") / ".." / ".." / path;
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

    outAsset = std::move(m);
    FPS_LOG_INFO("Loaded material '%s' from %s", outAsset.name.c_str(), path.c_str());
    return true;
}

bool SaveMaterialJson(const std::string& path, const MaterialAsset& asset) {
    namespace fs = std::filesystem;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path());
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
        {"alpha_cutoff", asset.alphaCutoff}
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
