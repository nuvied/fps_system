#include "Renderer/MaterialManager.h"

#include <SDL3/SDL_filesystem.h>
#include <algorithm>
#include <filesystem>

namespace fps::renderer {

void MaterialManager::Clear() {
    m_materials.clear();
}

void MaterialManager::SetAssetsRoot(const std::string& assetsRoot) {
    if (m_assetsRoot != assetsRoot) {
        m_assetsRoot = assetsRoot;
        Clear();
    }
}

std::string MaterialManager::ResolveMaterialPath(const std::string& path) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(path, ec)) return path;
    std::string rel = path;
    std::replace(rel.begin(), rel.end(), '\\', '/');
    const size_t assetsPos = rel.find("/Assets/");
    if (assetsPos != std::string::npos) {
        rel = rel.substr(assetsPos + 1);
        if (fs::exists(rel, ec)) return rel;
    }
    if (!m_assetsRoot.empty()) {
        const fs::path assetsDir(m_assetsRoot);
        const fs::path projRoot = assetsDir.parent_path();
        if (fs::exists(projRoot / rel, ec)) return (projRoot / rel).generic_string();
        if (fs::exists(assetsDir / rel, ec)) return (assetsDir / rel).generic_string();
        if (rel.rfind("Assets/", 0) == 0) {
            if (fs::exists(assetsDir / rel.substr(7), ec)) return (assetsDir / rel.substr(7)).generic_string();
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

const GpuMaterial* MaterialManager::GetOrLoad(const std::string& path) {
    return GetOrLoadMutable(path);
}

GpuMaterial* MaterialManager::GetOrLoadMutable(const std::string& path) {
    if (path.empty()) return nullptr;

    auto it = m_materials.find(path);
    if (it != m_materials.end()) {
        return it->second.get();
    }

    auto mat = std::make_unique<GpuMaterial>();
    if (!LoadMaterialJson(ResolveMaterialPath(path), mat->asset)) {
        m_materials[path] = nullptr;
        return nullptr;
    }

    mat->ReloadTextures(m_assetsRoot);
    GpuMaterial* ptr = mat.get();
    m_materials[path] = std::move(mat);
    return ptr;
}

GpuMaterial* MaterialManager::RegisterFromAsset(const std::string& keyPath, const MaterialAsset& asset) {
    if (keyPath.empty()) return nullptr;
    auto mat = std::make_unique<GpuMaterial>();
    mat->asset = asset;
    mat->ReloadTextures(m_assetsRoot);
    GpuMaterial* ptr = mat.get();
    m_materials[keyPath] = std::move(mat);
    return ptr;
}

std::vector<std::pair<std::string, MaterialAsset>> MaterialManager::CollectLoadedAssets() const {
    std::vector<std::pair<std::string, MaterialAsset>> out;
    out.reserve(m_materials.size());
    for (const auto& [path, ptr] : m_materials) {
        if (ptr) {
            out.emplace_back(path, ptr->asset);
        }
    }
    return out;
}

} // namespace fps::renderer
