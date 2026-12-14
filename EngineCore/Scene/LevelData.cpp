#include "Scene/LevelData.h"
#include "Core/Log.h"
#include "Renderer/LightmapBaker.h"
#include "Renderer/Texture.h"

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fps::scene {

namespace {

constexpr uint32_t kBinaryMagic = 0x42535046u; // "FPSB"
constexpr uint32_t kBinaryVersion = 14u;

template <typename T>
void WritePod(std::ofstream& os, const T& v) {
    os.write(reinterpret_cast<const char*>(&v), sizeof(T));
}

template <typename T>
bool ReadPod(std::ifstream& is, T& v) {
    return static_cast<bool>(is.read(reinterpret_cast<char*>(&v), sizeof(T)));
}

void WriteString(std::ofstream& os, const std::string& s) {
    const uint32_t len = static_cast<uint32_t>(s.size());
    WritePod(os, len);
    if (len > 0) {
        os.write(s.data(), len);
    }
}

bool ReadString(std::ifstream& is, std::string& s) {
    uint32_t len = 0;
    if (!ReadPod(is, len) || len > 65536u) {
        return false;
    }
    s.resize(len);
    if (len > 0 && !is.read(s.data(), len)) {
        return false;
    }
    return true;
}

void WriteTextureList(std::ofstream& os, const std::vector<renderer::PackedTextureAsset>& list) {
    const uint32_t count = static_cast<uint32_t>(list.size());
    WritePod(os, count);
    for (const auto& t : list) {
        WritePod(os, t.width);
        WritePod(os, t.height);
        WritePod(os, static_cast<uint8_t>(t.format));
        const uint32_t byteLen = static_cast<uint32_t>(t.data.size());
        WritePod(os, byteLen);
        if (byteLen > 0) {
            os.write(reinterpret_cast<const char*>(t.data.data()), byteLen);
        }
    }
}

bool ReadTextureList(std::ifstream& is, std::vector<renderer::PackedTextureAsset>& list) {
    uint32_t count = 0;
    if (!ReadPod(is, count) || count > 64u) {
        return false;
    }
    list.clear();
    list.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        renderer::PackedTextureAsset t;
        uint8_t fmtVal = 0;
        uint32_t byteLen = 0;
        if (!ReadPod(is, t.width) || !ReadPod(is, t.height) || !ReadPod(is, fmtVal) || !ReadPod(is, byteLen)) {
            return false;
        }
        if (byteLen > 32u * 1024u * 1024u) {
            return false;
        }
        t.format = static_cast<renderer::TextureCompressionFormat>(fmtVal);
        t.data.resize(byteLen);
        if (byteLen > 0 && !is.read(reinterpret_cast<char*>(t.data.data()), byteLen)) {
            return false;
        }
        list.push_back(std::move(t));
    }
    return true;
}

} // namespace

glm::mat4 LevelEntity::ComputeModelMatrix() const {
    glm::mat4 m(1.0f);
    m = glm::translate(m, position);
    m = glm::rotate(m, glm::radians(rotationDeg.y), glm::vec3{0.0f, 1.0f, 0.0f});
    m = glm::rotate(m, glm::radians(rotationDeg.x), glm::vec3{1.0f, 0.0f, 0.0f});
    m = glm::rotate(m, glm::radians(rotationDeg.z), glm::vec3{0.0f, 0.0f, 1.0f});
    m = glm::scale(m, scale);
    return m;
}

void LevelEntity::DecomposeMatrixYXZ(const glm::mat4& m, glm::vec3& outPos, glm::vec3& outRotDeg, glm::vec3& outScale) {
    outPos = glm::vec3(m[3]);

    glm::vec3 c0(m[0]);
    glm::vec3 c1(m[1]);
    glm::vec3 c2(m[2]);

    outScale.x = glm::length(c0);
    outScale.y = glm::length(c1);
    outScale.z = glm::length(c2);
    if (outScale.x < 1e-6f) outScale.x = 1.0f;
    if (outScale.y < 1e-6f) outScale.y = 1.0f;
    if (outScale.z < 1e-6f) outScale.z = 1.0f;

    glm::mat3 r(c0 / outScale.x, c1 / outScale.y, c2 / outScale.z);
    if (glm::determinant(r) < 0.0f) {
        outScale.x = -outScale.x;
        r[0] = -r[0];
    }

    // Exact inverse of R = Ry(y) * Rx(x) * Rz(z)
    const float sinX = std::clamp(-r[2][1], -1.0f, 1.0f);
    const float rx = std::asin(sinX);
    const float cosX = std::cos(rx);

    float ry = 0.0f;
    float rz = 0.0f;
    if (std::abs(cosX) > 1e-5f) {
        ry = std::atan2(r[2][0], r[2][2]);
        rz = std::atan2(r[0][1], r[1][1]);
    } else {
        ry = std::atan2(-r[0][2], r[0][0]);
        rz = 0.0f;
    }

    outRotDeg = glm::degrees(glm::vec3{rx, ry, rz});
}

uint32_t LevelData::AllocateEntityId() const {
    uint32_t maxId = 0;
    for (const auto& e : entities) {
        maxId = std::max(maxId, e.id);
    }
    return maxId + 1;
}

const LevelEntity* LevelData::FindEntityById(uint32_t id) const {
    if (id == 0) return nullptr;
    for (const auto& e : entities) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

glm::mat4 LevelData::ComputeEntityWorldMatrix(const LevelEntity& e) const {
    glm::mat4 world = e.ComputeModelMatrix();
    uint32_t curParent = e.parentId;
    int guard = 0;
    while (curParent != 0 && guard < 32) {
        const LevelEntity* p = FindEntityById(curParent);
        if (!p || p->id == e.id) break;
        world = p->ComputeModelMatrix() * world;
        curParent = p->parentId;
        ++guard;
    }
    return world;
}

bool LevelData::IsEntityEffectivelyEnabled(const LevelEntity& e) const {
    if (!e.enabled) return false;
    uint32_t curParent = e.parentId;
    int guard = 0;
    while (curParent != 0 && guard < 32) {
        const LevelEntity* p = FindEntityById(curParent);
        if (!p || p->id == e.id) break;
        if (!p->enabled) return false;
        curParent = p->parentId;
        ++guard;
    }
    return true;
}

LevelData CreateMinimalNewLevel() {
    LevelData level;
    level.name = "New Arena";
    uint32_t nextId = 1;
    auto add = [&](const char* name, EntityType type, glm::vec3 pos, glm::vec3 scale, int tex, glm::vec4 tint = {1, 1, 1, 1}) {
        LevelEntity e;
        e.id = nextId++;
        e.name = name;
        e.type = type;
        e.position = pos;
        e.scale = scale;
        e.textureIndex = tex;
        e.tint = tint;
        level.entities.push_back(std::move(e));
    };

    add("Floor", EntityType::StaticMesh, {0.0f, -0.5f, 0.0f}, {20.0f, 1.0f, 20.0f}, 0);
    add("NorthWall", EntityType::StaticMesh, {0.0f, 2.5f, -10.5f}, {21.0f, 5.0f, 1.0f}, 1);
    add("SouthWall", EntityType::StaticMesh, {0.0f, 2.5f,  10.5f}, {21.0f, 5.0f, 1.0f}, 1);
    add("WestWall", EntityType::StaticMesh, {-10.5f, 2.5f, 0.0f}, {1.0f, 5.0f, 20.0f}, 1);
    add("EastWall", EntityType::StaticMesh, { 10.5f, 2.5f, 0.0f}, {1.0f, 5.0f, 20.0f}, 1);
    add("CenterCover", EntityType::StaticMesh, {0.0f, 0.65f, 0.0f}, {3.5f, 1.3f, 1.0f}, 2);
    add("PlayerSpawn", EntityType::PlayerSpawn, {0.0f, 0.05f, 6.5f}, {0.8f, 1.8f, 0.8f}, 2, {0.2f, 0.9f, 0.4f, 1.0f});
    add("Target_1", EntityType::EnemySpawn, {0.0f, 0.0f, -6.5f}, {0.8f, 1.8f, 0.8f}, 2, {0.9f, 0.25f, 0.25f, 1.0f});
    return level;
}

LevelData CreateDefaultGrayboxLevel() {
    LevelData level;
    level.name = "Firing Range";
    uint32_t nextId = 1;
    auto add = [&](const char* name, EntityType type, glm::vec3 pos, glm::vec3 scale, int tex, glm::vec4 tint = {1, 1, 1, 1}) {
        LevelEntity e;
        e.id = nextId++;
        e.name = name;
        e.type = type;
        e.position = pos;
        e.scale = scale;
        e.textureIndex = tex;
        e.tint = tint;
        level.entities.push_back(std::move(e));
    };

    // Room shell
    add("Floor", EntityType::StaticMesh, {0.0f, -0.5f, -3.0f}, {24.0f, 1.0f, 30.0f}, 0);
    add("Ceiling", EntityType::StaticMesh, {0.0f, 6.5f, -3.0f}, {24.0f, 1.0f, 30.0f}, 1, {0.75f, 0.78f, 0.84f, 1.0f});
    add("NorthWall", EntityType::StaticMesh, {0.0f, 3.0f, -18.5f}, {25.0f, 6.0f, 1.0f}, 1);
    add("SouthWall", EntityType::StaticMesh, {0.0f, 3.0f,  12.5f}, {25.0f, 6.0f, 1.0f}, 1);
    add("WestWall", EntityType::StaticMesh, {-12.5f, 3.0f, -3.0f}, {1.0f, 6.0f, 30.0f}, 1);
    add("EastWall", EntityType::StaticMesh, { 12.5f, 3.0f, -3.0f}, {1.0f, 6.0f, 30.0f}, 1);

    // Cover & pillars
    add("CenterBarrier", EntityType::StaticMesh, {0.0f, 0.65f, 0.0f}, {4.0f, 1.3f, 1.2f}, 2);
    add("LeftPillar", EntityType::StaticMesh, {-5.5f, 1.5f, -2.0f}, {1.6f, 3.0f, 1.6f}, 1, {0.88f, 0.90f, 0.95f, 1.0f});
    add("RightPillar", EntityType::StaticMesh, { 5.5f, 1.5f, -2.0f}, {1.6f, 3.0f, 1.6f}, 1, {0.88f, 0.90f, 0.95f, 1.0f});

    // Stairs
    add("Step1", EntityType::StaticMesh, {-7.5f, 0.15f, 5.0f}, {3.0f, 0.30f, 1.0f}, 2);
    add("Step2", EntityType::StaticMesh, {-7.5f, 0.30f, 4.0f}, {3.0f, 0.60f, 1.0f}, 2);
    add("Step3", EntityType::StaticMesh, {-7.5f, 0.45f, 3.0f}, {3.0f, 0.90f, 1.0f}, 2);
    add("Platform", EntityType::StaticMesh, {-7.5f, 0.60f, 1.0f}, {3.0f, 1.20f, 3.0f}, 0, {0.85f, 0.88f, 0.92f, 1.0f});

    // Pedestals
    add("PedestalClose", EntityType::StaticMesh, {-4.5f, 0.25f, -6.5f},  {1.6f, 0.5f, 1.6f}, 2);
    add("PedestalMid", EntityType::StaticMesh,   { 0.0f, 0.25f, -11.5f}, {1.6f, 0.5f, 1.6f}, 2);
    add("PedestalFar", EntityType::StaticMesh,   { 4.5f, 0.25f, -15.5f}, {1.6f, 0.5f, 1.6f}, 2);

    // Gameplay markers
    add("PlayerSpawn", EntityType::PlayerSpawn, {0.0f, 0.05f, 8.0f}, {0.8f, 1.8f, 0.8f}, 2, {0.2f, 0.9f, 0.4f, 1.0f});
    add("Target_Close", EntityType::EnemySpawn, {-4.5f, 0.5f, -6.5f},  {0.8f, 1.8f, 0.8f}, 2, {0.9f, 0.25f, 0.25f, 1.0f});
    add("Target_Mid", EntityType::EnemySpawn,   { 0.0f, 0.5f, -11.5f}, {0.8f, 1.8f, 0.8f}, 2, {0.9f, 0.25f, 0.25f, 1.0f});
    add("Target_Far", EntityType::EnemySpawn,   { 4.5f, 0.5f, -15.5f}, {0.8f, 1.8f, 0.8f}, 2, {0.9f, 0.25f, 0.25f, 1.0f});
    add("CoverNode_Center", EntityType::CoverNode, {0.0f, 0.5f, 1.2f}, {0.6f, 1.0f, 0.6f}, 2, {0.2f, 0.7f, 0.95f, 1.0f});
    add("AmmoCrate", EntityType::AmmoPickup, {4.0f, 0.25f, 5.5f}, {0.7f, 0.5f, 0.7f}, 2, {0.95f, 0.85f, 0.2f, 1.0f});
    add("RangeTrigger", EntityType::TriggerVolume, {0.0f, 1.5f, 3.0f}, {6.0f, 3.0f, 2.0f}, 2, {0.75f, 0.35f, 0.95f, 0.35f});

    return level;
}

bool SaveLevelJson(const std::string& path, const LevelData& level) {
    namespace fs = std::filesystem;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path());
    }

    nlohmann::json root;
    root["name"] = level.name;
    root["entities"] = nlohmann::json::array();

    for (const auto& e : level.entities) {
        nlohmann::json jOverrides = nlohmann::json::array();
        for (const auto& ov : e.nodeOverrides) {
            jOverrides.push_back({
                {"node_index", ov.nodeIndex},
                {"visible", ov.visible},
                {"pos_offset", {ov.positionOffset.x, ov.positionOffset.y, ov.positionOffset.z}},
                {"rot_offset_deg", {ov.rotationOffsetDeg.x, ov.rotationOffsetDeg.y, ov.rotationOffsetDeg.z}},
                {"scale_mult", {ov.scaleMultiplier.x, ov.scaleMultiplier.y, ov.scaleMultiplier.z}}
            });
        }
        root["entities"].push_back({
            {"id", e.id},
            {"parent_id", e.parentId},
            {"enabled", e.enabled},
            {"name", e.name},
            {"type", static_cast<int>(e.type)},
            {"position", {e.position.x, e.position.y, e.position.z}},
            {"rotation_deg", {e.rotationDeg.x, e.rotationDeg.y, e.rotationDeg.z}},
            {"scale", {e.scale.x, e.scale.y, e.scale.z}},
            {"tint", {e.tint.r, e.tint.g, e.tint.b, e.tint.a}},
            {"texture_index", e.textureIndex},
            {"model_path", e.modelPath},
            {"model_texture_path", e.modelTexturePath},
            {"model_submesh_index", e.modelSubMeshIndex},
            {"animation_clip_index", e.animationClipIndex},
            {"material_path", e.materialPath},
            {"target_scene_name", e.targetSceneName},
            {"collider_mode", static_cast<int>(e.colliderMode)},
            {"collider_only", e.colliderOnly},
            {"lod_level", e.lodLevel},
            {"lod_min_dist", e.lodMinDist},
            {"lod_max_dist", e.lodMaxDist},
            {"node_overrides", std::move(jOverrides)}
        });
    }

    std::ofstream os(path);
    if (!os.is_open()) {
        FPS_LOG_ERROR("Failed to save level JSON: %s", path.c_str());
        return false;
    }
    os << root.dump(2);
    FPS_LOG_INFO("Saved level JSON (%zu entities) to %s", level.entities.size(), path.c_str());
    return true;
}

bool LoadLevelJson(const std::string& path, LevelData& outLevel) {
    std::ifstream is(path);
    if (!is.is_open()) {
        FPS_LOG_ERROR("Failed to open level JSON: %s", path.c_str());
        return false;
    }

    nlohmann::json root;
    try {
        is >> root;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("Level JSON parse error: %s", e.what());
        return false;
    }

    LevelData lvl;
    lvl.name = root.value("name", "Loaded Level");
    if (root.contains("entities") && root["entities"].is_array()) {
        for (const auto& je : root["entities"]) {
            LevelEntity e;
            e.id = je.value("id", 0u);
            e.parentId = je.value("parent_id", 0u);
            e.enabled = je.value("enabled", true);
            e.name = je.value("name", "Entity");
            e.type = static_cast<EntityType>(je.value("type", 0));
            if (je.contains("position") && je["position"].size() == 3) {
                e.position = {je["position"][0], je["position"][1], je["position"][2]};
            }
            if (je.contains("rotation_deg") && je["rotation_deg"].size() == 3) {
                e.rotationDeg = {je["rotation_deg"][0], je["rotation_deg"][1], je["rotation_deg"][2]};
            }
            if (je.contains("scale") && je["scale"].size() == 3) {
                e.scale = {je["scale"][0], je["scale"][1], je["scale"][2]};
            }
            if (je.contains("tint") && je["tint"].size() == 4) {
                e.tint = {je["tint"][0], je["tint"][1], je["tint"][2], je["tint"][3]};
            }
            e.textureIndex = je.value("texture_index", 0);
            e.modelPath = je.value("model_path", "");
            e.modelTexturePath = je.value("model_texture_path", "");
            e.modelSubMeshIndex = je.value("model_submesh_index", -1);
            e.animationClipIndex = je.value("animation_clip_index", 0);
            e.materialPath = je.value("material_path", "");
            e.targetSceneName = je.value("target_scene_name", "");
            e.colliderMode = static_cast<ColliderMode>(je.value("collider_mode", 0));
            e.colliderOnly = je.value("collider_only", false);
            e.lodLevel = je.value("lod_level", -1);
            e.lodMinDist = je.value("lod_min_dist", 0.0f);
            e.lodMaxDist = je.value("lod_max_dist", 0.0f);
            if (je.contains("node_overrides") && je["node_overrides"].is_array()) {
                for (const auto& jo : je["node_overrides"]) {
                    ModelNodeOverride ov;
                    ov.nodeIndex = jo.value("node_index", -1);
                    ov.visible = jo.value("visible", true);
                    if (jo.contains("pos_offset") && jo["pos_offset"].size() == 3) {
                        ov.positionOffset = {jo["pos_offset"][0], jo["pos_offset"][1], jo["pos_offset"][2]};
                    }
                    if (jo.contains("rot_offset_deg") && jo["rot_offset_deg"].size() == 3) {
                        ov.rotationOffsetDeg = {jo["rot_offset_deg"][0], jo["rot_offset_deg"][1], jo["rot_offset_deg"][2]};
                    }
                    if (jo.contains("scale_mult") && jo["scale_mult"].size() == 3) {
                        ov.scaleMultiplier = {jo["scale_mult"][0], jo["scale_mult"][1], jo["scale_mult"][2]};
                    }
                    if (ov.nodeIndex >= 0) {
                        e.nodeOverrides.push_back(ov);
                    }
                }
            }
            lvl.entities.push_back(std::move(e));
        }
    }

    outLevel.name = std::move(lvl.name);
    outLevel.entities = std::move(lvl.entities);
    FPS_LOG_INFO("Loaded level JSON (%zu entities) from %s", outLevel.entities.size(), path.c_str());
    return true;
}

bool PackBinaryArchive(const std::string& path,
                       const LevelData& level,
                       PackTextureProfile profile,
                       bool includeLightmap) {
    namespace fs = std::filesystem;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path());
    }

    std::ofstream os(path, std::ios::binary);
    if (!os.is_open()) {
        FPS_LOG_ERROR("Failed to open binary archive for writing: %s", path.c_str());
        return false;
    }

    WritePod(os, kBinaryMagic);
    WritePod(os, kBinaryVersion);
    WriteString(os, level.name);

    const uint32_t entityCount = static_cast<uint32_t>(level.entities.size());
    WritePod(os, entityCount);
    for (const auto& e : level.entities) {
        WritePod(os, e.id);
        WriteString(os, e.name);
        WritePod(os, static_cast<uint8_t>(e.type));
        WritePod(os, e.position);
        WritePod(os, e.rotationDeg);
        WritePod(os, e.scale);
        WritePod(os, e.tint);
        WritePod(os, static_cast<int32_t>(e.textureIndex));
        WriteString(os, e.modelPath);
        WriteString(os, e.modelTexturePath);
        WritePod(os, static_cast<int32_t>(e.animationClipIndex));
        WriteString(os, e.materialPath);
        WriteString(os, e.targetSceneName);
        WritePod(os, e.parentId);
        WritePod(os, static_cast<uint8_t>(e.enabled ? 1 : 0));
        WritePod(os, static_cast<int32_t>(e.modelSubMeshIndex));
        WritePod(os, static_cast<uint8_t>(e.colliderMode));
        WritePod(os, static_cast<uint8_t>(e.colliderOnly ? 1 : 0));
        WritePod(os, static_cast<int32_t>(e.lodLevel));
        WritePod(os, e.lodMinDist);
        WritePod(os, e.lodMaxDist);
        const uint32_t ovCount = static_cast<uint32_t>(e.nodeOverrides.size());
        WritePod(os, ovCount);
        for (const auto& ov : e.nodeOverrides) {
            WritePod(os, static_cast<int32_t>(ov.nodeIndex));
            WritePod(os, static_cast<uint8_t>(ov.visible ? 1 : 0));
            WritePod(os, ov.positionOffset);
            WritePod(os, ov.rotationOffsetDeg);
            WritePod(os, ov.scaleMultiplier);
        }
    }

    const uint32_t weaponCount = static_cast<uint32_t>(level.weapons.size());
    WritePod(os, weaponCount);
    for (const auto& w : level.weapons) {
        WriteString(os, w.id);
        WriteString(os, w.name);
        WritePod(os, static_cast<uint8_t>(w.fireMode));
        WritePod(os, static_cast<uint8_t>(w.ballistics.type));
        WritePod(os, w.ballistics.damage);
        WritePod(os, w.ballistics.headshotMultiplier);
        WritePod(os, w.ballistics.maxRange);
        WritePod(os, w.ballistics.falloffStart);
        WritePod(os, w.ballistics.falloffMinMultiplier);
        WritePod(os, w.ballistics.rpm);
        WritePod(os, w.ballistics.projectileSpeed);
        WritePod(os, w.ballistics.projectileGravity);
        WritePod(os, static_cast<int32_t>(w.ammo.magSize));
        WritePod(os, w.ammo.tacticalReloadSec);
        WritePod(os, w.ammo.emptyReloadSec);
        WritePod(os, w.handling.adsTimeSec);
        WritePod(os, w.handling.adsFov);
        WritePod(os, w.handling.moveSpeedMultiplier);
        WritePod(os, w.handling.viewmodelOffset);
        WritePod(os, w.handling.equipTimeSec);
        WritePod(os, w.handling.unequipTimeSec);
        WritePod(os, w.recoil.pitchKick);
        WritePod(os, w.recoil.yawKickRange);
        WritePod(os, w.recoil.recoverySpeed);
        WritePod(os, w.recoil.hipSpreadDeg);
        WritePod(os, w.recoil.adsSpreadDeg);
        WritePod(os, w.recoil.bloomPerShot);
        WriteString(os, w.viewmodel.modelPath);
        WriteString(os, w.viewmodel.materialPath);
        WriteString(os, w.viewmodel.textureDir);
        WritePod(os, w.viewmodel.adsOffset);
        WritePod(os, w.viewmodel.rotationDeg);
        WritePod(os, w.viewmodel.scale);
        WritePod(os, static_cast<int32_t>(w.viewmodel.idleClipIndex));
        WritePod(os, static_cast<int32_t>(w.viewmodel.fireClipIndex));
        WritePod(os, static_cast<int32_t>(w.viewmodel.reloadClipIndex));
        WritePod(os, static_cast<int32_t>(w.viewmodel.equipClipIndex));
        WritePod(os, w.viewmodel.animSpeed);
    }

    // Generate & compress level textures (BC1/DXT1 for PC, ASTC 4x4 for Mobile) + baked lightmap
    std::vector<renderer::PackedTextureAsset> pcTextures;
    std::vector<renderer::PackedTextureAsset> mobileTextures;

    const auto floorPx  = renderer::Texture::GenerateGrayboxGridPixels(128, 0x4A525EFF, 0x262B33FF, 0x39404AFF);
    const auto wallPx   = renderer::Texture::GenerateGrayboxGridPixels(128, 0x7A828EFF, 0x434952FF, 0x646C78FF);
    const auto accentPx = renderer::Texture::GenerateGrayboxGridPixels(128, 0xD97B29FF, 0x753B0EFF, 0xB8621CFF);

    std::vector<uint8_t> lmPx;
    uint32_t lmRes = 64;
    glm::vec4 lmBounds = level.lightmapBounds;
    if (includeLightmap) {
        if (level.bakedLightmapSize > 0 && !level.bakedLightmapRGBA.empty()) {
            lmPx = level.bakedLightmapRGBA;
            lmRes = level.bakedLightmapSize;
        } else {
            renderer::LightmapBakeSettings bakeSettings;
            bakeSettings.resolution = 128;
            const auto baked = renderer::LightmapBaker::Bake(
                level,
                glm::normalize(glm::vec3{-0.45f, -0.85f, -0.35f}),
                glm::vec3{1.0f, 0.97f, 0.92f},
                bakeSettings);
            lmPx = baked.rgbaPixels;
            lmRes = static_cast<uint32_t>(baked.width);
            lmBounds = baked.worldBoundsXZ;
        }
    }

    const bool packPC = (profile == PackTextureProfile::Universal || profile == PackTextureProfile::PC_BC);
    const bool packMob = (profile == PackTextureProfile::Universal || profile == PackTextureProfile::Mobile_ASTC);

    if (packPC) {
        pcTextures.push_back(renderer::CompressToBC1(128, 128, floorPx.data()));
        pcTextures.push_back(renderer::CompressToBC1(128, 128, wallPx.data()));
        pcTextures.push_back(renderer::CompressToBC1(128, 128, accentPx.data()));
        if (includeLightmap && !lmPx.empty()) {
            pcTextures.push_back(renderer::CompressToBC1(static_cast<int>(lmRes), static_cast<int>(lmRes), lmPx.data()));
        }
    }
    if (packMob) {
        mobileTextures.push_back(renderer::CompressToASTC4x4(128, 128, floorPx.data()));
        mobileTextures.push_back(renderer::CompressToASTC4x4(128, 128, wallPx.data()));
        mobileTextures.push_back(renderer::CompressToASTC4x4(128, 128, accentPx.data()));
        if (includeLightmap && !lmPx.empty()) {
            mobileTextures.push_back(renderer::CompressToASTC4x4(static_cast<int>(lmRes), static_cast<int>(lmRes), lmPx.data()));
        }
    }

    WriteTextureList(os, pcTextures);
    WriteTextureList(os, mobileTextures);

    // v4: Packed material assets
    const uint32_t matCount = static_cast<uint32_t>(level.materials.size());
    WritePod(os, matCount);
    for (const auto& [keyPath, m] : level.materials) {
        WriteString(os, keyPath);
        WriteString(os, m.id);
        WriteString(os, m.name);
        WriteString(os, m.albedoPath);
        WriteString(os, m.normalPath);
        WriteString(os, m.ormPath);
        WriteString(os, m.emissivePath);
        WritePod(os, m.baseColor);
        WritePod(os, m.emissiveColor);
        WritePod(os, m.metallic);
        WritePod(os, m.roughness);
        WritePod(os, m.uvTiling);
        WritePod(os, static_cast<uint8_t>(m.alphaMode));
        WritePod(os, m.alphaCutoff);
    }

    // v5: Anchored UILayout
    WriteString(os, level.hudLayout.name);
    WritePod(os, level.hudLayout.safeArea);
    const uint32_t uiCount = static_cast<uint32_t>(level.hudLayout.elements.size());
    WritePod(os, uiCount);
    for (const auto& u : level.hudLayout.elements) {
        WritePod(os, u.id);
        WriteString(os, u.name);
        WritePod(os, static_cast<uint8_t>(u.type));
        WritePod(os, static_cast<uint8_t>(u.binding));
        WritePod(os, static_cast<uint8_t>(u.visible ? 1 : 0));
        WritePod(os, static_cast<uint8_t>(u.mobileOnly ? 1 : 0));
        WritePod(os, u.anchorMin);
        WritePod(os, u.anchorMax);
        WritePod(os, u.pivot);
        WritePod(os, u.anchoredPos);
        WritePod(os, u.size);
        WritePod(os, u.bgColor);
        WritePod(os, u.fgColor);
        WriteString(os, u.text);
        WritePod(os, u.fontScale);
        WriteString(os, u.imagePath);
        WriteString(os, u.spriteAtlasPath);
        WriteString(os, u.spriteName);
        WritePod(os, u.uvMin);
        WritePod(os, u.uvMax);
        WritePod(os, u.nativeSize);
        WritePod(os, static_cast<uint8_t>(u.useNineSlice ? 1 : 0));
        WritePod(os, u.sliceBorders);
        WritePod(os, static_cast<uint8_t>(u.fillMode));
        WritePod(os, u.fillAmount);
    }

    // v6: Pre-baked Detour NavMesh binary tile
    const uint32_t navBytes = static_cast<uint32_t>(level.packedNavMesh.size());
    WritePod(os, navBytes);
    if (navBytes > 0) {
        os.write(reinterpret_cast<const char*>(level.packedNavMesh.data()), navBytes);
    }

    // v11: World-space XZ lightmap bounds
    WritePod(os, lmBounds);

    FPS_LOG_INFO("Packed binary archive v%u: %s (%u entities, %u weapons, %u materials, %u UI widgets, %u NavMesh bytes)",
                 kBinaryVersion, path.c_str(), entityCount, weaponCount, matCount, uiCount, navBytes);
    return os.good();
}

bool LoadBinaryArchive(const std::string& path, LevelData& outLevel) {
    std::ifstream is(path, std::ios::binary);
    if (!is.is_open()) {
        return false;
    }

    uint32_t magic = 0;
    uint32_t version = 0;
    if (!ReadPod(is, magic) || !ReadPod(is, version) || magic != kBinaryMagic ||
        (version < 1u || version > kBinaryVersion)) {
        FPS_LOG_ERROR("Invalid binary archive header: %s", path.c_str());
        return false;
    }

    LevelData lvl;
    if (!ReadString(is, lvl.name)) {
        return false;
    }

    uint32_t entityCount = 0;
    if (!ReadPod(is, entityCount) || entityCount > 100000u) {
        return false;
    }
    lvl.entities.reserve(entityCount);
    for (uint32_t i = 0; i < entityCount; ++i) {
        LevelEntity e;
        uint8_t typeVal = 0;
        int32_t texIdx = 0;
        if (!ReadPod(is, e.id) ||
            !ReadString(is, e.name) ||
            !ReadPod(is, typeVal) ||
            !ReadPod(is, e.position) ||
            !ReadPod(is, e.rotationDeg) ||
            !ReadPod(is, e.scale) ||
            !ReadPod(is, e.tint) ||
            !ReadPod(is, texIdx)) {
            return false;
        }
        e.type = static_cast<EntityType>(typeVal);
        e.textureIndex = texIdx;
        if (version >= 3u) {
            int32_t clipIdx = 0;
            if (!ReadString(is, e.modelPath)) {
                return false;
            }
            if (version >= 10u) {
                if (!ReadString(is, e.modelTexturePath)) {
                    return false;
                }
            }
            if (!ReadPod(is, clipIdx)) {
                return false;
            }
            e.animationClipIndex = clipIdx;
        }
        if (version >= 4u) {
            if (!ReadString(is, e.materialPath)) {
                return false;
            }
        }
        if (version >= 7u) {
            if (!ReadString(is, e.targetSceneName)) {
                return false;
            }
        }
        if (version >= 12u) {
            uint8_t enVal = 1;
            int32_t subIdx = -1;
            if (!ReadPod(is, e.parentId) || !ReadPod(is, enVal) || !ReadPod(is, subIdx)) {
                return false;
            }
            e.enabled = (enVal != 0);
            e.modelSubMeshIndex = subIdx;
        }
        if (version >= 13u) {
            uint8_t colMode = 0;
            uint8_t colOnly = 0;
            int32_t lodLvl = -1;
            if (!ReadPod(is, colMode) || !ReadPod(is, colOnly) || !ReadPod(is, lodLvl) ||
                !ReadPod(is, e.lodMinDist) || !ReadPod(is, e.lodMaxDist)) {
                return false;
            }
            e.colliderMode = static_cast<ColliderMode>(colMode);
            e.colliderOnly = (colOnly != 0);
            e.lodLevel = lodLvl;
        }
        if (version >= 9u) {
            uint32_t ovCount = 0;
            if (!ReadPod(is, ovCount) || ovCount > 65536u) {
                return false;
            }
            e.nodeOverrides.reserve(ovCount);
            for (uint32_t oi = 0; oi < ovCount; ++oi) {
                ModelNodeOverride ov;
                int32_t nIdx = -1;
                uint8_t visVal = 1;
                if (!ReadPod(is, nIdx) ||
                    !ReadPod(is, visVal) ||
                    !ReadPod(is, ov.positionOffset) ||
                    !ReadPod(is, ov.rotationOffsetDeg) ||
                    !ReadPod(is, ov.scaleMultiplier)) {
                    return false;
                }
                ov.nodeIndex = nIdx;
                ov.visible = (visVal != 0);
                e.nodeOverrides.push_back(ov);
            }
        }
        lvl.entities.push_back(std::move(e));
    }

    uint32_t weaponCount = 0;
    if (!ReadPod(is, weaponCount) || weaponCount > 256u) {
        return false;
    }
    lvl.weapons.reserve(weaponCount);
    for (uint32_t i = 0; i < weaponCount; ++i) {
        shooting::WeaponConfig w;
        uint8_t fireModeVal = 0;
        uint8_t ballTypeVal = 0;
        int32_t magSize = 0;
        if (!ReadString(is, w.id) ||
            !ReadString(is, w.name) ||
            !ReadPod(is, fireModeVal) ||
            !ReadPod(is, ballTypeVal) ||
            !ReadPod(is, w.ballistics.damage) ||
            !ReadPod(is, w.ballistics.headshotMultiplier) ||
            !ReadPod(is, w.ballistics.maxRange) ||
            !ReadPod(is, w.ballistics.falloffStart) ||
            !ReadPod(is, w.ballistics.falloffMinMultiplier) ||
            !ReadPod(is, w.ballistics.rpm) ||
            !ReadPod(is, w.ballistics.projectileSpeed) ||
            !ReadPod(is, w.ballistics.projectileGravity) ||
            !ReadPod(is, magSize) ||
            !ReadPod(is, w.ammo.tacticalReloadSec) ||
            !ReadPod(is, w.ammo.emptyReloadSec) ||
            !ReadPod(is, w.handling.adsTimeSec) ||
            !ReadPod(is, w.handling.adsFov) ||
            !ReadPod(is, w.handling.moveSpeedMultiplier) ||
            !ReadPod(is, w.handling.viewmodelOffset) ||
            !ReadPod(is, w.handling.equipTimeSec) ||
            !ReadPod(is, w.handling.unequipTimeSec) ||
            !ReadPod(is, w.recoil.pitchKick) ||
            !ReadPod(is, w.recoil.yawKickRange) ||
            !ReadPod(is, w.recoil.recoverySpeed) ||
            !ReadPod(is, w.recoil.hipSpreadDeg) ||
            !ReadPod(is, w.recoil.adsSpreadDeg) ||
            !ReadPod(is, w.recoil.bloomPerShot)) {
            return false;
        }
        w.fireMode = static_cast<shooting::FireMode>(fireModeVal);
        w.ballistics.type = static_cast<shooting::BallisticType>(ballTypeVal);
        w.ammo.magSize = magSize;
        if (version >= 14u) {
            int32_t idleC = 0, fireC = -1, relC = -1, eqC = -1;
            if (!ReadString(is, w.viewmodel.modelPath) ||
                !ReadString(is, w.viewmodel.materialPath) ||
                !ReadString(is, w.viewmodel.textureDir) ||
                !ReadPod(is, w.viewmodel.adsOffset) ||
                !ReadPod(is, w.viewmodel.rotationDeg) ||
                !ReadPod(is, w.viewmodel.scale) ||
                !ReadPod(is, idleC) || !ReadPod(is, fireC) || !ReadPod(is, relC) || !ReadPod(is, eqC) ||
                !ReadPod(is, w.viewmodel.animSpeed)) {
                return false;
            }
            w.viewmodel.idleClipIndex = idleC;
            w.viewmodel.fireClipIndex = fireC;
            w.viewmodel.reloadClipIndex = relC;
            w.viewmodel.equipClipIndex = eqC;
        } else {
            w.viewmodel.adsOffset = {0.0f, -0.105f, w.handling.viewmodelOffset.z + 0.08f};
        }
        lvl.weapons.push_back(std::move(w));
    }

    if (version >= 2u) {
        if (!ReadTextureList(is, lvl.packedTexturesPC) || !ReadTextureList(is, lvl.packedTexturesMobile)) {
            return false;
        }
    }

    if (version >= 4u) {
        uint32_t matCount = 0;
        if (!ReadPod(is, matCount) || matCount > 512u) {
            return false;
        }
        lvl.materials.reserve(matCount);
        for (uint32_t i = 0; i < matCount; ++i) {
            std::string keyPath;
            renderer::MaterialAsset m;
            uint8_t alphaVal = 0;
            if (!ReadString(is, keyPath) ||
                !ReadString(is, m.id) ||
                !ReadString(is, m.name) ||
                !ReadString(is, m.albedoPath) ||
                !ReadString(is, m.normalPath) ||
                !ReadString(is, m.ormPath) ||
                !ReadString(is, m.emissivePath) ||
                !ReadPod(is, m.baseColor) ||
                !ReadPod(is, m.emissiveColor) ||
                !ReadPod(is, m.metallic) ||
                !ReadPod(is, m.roughness) ||
                !ReadPod(is, m.uvTiling) ||
                !ReadPod(is, alphaVal) ||
                !ReadPod(is, m.alphaCutoff)) {
                return false;
            }
            m.alphaMode = static_cast<renderer::AlphaMode>(alphaVal);
            lvl.materials.emplace_back(std::move(keyPath), std::move(m));
        }
    }

    if (version >= 5u) {
        if (!ReadString(is, lvl.hudLayout.name) || !ReadPod(is, lvl.hudLayout.safeArea)) {
            return false;
        }
        uint32_t uiCount = 0;
        if (!ReadPod(is, uiCount) || uiCount > 512u) {
            return false;
        }
        lvl.hudLayout.elements.reserve(uiCount);
        for (uint32_t i = 0; i < uiCount; ++i) {
            ui::UIElement u;
            uint8_t typeVal = 0, bindVal = 0, visVal = 1, mobVal = 0;
            if (!ReadPod(is, u.id) ||
                !ReadString(is, u.name) ||
                !ReadPod(is, typeVal) ||
                !ReadPod(is, bindVal) ||
                !ReadPod(is, visVal) ||
                !ReadPod(is, mobVal) ||
                !ReadPod(is, u.anchorMin) ||
                !ReadPod(is, u.anchorMax) ||
                !ReadPod(is, u.pivot) ||
                !ReadPod(is, u.anchoredPos) ||
                !ReadPod(is, u.size) ||
                !ReadPod(is, u.bgColor) ||
                !ReadPod(is, u.fgColor) ||
                !ReadString(is, u.text) ||
                !ReadPod(is, u.fontScale)) {
                return false;
            }
            u.type = static_cast<ui::UIElementType>(typeVal);
            u.binding = static_cast<ui::UIBinding>(bindVal);
            u.visible = (visVal != 0);
            u.mobileOnly = (mobVal != 0);
            if (version >= 7u) {
                if (!ReadString(is, u.imagePath) ||
                    !ReadString(is, u.spriteAtlasPath) ||
                    !ReadString(is, u.spriteName) ||
                    !ReadPod(is, u.uvMin) ||
                    !ReadPod(is, u.uvMax)) {
                    return false;
                }
            }
            if (version >= 8u) {
                uint8_t nineVal = 0;
                uint8_t fillVal = 0;
                if (!ReadPod(is, u.nativeSize) ||
                    !ReadPod(is, nineVal) ||
                    !ReadPod(is, u.sliceBorders) ||
                    !ReadPod(is, fillVal) ||
                    !ReadPod(is, u.fillAmount)) {
                    return false;
                }
                u.useNineSlice = (nineVal != 0);
                u.fillMode = static_cast<ui::UIFillMode>(fillVal);
            }
            lvl.hudLayout.elements.push_back(std::move(u));
        }
        lvl.hasPackedHudLayout = !lvl.hudLayout.elements.empty();
    }

    if (version >= 6u) {
        uint32_t navBytes = 0;
        if (!ReadPod(is, navBytes) || navBytes > 32u * 1024u * 1024u) {
            return false;
        }
        lvl.packedNavMesh.resize(navBytes);
        if (navBytes > 0 && !is.read(reinterpret_cast<char*>(lvl.packedNavMesh.data()), navBytes)) {
            return false;
        }
    }

    if (version >= 11u) {
        if (!ReadPod(is, lvl.lightmapBounds)) {
            return false;
        }
    }

    outLevel = std::move(lvl);
    FPS_LOG_INFO("Loaded binary archive v%u: %s (%u entities, %u weapons, %zu PC / %zu Mobile textures)",
                 version, path.c_str(), entityCount, weaponCount,
                 outLevel.packedTexturesPC.size(), outLevel.packedTexturesMobile.size());
    return true;
}

} // namespace fps::scene
