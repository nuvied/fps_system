#include "Renderer/Model.h"
#include "Assets/ModelLoader.h"
#include "Core/Log.h"
#include "Renderer/Material.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <unordered_map>

namespace fps::renderer {

namespace {

std::string NormalizeKey(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    return out;
}

bool IsImageExt(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
}

// Builds a list of all image files inside a directory (once per Model::LoadFromFile)
void CollectImageFiles(const std::filesystem::path& dir, std::vector<std::filesystem::path>& outFiles) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (dir.empty() || !fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
    for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec) && IsImageExt(entry.path())) {
            outFiles.push_back(entry.path());
        }
    }
}

bool IsNonAlbedoTextureStem(const std::string& lowerStem) {
    return lowerStem.find("normal") != std::string::npos ||
           lowerStem.find("metallic") != std::string::npos ||
           lowerStem.find("roughness") != std::string::npos ||
           lowerStem.find("smoothness") != std::string::npos ||
           lowerStem.find("emissive") != std::string::npos ||
           lowerStem.find("height") != std::string::npos ||
           lowerStem.find("_orm") != std::string::npos ||
           lowerStem.find("_ao") != std::string::npos;
}

std::string MatchTextureByMaterialName(const std::string& materialName,
                                       const std::vector<std::filesystem::path>& candidateFiles) {
    if (materialName.empty() || candidateFiles.empty()) return "";
    const std::string matKey = NormalizeKey(materialName);
    if (matKey.size() < 3) return "";

    // 1. Exact or substring match on normalized stem (preferring albedo/diffuse maps over normal/metallic maps)
    std::string bestPath;
    size_t bestScore = 0;
    for (const auto& f : candidateFiles) {
        std::string lowerStem = f.stem().string();
        std::transform(lowerStem.begin(), lowerStem.end(), lowerStem.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (IsNonAlbedoTextureStem(lowerStem)) {
            continue;
        }
        const std::string stemKey = NormalizeKey(lowerStem);
        if (stemKey == matKey) {
            return f.generic_string();
        }
        if (stemKey.find(matKey) != std::string::npos || matKey.find(stemKey) != std::string::npos) {
            size_t score = std::min(stemKey.size(), matKey.size()) + 100;
            if (lowerStem.find("albedo") != std::string::npos || lowerStem.find("diffuse") != std::string::npos ||
                lowerStem.find("basecolor") != std::string::npos) {
                score += 50;
            }
            if (score > bestScore) {
                bestScore = score;
                bestPath = f.generic_string();
            }
        }
    }
    if (!bestPath.empty()) return bestPath;

    // 2. Prefix/keyword match (e.g. "DoorWindowsPage" -> "DoorsAndWindows_page.jpg", "window_page" -> "Windows_page1.jpg")
    for (const auto& f : candidateFiles) {
        std::string lowerStem = f.stem().string();
        std::transform(lowerStem.begin(), lowerStem.end(), lowerStem.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (IsNonAlbedoTextureStem(lowerStem)) {
            continue;
        }
        const std::string stemKey = NormalizeKey(lowerStem);
        const size_t prefixLen = std::min<size_t>({matKey.size(), stemKey.size(), 6});
        if (prefixLen >= 5 && stemKey.compare(0, prefixLen, matKey, 0, prefixLen) == 0) {
            return f.generic_string();
        }
    }
    return "";
}

std::string SanitizeFilename(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ' || c == '.' || c == ':') {
            out.push_back('_');
        }
    }
    if (out.empty()) out = "material";
    return out;
}

std::string ResolveSubMeshTexture(const std::string& modelPath,
                                  const std::string& diffuseTexturePath,
                                  const std::string& diffuseTextureUri,
                                  const std::string& materialName,
                                  const std::string& textureSearchPath,
                                  const std::vector<std::filesystem::path>& dirImages) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto existsFile = [&](const fs::path& p) -> bool {
        return !p.empty() && fs::exists(p, ec) && fs::is_regular_file(p, ec);
    };

    // 0. If user specified a SINGLE image file directly, apply it!
    if (!textureSearchPath.empty() && existsFile(textureSearchPath) && IsImageExt(textureSearchPath)) {
        return fs::path(textureSearchPath).generic_string();
    }

    const bool hasUri = !diffuseTextureUri.empty() || !diffuseTexturePath.empty();
    if (hasUri) {
        const fs::path uriPath = !diffuseTextureUri.empty() ? fs::path(diffuseTextureUri) : fs::path(diffuseTexturePath).filename();
        const fs::path fileName = uriPath.filename();

        // 1. Explicit user-specified texture directory (highest priority!)
        if (!textureSearchPath.empty()) {
            const fs::path searchDir(textureSearchPath);
            if (existsFile(searchDir / uriPath)) return (searchDir / uriPath).generic_string();
            if (existsFile(searchDir / fileName)) return (searchDir / fileName).generic_string();
            // Also check recursively collected files by exact filename
            const std::string fnameLow = NormalizeKey(fileName.string());
            for (const auto& f : dirImages) {
                if (NormalizeKey(f.filename().string()) == fnameLow) {
                    return f.generic_string();
                }
            }
        }

        // 2. Original glTF/FBX relative path
        if (!diffuseTexturePath.empty() && existsFile(diffuseTexturePath)) {
            return fs::path(diffuseTexturePath).generic_string();
        }

        // 3. Smart fallback: sibling Assets/Textures/ directory next to Assets/Models/
        const fs::path modelDir = fs::path(modelPath).parent_path();
        const fs::path siblingTextures = modelDir.parent_path() / "Textures";
        if (existsFile(siblingTextures / uriPath)) return (siblingTextures / uriPath).generic_string();
        if (existsFile(siblingTextures / fileName)) return (siblingTextures / fileName).generic_string();
        for (const auto& f : dirImages) {
            if (NormalizeKey(f.filename().string()) == NormalizeKey(fileName.string())) {
                return f.generic_string();
            }
        }
    }

    // 4. Fallback for glTFs exported without baseColorTexture links (match material name in texture folder!)
    if (!materialName.empty() && !dirImages.empty()) {
        return MatchTextureByMaterialName(materialName, dirImages);
    }

    return "";
}

} // namespace

bool Model::LoadFromFile(const std::string& path, const std::string& textureSearchPath) {
    Destroy();

    assets::ModelAsset cpuAsset;
    if (!assets::LoadModelFromFile(path, cpuAsset)) {
        return false;
    }

    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_fallbackWhite.CreateRGBA8(1, 1, whitePx, false);

    m_sourcePath = cpuAsset.sourcePath;
    m_textureSearchDir = textureSearchPath;
    m_skeleton = std::move(cpuAsset.skeleton);
    m_hasSkinning = cpuAsset.hasSkinning;
    m_nodes = std::move(cpuAsset.nodes);

    // Pre-scan texture directories once: explicit search dir, model's own folder, and sibling Assets/Textures/
    std::vector<std::filesystem::path> dirImages;
    const std::filesystem::path modelDir = std::filesystem::path(path).parent_path();
    if (!textureSearchPath.empty() && std::filesystem::is_directory(textureSearchPath)) {
        CollectImageFiles(textureSearchPath, dirImages);
    }
    CollectImageFiles(modelDir, dirImages);
    const std::filesystem::path siblingTextures = modelDir.parent_path() / "Textures";
    if (siblingTextures != std::filesystem::path(textureSearchPath)) {
        CollectImageFiles(siblingTextures, dirImages);
    }

    // Deduplicated GPU texture pool (prevents loading 300 duplicate 2K/4K textures for multi-mesh glTFs!)
    std::unordered_map<std::string, int> pathToTexIdx;
    auto getOrLoadPooledTexture = [&](const std::string& resolvedPath) -> int {
        auto it = pathToTexIdx.find(resolvedPath);
        if (it != pathToTexIdx.end()) return it->second;
        Texture tex;
        if (!assets::LoadTextureFromFile(resolvedPath, tex)) {
            pathToTexIdx[resolvedPath] = -1;
            return -1;
        }
        const int idx = static_cast<int>(m_textures.size());
        m_textures.push_back(std::move(tex));
        pathToTexIdx[resolvedPath] = idx;
        return idx;
    };

    // Build mapping from cpuAsset.subMeshes index -> m_subMeshes index (in case any failed)
    std::vector<int> subIndexRemap(cpuAsset.subMeshes.size(), -1);
    std::unordered_map<std::string, int> matKeyToSlot;
    m_subMeshes.reserve(cpuAsset.subMeshes.size());
    int loadedTexCount = 0;
    for (size_t i = 0; i < cpuAsset.subMeshes.size(); ++i) {
        const auto& sub = cpuAsset.subMeshes[i];
        GpuSubMesh gpuSub;
        gpuSub.name = sub.name;
        gpuSub.materialName = !sub.materialName.empty() ? sub.materialName : ("Material_" + std::to_string(i));
        gpuSub.doubleSided = sub.doubleSided;
        gpuSub.isSkinned = sub.isSkinned;
        gpuSub.sourceTextureUri = !sub.diffuseTextureUri.empty() ? sub.diffuseTextureUri : sub.diffuseTexturePath;
        if (!gpuSub.mesh.Create(sub.vertices, sub.indices)) {
            continue;
        }
        // Cache CPU-side AABB & triangle mesh for Jolt colliders and LOD distance queries
        glm::vec3 bMin{ std::numeric_limits<float>::max()};
        glm::vec3 bMax{-std::numeric_limits<float>::max()};
        gpuSub.collisionPositions.reserve(sub.vertices.size());
        for (const auto& v : sub.vertices) {
            gpuSub.collisionPositions.push_back(v.position);
            bMin = glm::min(bMin, v.position);
            bMax = glm::max(bMax, v.position);
        }
        gpuSub.aabbMin = sub.vertices.empty() ? glm::vec3{0.0f} : bMin;
        gpuSub.aabbMax = sub.vertices.empty() ? glm::vec3{0.0f} : bMax;
        gpuSub.collisionIndices = sub.indices;
        gpuSub.baseColor = sub.baseColor;
        if (!sub.embeddedTextureBytes.empty()) {
            Texture tex;
            if (assets::LoadTextureFromMemory(sub.embeddedTextureBytes.data(), sub.embeddedTextureBytes.size(), tex)) {
                gpuSub.textureIndex = static_cast<int>(m_textures.size());
                m_textures.push_back(std::move(tex));
                gpuSub.hasTexture = true;
                gpuSub.resolvedTexturePath = "<embedded>";
            }
        } else {
            const std::string resolved = ResolveSubMeshTexture(
                path, sub.diffuseTexturePath, sub.diffuseTextureUri, gpuSub.materialName, textureSearchPath, dirImages);
            if (!resolved.empty()) {
                const int texIdx = getOrLoadPooledTexture(resolved);
                if (texIdx >= 0) {
                    gpuSub.textureIndex = texIdx;
                    gpuSub.hasTexture = true;
                    gpuSub.resolvedTexturePath = resolved;
                }
            }
        }

        // Resolve auxiliary PBR maps (Normal, ORM, Emissive) for material listing & extraction
        const std::string resolvedNorm = (!sub.normalTextureUri.empty() || !sub.normalTexturePath.empty())
            ? ResolveSubMeshTexture(path, sub.normalTexturePath, sub.normalTextureUri, "", textureSearchPath, dirImages) : "";
        const std::string resolvedOrm = (!sub.ormTextureUri.empty() || !sub.ormTexturePath.empty())
            ? ResolveSubMeshTexture(path, sub.ormTexturePath, sub.ormTextureUri, "", textureSearchPath, dirImages) : "";
        const std::string resolvedEmis = (!sub.emissiveTextureUri.empty() || !sub.emissiveTexturePath.empty())
            ? ResolveSubMeshTexture(path, sub.emissiveTexturePath, sub.emissiveTextureUri, "", textureSearchPath, dirImages) : "";

        const int newSubIdx = static_cast<int>(m_subMeshes.size());

        // Deduplicate into Model::m_materials list
        const std::string matKey = gpuSub.materialName + "|" + gpuSub.resolvedTexturePath;
        auto mit = matKeyToSlot.find(matKey);
        int slotIdx = -1;
        if (mit == matKeyToSlot.end()) {
            slotIdx = static_cast<int>(m_materials.size());
            matKeyToSlot[matKey] = slotIdx;
            ModelMaterialSlot slot;
            slot.name = gpuSub.materialName;
            slot.baseColor = sub.baseColor;
            slot.emissiveColor = sub.emissiveColor;
            slot.metallic = sub.metallic;
            slot.roughness = sub.roughness;
            slot.doubleSided = sub.doubleSided;
            slot.sourceTextureUri = gpuSub.sourceTextureUri;
            slot.resolvedAlbedoPath = gpuSub.resolvedTexturePath;
            slot.resolvedNormalPath = resolvedNorm;
            slot.resolvedOrmPath = resolvedOrm;
            slot.resolvedEmissivePath = resolvedEmis;
            slot.albedoTextureIndex = gpuSub.textureIndex;
            if (!sub.embeddedTextureBytes.empty()) {
                slot.hasEmbeddedTexture = true;
                slot.embeddedBytes = sub.embeddedTextureBytes;
                slot.embeddedExt = sub.embeddedTextureExt;
            }
            slot.subMeshIndices.push_back(newSubIdx);
            m_materials.push_back(std::move(slot));
        } else {
            slotIdx = mit->second;
            m_materials[slotIdx].subMeshIndices.push_back(newSubIdx);
        }
        gpuSub.materialSlotIndex = slotIdx;

        if (gpuSub.hasTexture) ++loadedTexCount;
        subIndexRemap[i] = newSubIdx;
        m_subMeshes.push_back(std::move(gpuSub));
    }

    for (auto& node : m_nodes) {
        std::vector<int> remapped;
        remapped.reserve(node.subMeshIndices.size());
        for (int oldIdx : node.subMeshIndices) {
            if (oldIdx >= 0 && oldIdx < static_cast<int>(subIndexRemap.size()) && subIndexRemap[oldIdx] >= 0) {
                remapped.push_back(subIndexRemap[oldIdx]);
            }
        }
        node.subMeshIndices = std::move(remapped);
    }

    // Auto-detect Blender LOD groups (*_LOD0, *_LOD1, *_LOD2) and collider nodes (COL_*, *_COL, UCX_*, UBX_*)
    auto toLowerCopy = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    auto parseLodTag = [&](const std::string& name, std::string& outBase) -> int {
        const std::string low = toLowerCopy(name);
        const size_t pos = low.rfind("_lod");
        if (pos == std::string::npos || pos + 4 >= low.size()) return -1;
        const char digit = low[pos + 4];
        if (digit < '0' || digit > '3') return -1;
        outBase = low.substr(0, pos);
        return digit - '0';
    };

    std::unordered_map<std::string, int> lodGroupMaxTier;
    for (auto& node : m_nodes) {
        const std::string low = toLowerCopy(node.name);
        if (low.rfind("col_", 0) == 0 || low.rfind("ucx_", 0) == 0 || low.rfind("ubx_", 0) == 0 ||
            (low.size() >= 4 && low.compare(low.size() - 4, 4, "_col") == 0)) {
            node.isColliderNode = true;
        }
        std::string base;
        const int tier = parseLodTag(node.name, base);
        if (tier >= 0) {
            node.lodLevel = tier;
            auto it = lodGroupMaxTier.find(base);
            if (it == lodGroupMaxTier.end() || tier > it->second) {
                lodGroupMaxTier[base] = tier;
            }
        }
    }

    // Assign distance ranges & shared group pivot to LOD nodes (propagate to descendants if parent is an LOD root)
    int lodNodeCount = 0;
    for (size_t ni = 0; ni < m_nodes.size(); ++ni) {
        auto& node = m_nodes[ni];
        if (node.lodLevel >= 0) {
            std::string base;
            parseLodTag(node.name, base);
            const int maxTier = lodGroupMaxTier[base];
            if (node.lodLevel == 0) {
                node.lodMinDist = 0.0f;
                node.lodMaxDist = (maxTier > 0) ? 30.0f : 1000.0f;
            } else if (node.lodLevel == 1) {
                node.lodMinDist = 30.0f;
                node.lodMaxDist = (maxTier > 1) ? 75.0f : 1000.0f;
            } else {
                node.lodMinDist = 75.0f;
                node.lodMaxDist = 1000.0f;
            }
            // Use parent node as shared LOD group pivot if present (e.g. Building_01 -> Building_01_LOD0/LOD1)
            node.lodGroupNodeIndex = (node.parentIndex >= 0) ? node.parentIndex : static_cast<int>(ni);
            ++lodNodeCount;
        } else if (node.parentIndex >= 0 && node.parentIndex < static_cast<int>(ni)) {
            const auto& parent = m_nodes[node.parentIndex];
            if (parent.lodLevel >= 0) {
                node.lodLevel = parent.lodLevel;
                node.lodGroupNodeIndex = parent.lodGroupNodeIndex;
                node.lodMinDist = parent.lodMinDist;
                node.lodMaxDist = parent.lodMaxDist;
            }
            if (parent.isColliderNode) {
                node.isColliderNode = true;
            }
        }
    }

    FPS_LOG_INFO("Model '%s': %zu submeshes (%d textured, %zu unique GPU textures, %d LOD nodes), searchPath='%s'",
                 path.c_str(), m_subMeshes.size(), loadedTexCount, m_textures.size(), lodNodeCount, textureSearchPath.c_str());
    return !m_subMeshes.empty();
}

bool Model::ExtractAllMaterials(const std::string& outMaterialsDir,
                                const std::string& projectRoot,
                                std::vector<std::string>& outMaterialPaths) const {
    namespace fs = std::filesystem;
    outMaterialPaths.clear();
    if (m_materials.empty() || outMaterialsDir.empty()) {
        return false;
    }

    std::error_code ec;
    const fs::path outDir(outMaterialsDir);
    fs::create_directories(outDir, ec);

    const fs::path rootPath(projectRoot);
    auto toProjectRel = [&](const std::string& p) -> std::string {
        if (p.empty() || p == "<embedded>") return "";
        if (!rootPath.empty()) {
            std::error_code relEc;
            const fs::path rel = fs::relative(fs::path(p), rootPath, relEc);
            if (!relEc && !rel.empty() && rel.generic_string().rfind("..", 0) != 0) {
                return rel.generic_string();
            }
        }
        return fs::path(p).generic_string();
    };

    outMaterialPaths.resize(m_materials.size());
    int savedCount = 0;

    for (size_t i = 0; i < m_materials.size(); ++i) {
        const ModelMaterialSlot& slot = m_materials[i];
        const std::string safeName = SanitizeFilename(slot.name);

        MaterialAsset mat;
        mat.id = safeName;
        mat.name = slot.name;
        mat.baseColor = slot.baseColor;
        mat.emissiveColor = slot.emissiveColor;
        mat.metallic = slot.metallic;
        mat.roughness = slot.roughness;

        if (slot.hasEmbeddedTexture && !slot.embeddedBytes.empty()) {
            const fs::path texOut = outDir / (safeName + "_albedo" + slot.embeddedExt);
            std::ofstream tos(texOut, std::ios::binary);
            if (tos.is_open()) {
                tos.write(reinterpret_cast<const char*>(slot.embeddedBytes.data()),
                          static_cast<std::streamsize>(slot.embeddedBytes.size()));
                tos.close();
                mat.albedoPath = toProjectRel(texOut.generic_string());
            }
        } else {
            mat.albedoPath = toProjectRel(slot.resolvedAlbedoPath);
        }

        mat.normalPath = toProjectRel(slot.resolvedNormalPath);
        mat.ormPath = toProjectRel(slot.resolvedOrmPath);
        mat.emissivePath = toProjectRel(slot.resolvedEmissivePath);

        const fs::path matOutPath = outDir / (safeName + ".mat.json");
        if (SaveMaterialJson(matOutPath.generic_string(), mat)) {
            outMaterialPaths[i] = toProjectRel(matOutPath.generic_string());
            ++savedCount;
        }
    }

    FPS_LOG_INFO("Extracted %d / %zu materials from '%s' into '%s'",
                 savedCount, m_materials.size(), m_sourcePath.c_str(), outMaterialsDir.c_str());
    return savedCount > 0;
}

void Model::Destroy() {
    m_subMeshes.clear();
    m_materials.clear();
    m_textures.clear();
    m_nodes.clear();
    m_skeleton = {};
    m_fallbackWhite.Destroy();
    m_hasSkinning = false;
    m_sourcePath.clear();
    m_textureSearchDir.clear();
}

} // namespace fps::renderer
