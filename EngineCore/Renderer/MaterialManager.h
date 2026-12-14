#pragma once

#include "Renderer/Material.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace fps::renderer {

class MaterialManager {
public:
    void Clear();
    void SetAssetsRoot(const std::string& assetsRoot);
    [[nodiscard]] const std::string& GetAssetsRoot() const { return m_assetsRoot; }

    const GpuMaterial* GetOrLoad(const std::string& path);
    GpuMaterial* GetOrLoadMutable(const std::string& path);

    // Registers an in-memory MaterialAsset (e.g., loaded from packed .fpsbin)
    GpuMaterial* RegisterFromAsset(const std::string& keyPath, const MaterialAsset& asset);

    // Collects all currently loaded MaterialAssets for binary packing
    [[nodiscard]] std::vector<std::pair<std::string, MaterialAsset>> CollectLoadedAssets() const;

private:
    std::string ResolveMaterialPath(const std::string& path) const;

    std::string m_assetsRoot;
    std::unordered_map<std::string, std::unique_ptr<GpuMaterial>> m_materials;
};

} // namespace fps::renderer
