#include "Scene/BlenderSceneImporter.h"
#include "Core/Log.h"
#include "Renderer/Model.h"
#include "Scene/ModelManager.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace fps::scene {

namespace {

std::string ToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool StartsWith(const std::string& s, const char* prefix) {
    return s.rfind(prefix, 0) == 0;
}

bool EndsWith(const std::string& s, const char* suffix) {
    const size_t slen = std::strlen(suffix);
    return s.size() >= slen && s.compare(s.size() - slen, slen, suffix) == 0;
}

void DecomposeMatrixToEulerTRS(const glm::mat4& m, glm::vec3& outPos, glm::vec3& outRotDeg, glm::vec3& outScale) {
    outPos = glm::vec3(m[3]);
    glm::vec3 c0(m[0]), c1(m[1]), c2(m[2]);
    outScale.x = std::max(glm::length(c0), 1e-4f);
    outScale.y = std::max(glm::length(c1), 1e-4f);
    outScale.z = std::max(glm::length(c2), 1e-4f);

    glm::mat3 rotMat(c0 / outScale.x, c1 / outScale.y, c2 / outScale.z);
    if (glm::determinant(rotMat) < 0.0f) {
        outScale.x = -outScale.x;
        rotMat[0] = -rotMat[0];
    }
    const glm::quat q = glm::normalize(glm::quat_cast(rotMat));
    outRotDeg = glm::degrees(glm::eulerAngles(q));
}

int ParseLodTier(const std::string& name, std::string& outBase) {
    const std::string low = ToLower(name);
    const size_t pos = low.rfind("_lod");
    if (pos == std::string::npos || pos + 4 >= low.size()) return -1;
    const char d = low[pos + 4];
    if (d < '0' || d > '3') return -1;
    outBase = low.substr(0, pos);
    return d - '0';
}

} // namespace

BlenderImportReport ImportBlenderScene(LevelData& level,
                                       ModelManager& models,
                                       const std::string& modelRelPath,
                                       const std::string& textureSearchDir,
                                       const std::string& assetsRoot,
                                       const BlenderImportOptions& options) {
    BlenderImportReport report{};
    if (modelRelPath.empty()) {
        return report;
    }

    // Force fresh reload from disk so edits exported from Blender are immediately picked up
    models.Invalidate(modelRelPath, textureSearchDir);
    const renderer::Model* mdl = models.GetOrLoad(modelRelPath, textureSearchDir);
    if (!mdl) {
        FPS_LOG_ERROR("BlenderImport failed: could not load '%s'", modelRelPath.c_str());
        return report;
    }

    namespace fs = std::filesystem;
    const std::string modelStem = fs::path(modelRelPath).stem().string();
    const std::string rootName = modelStem + "_BlenderImport";

    // Extract materials if requested
    std::vector<std::string> extractedMatPaths;
    if (options.extractMaterials && !assetsRoot.empty()) {
        const std::string outDir = assetsRoot + "/Materials/" + modelStem;
        const std::string projRoot = fs::path(assetsRoot).parent_path().generic_string();
        if (mdl->ExtractAllMaterials(outDir, projRoot, extractedMatPaths)) {
            for (const auto& mp : extractedMatPaths) {
                if (!mp.empty()) ++report.extractedMaterials;
            }
        }
    }

    // Non-destructive Re-Import: find existing root Empty & recursively remove all its old descendants
    uint32_t rootId = 0;
    if (options.replaceExistingImport) {
        for (const auto& e : level.entities) {
            if (e.type == EntityType::Empty && e.name == rootName) {
                rootId = e.id;
                break;
            }
        }
        if (rootId != 0) {
            auto isDescendantOf = [&](uint32_t entId) -> bool {
                uint32_t cur = entId;
                for (int guard = 0; cur != 0 && guard < 32; ++guard) {
                    const LevelEntity* p = level.FindEntityById(cur);
                    if (!p) return false;
                    if (p->parentId == rootId) return true;
                    cur = p->parentId;
                }
                return false;
            };
            std::vector<uint32_t> toRemove;
            for (const auto& e : level.entities) {
                if (e.id != rootId && isDescendantOf(e.id)) {
                    toRemove.push_back(e.id);
                }
            }
            level.entities.erase(
                std::remove_if(level.entities.begin(), level.entities.end(),
                               [&](const LevelEntity& e) {
                                   return std::find(toRemove.begin(), toRemove.end(), e.id) != toRemove.end();
                               }),
                level.entities.end());
        }
    }

    if (rootId == 0) {
        LevelEntity root;
        root.id = level.AllocateEntityId();
        root.name = rootName;
        root.type = EntityType::Empty;
        root.enabled = true;
        root.position = {0.0f, 0.0f, 0.0f};
        root.scale = {1.0f, 1.0f, 1.0f};
        rootId = root.id;
        level.entities.push_back(std::move(root));
    }
    report.rootEntityId = rootId;

    const auto& nodes = mdl->GetNodes();
    const auto& subs = mdl->GetSubMeshes();

    // Check if the Blender scene contains explicit COL_/UCX_/UBX_ (prefix or suffix, with optional numeric suffix) collider nodes
    auto matchColliderTag = [](const std::string& rawName, bool& outIsBox) -> bool {
        const std::string low = ToLower(rawName);
        if (low.empty()) return false;
        std::vector<std::string> tokens;
        size_t pos = 0;
        while (pos < low.size()) {
            while (pos < low.size() && (low[pos] == '_' || low[pos] == '-' || low[pos] == '.' || low[pos] == ' ')) {
                ++pos;
            }
            const size_t start = pos;
            while (pos < low.size() && low[pos] != '_' && low[pos] != '-' && low[pos] != '.' && low[pos] != ' ') {
                ++pos;
            }
            if (pos > start) {
                tokens.push_back(low.substr(start, pos - start));
            }
        }
        if (tokens.empty()) return false;
        auto isAllDigits = [](const std::string& t) {
            for (char c : t) {
                if (!std::isdigit(static_cast<unsigned char>(c))) return false;
            }
            return !t.empty();
        };
        size_t lastIdx = tokens.size();
        while (lastIdx > 1 && isAllDigits(tokens[lastIdx - 1])) {
            --lastIdx;
        }
        const std::string& firstTok = tokens[0];
        const std::string& lastTok = tokens[lastIdx - 1];
        if (firstTok == "ubx" || lastTok == "ubx") {
            outIsBox = true;
            return true;
        }
        if (firstTok == "col" || lastTok == "col" || firstTok == "ucx" || lastTok == "ucx") {
            outIsBox = false;
            return true;
        }
        return false;
    };
    bool hasExplicitColliders = false;
    std::unordered_map<std::string, int> lodMaxTier;
    std::vector<uint8_t> isLodGroupRoot(nodes.size(), 0);
    std::vector<uint8_t> isLodTierContainer(nodes.size(), 0);

    for (size_t ni = 0; ni < nodes.size(); ++ni) {
        const auto& nd = nodes[ni];
        bool dummyBox = false;
        if (nd.isColliderNode || matchColliderTag(nd.name, dummyBox)) {
            hasExplicitColliders = true;
        } else {
            for (int subIdx : nd.subMeshIndices) {
                if (subIdx >= 0 && subIdx < static_cast<int>(subs.size()) &&
                    matchColliderTag(subs[subIdx].name, dummyBox)) {
                    hasExplicitColliders = true;
                    break;
                }
            }
        }
        std::string base;
        const int tier = ParseLodTier(nd.name, base);
        if (tier >= 0) {
            auto it = lodMaxTier.find(base);
            if (it == lodMaxTier.end() || tier > it->second) {
                lodMaxTier[base] = tier;
            }
            if (!nd.children.empty()) {
                isLodTierContainer[ni] = 1;
            }
            if (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(nodes.size())) {
                isLodGroupRoot[nd.parentIndex] = 1;
            }
        }
    }

    uint32_t nextId = level.AllocateEntityId();
    std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
    std::vector<uint32_t> nodeToEntityId(nodes.size(), 0);
    std::unordered_map<uint32_t, glm::mat4> entWorldMap;
    entWorldMap[rootId] = glm::mat4(1.0f);

    auto findNearestParentEntity = [&](int nodeParentIdx) -> uint32_t {
        int cur = nodeParentIdx;
        int guard = 0;
        while (cur >= 0 && cur < static_cast<int>(nodes.size()) && guard < 32) {
            if (nodeToEntityId[cur] != 0) return nodeToEntityId[cur];
            cur = nodes[cur].parentIndex;
            ++guard;
        }
        return rootId;
    };

    for (size_t ni = 0; ni < nodes.size(); ++ni) {
        const auto& nd = nodes[ni];
        const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
            ? nodeWorld[nd.parentIndex] : glm::mat4(1.0f);
        nodeWorld[ni] = pMat * nd.localMatrix;

        const uint32_t parentEntId = findNearestParentEntity(nd.parentIndex);
        const glm::mat4 parentEntWorld = entWorldMap.count(parentEntId) ? entWorldMap[parentEntId] : glm::mat4(1.0f);
        const glm::mat4 localToParentEnt = glm::inverse(parentEntWorld) * nodeWorld[ni];

        const std::string low = ToLower(nd.name);
        glm::vec3 pos{0.0f}, rotDeg{0.0f}, scl{1.0f};
        LevelEntity::DecomposeMatrixYXZ(localToParentEnt, pos, rotDeg, scl);

        // Compute LOD distance window (inheriting from nearest *_LOD0/1/2 ancestor if this child has a plain name)
        int lodTier = nd.lodLevel;
        float lodMin = nd.lodMinDist;
        float lodMax = nd.lodMaxDist;
        std::string lodBase;
        int parsed = ParseLodTier(nd.name, lodBase);
        if (parsed >= 0) {
            lodTier = parsed;
        } else if (lodTier < 0 || lodBase.empty()) {
            int anc = nd.parentIndex;
            for (int guard = 0; anc >= 0 && anc < static_cast<int>(nodes.size()) && guard < 32; ++guard) {
                std::string ancBase;
                const int ancTier = ParseLodTier(nodes[anc].name, ancBase);
                if (ancTier >= 0) {
                    if (lodTier < 0) lodTier = ancTier;
                    if (lodBase.empty()) {
                        lodBase = ancBase;
                        parsed = ancTier;
                    }
                    break;
                }
                anc = nodes[anc].parentIndex;
            }
        }
        if (lodTier >= 0) {
            const int maxT = (!lodBase.empty() && lodMaxTier.count(lodBase)) ? lodMaxTier[lodBase] : 1;
            if (lodTier == 0) {
                lodMin = 0.0f;
                lodMax = (maxT > 0) ? options.lod0MaxDist : 1000.0f;
            } else if (lodTier == 1) {
                lodMin = options.lod0MaxDist;
                lodMax = (maxT > 1) ? options.lod1MaxDist : 1000.0f;
            } else {
                lodMin = options.lod1MaxDist;
                lodMax = 1000.0f;
            }
        }

        // Preserve Blender LOD Group Root (e.g. "Building_01") and LOD Tier Containers ("Building_01_LOD0") as Empties
        if ((isLodGroupRoot[ni] || isLodTierContainer[ni]) && nd.subMeshIndices.empty()) {
            LevelEntity grp;
            grp.id = nextId++;
            grp.parentId = parentEntId;
            grp.name = nd.name;
            grp.type = EntityType::Empty;
            grp.enabled = true;
            grp.position = pos;
            grp.rotationDeg = rotDeg;
            grp.scale = scl;
            if (isLodTierContainer[ni]) {
                grp.lodLevel = lodTier;
                grp.lodMinDist = lodMin;
                grp.lodMaxDist = lodMax;
            }
            nodeToEntityId[ni] = grp.id;
            entWorldMap[grp.id] = parentEntWorld * grp.ComputeModelMatrix();
            level.entities.push_back(std::move(grp));
            continue;
        }

        // 1. Gameplay Marker Nodes (Blender Empties OR Cubes named SPAWN_*, COVER_*, PICKUP_*, TRG_*)
        if (StartsWith(low, "spawn_player") || StartsWith(low, "player_spawn")) {
            LevelEntity e;
            e.id = nextId++;
            e.parentId = parentEntId;
            e.name = nd.name;
            e.type = EntityType::PlayerSpawn;
            e.position = pos;
            e.rotationDeg = rotDeg;
            e.scale = {0.8f, 1.8f, 0.8f};
            e.tint = {0.2f, 0.9f, 0.4f, 1.0f};
            level.entities.push_back(std::move(e));
            ++report.spawns;
            continue;
        }
        if (StartsWith(low, "spawn_enemy") || StartsWith(low, "enemy_spawn")) {
            LevelEntity e;
            e.id = nextId++;
            e.parentId = parentEntId;
            e.name = nd.name;
            e.type = EntityType::EnemySpawn;
            e.position = pos;
            e.rotationDeg = rotDeg;
            e.scale = {0.8f, 1.8f, 0.8f};
            e.tint = {0.9f, 0.25f, 0.25f, 1.0f};
            level.entities.push_back(std::move(e));
            ++report.spawns;
            continue;
        }
        if (StartsWith(low, "cover_") || EndsWith(low, "_cover")) {
            LevelEntity e;
            e.id = nextId++;
            e.parentId = parentEntId;
            e.name = nd.name;
            e.type = EntityType::CoverNode;
            e.position = pos;
            e.rotationDeg = rotDeg;
            e.scale = {0.6f, 1.0f, 0.6f};
            e.tint = {0.2f, 0.7f, 0.95f, 1.0f};
            level.entities.push_back(std::move(e));
            ++report.coverNodes;
            continue;
        }
        if (StartsWith(low, "pickup_ammo") || StartsWith(low, "ammo_")) {
            LevelEntity e;
            e.id = nextId++;
            e.parentId = parentEntId;
            e.name = nd.name;
            e.type = EntityType::AmmoPickup;
            e.position = pos;
            e.rotationDeg = rotDeg;
            e.scale = {0.7f, 0.5f, 0.7f};
            e.tint = {0.95f, 0.85f, 0.2f, 1.0f};
            level.entities.push_back(std::move(e));
            ++report.pickups;
            continue;
        }
        if (StartsWith(low, "trg_") || EndsWith(low, "_trigger")) {
            LevelEntity e;
            e.id = nextId++;
            e.parentId = parentEntId;
            e.name = nd.name;
            e.type = EntityType::TriggerVolume;
            e.position = pos;
            e.rotationDeg = rotDeg;
            e.scale = glm::max(glm::abs(scl), glm::vec3{1.0f});
            e.tint = {0.75f, 0.35f, 0.95f, 0.45f};
            if (StartsWith(low, "trg_") && nd.name.size() > 4) {
                e.targetSceneName = nd.name.substr(4);
            }
            level.entities.push_back(std::move(e));
            ++report.triggers;
            continue;
        }

        if (nd.subMeshIndices.empty()) {
            continue;
        }

        // 2. Collider Nodes (COL_*/ *_COL / UCX_* / *_UCX -> MeshTriangles; UBX_* / *_UBX -> Box, incl. _01/.001)
        bool tagIsBox = false;
        const bool nodeTaggedCol = matchColliderTag(nd.name, tagIsBox);
        const bool nodeIsUbx = nd.isBoxColliderNode || (nodeTaggedCol && tagIsBox);
        const bool nodeIsCol = nodeIsUbx || nd.isColliderNode || nodeTaggedCol;

        for (int subIdx : nd.subMeshIndices) {
            if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
            const auto& sub = subs[subIdx];

            bool subTagBox = false;
            const bool subTaggedCol = matchColliderTag(sub.name, subTagBox);
            const bool isUbx = nodeIsUbx || (subTaggedCol && subTagBox);
            const bool isCol = nodeIsCol || subTaggedCol;

            LevelEntity child;
            child.id = nextId++;
            child.parentId = parentEntId;
            child.enabled = true;
            child.type = EntityType::StaticMesh;
            child.name = (nd.subMeshIndices.size() > 1) ? (nd.name + "_" + sub.materialName) : nd.name;
            child.modelPath = modelRelPath;
            child.modelTexturePath = textureSearchDir;
            child.modelSubMeshIndex = subIdx;

            if (!sub.isSkinned) {
                child.position = pos;
                child.rotationDeg = rotDeg;
                child.scale = scl;
            }

            if (isCol) {
                child.colliderOnly = true;
                child.colliderMode = isUbx ? ColliderMode::Box : ColliderMode::MeshTriangles;
                child.tint = {0.15f, 0.95f, 0.45f, 0.55f};
                ++report.colliders;
            } else {
                child.lodLevel = lodTier;
                child.lodMinDist = lodMin;
                child.lodMaxDist = lodMax;

                if (lodTier > 0) {
                    // LOD1 / LOD2 are purely visual (LOD0 or COL_ handles physics)
                    child.colliderMode = ColliderMode::None;
                } else if (options.autoCollideVisuals && !hasExplicitColliders) {
                    child.colliderMode = ColliderMode::MeshTriangles;
                } else {
                    child.colliderMode = ColliderMode::None;
                }

                if (sub.materialSlotIndex >= 0 &&
                    sub.materialSlotIndex < static_cast<int>(extractedMatPaths.size()) &&
                    !extractedMatPaths[sub.materialSlotIndex].empty()) {
                    child.materialPath = extractedMatPaths[sub.materialSlotIndex];
                }

                if (lodTier >= 0) ++report.lodMeshes;
                ++report.visualMeshes;
            }

            if (nodeToEntityId[ni] == 0) {
                nodeToEntityId[ni] = child.id;
                entWorldMap[child.id] = parentEntWorld * child.ComputeModelMatrix();
            }
            level.entities.push_back(std::move(child));
        }
    }

    report.success = true;
    FPS_LOG_INFO("Blender Import '%s': %d visuals (%d LODs), %d colliders, %d triggers, %d spawns, %d cover, %d pickups, %d materials",
                 modelRelPath.c_str(), report.visualMeshes, report.lodMeshes, report.colliders,
                 report.triggers, report.spawns, report.coverNodes, report.pickups, report.extractedMaterials);
    return report;
}

} // namespace fps::scene
