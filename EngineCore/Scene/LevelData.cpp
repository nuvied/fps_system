#include "Scene/LevelData.h"
#include "Core/Log.h"
#include "Renderer/LightmapBaker.h"
#include "Renderer/Texture.h"

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fps::scene {

namespace {

constexpr uint32_t kBinaryMagic = 0x42535046u; // "FPSB"
constexpr uint32_t kBinaryVersion = 43u;

void StbiWriteToVec(void* context, void* data, int size) {
    if (!context || !data || size <= 0) return;
    auto* buf = static_cast<std::vector<uint8_t>*>(context);
    const auto* bytes = static_cast<const uint8_t*>(data);
    buf->insert(buf->end(), bytes, bytes + size);
}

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

LightProbe LightProbeGrid::SampleTrilinear(const glm::vec3& worldPos) const {
    LightProbe out{};
    if (!IsValid()) return out;

    const glm::vec3 span = glm::max(boundsMax - boundsMin, glm::vec3{0.001f});
    const glm::vec3 uvw = glm::clamp((worldPos - boundsMin) / span, glm::vec3{0.0f}, glm::vec3{1.0f});

    const float fx = uvw.x * static_cast<float>(std::max(countX - 1, 0));
    const float fy = uvw.y * static_cast<float>(std::max(countY - 1, 0));
    const float fz = uvw.z * static_cast<float>(std::max(countZ - 1, 0));

    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, countX - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, countY - 1);
    const int z0 = std::clamp(static_cast<int>(std::floor(fz)), 0, countZ - 1);
    const int x1 = std::min(x0 + 1, countX - 1);
    const int y1 = std::min(y0 + 1, countY - 1);
    const int z1 = std::min(z0 + 1, countZ - 1);

    const float tx = fx - static_cast<float>(x0);
    const float ty = fy - static_cast<float>(y0);
    const float tz = fz - static_cast<float>(z0);

    auto at = [&](int x, int y, int z) -> const LightProbe& {
        const size_t idx = static_cast<size_t>(x) +
                           static_cast<size_t>(countX) * (static_cast<size_t>(z) + static_cast<size_t>(countZ) * static_cast<size_t>(y));
        return probes[idx];
    };

    const LightProbe& c000 = at(x0, y0, z0);
    const LightProbe& c100 = at(x1, y0, z0);
    const LightProbe& c010 = at(x0, y1, z0);
    const LightProbe& c110 = at(x1, y1, z0);
    const LightProbe& c001 = at(x0, y0, z1);
    const LightProbe& c101 = at(x1, y0, z1);
    const LightProbe& c011 = at(x0, y1, z1);
    const LightProbe& c111 = at(x1, y1, z1);

    auto triLerp = [&](auto getter) {
        const auto c00 = glm::mix(getter(c000), getter(c100), tx);
        const auto c10 = glm::mix(getter(c010), getter(c110), tx);
        const auto c01 = glm::mix(getter(c001), getter(c101), tx);
        const auto c11 = glm::mix(getter(c011), getter(c111), tx);
        const auto c0 = glm::mix(c00, c10, ty);
        const auto c1 = glm::mix(c01, c11, ty);
        return glm::mix(c0, c1, tz);
    };

    for (int f = 0; f < 6; ++f) {
        out.faces[f] = triLerp([f](const LightProbe& p) { return p.faces[f]; });
    }
    out.skyVisibility = triLerp([](const LightProbe& p) { return p.skyVisibility; });
    return out;
}

uint32_t LevelData::AllocateEntityId() const {
    uint32_t maxId = 0;
    for (const auto& e : entities) {
        maxId = std::max(maxId, e.id);
    }
    return maxId + 1;
}

const LevelEntity* LevelData::FindEntityById(uint32_t id) const {
    if (id == 0 || entities.empty()) return nullptr;
    const size_t n = entities.size();
    const uint32_t firstId = entities.front().id;
    const uint32_t lastId = entities.back().id;
    const LevelEntity* dataPtr = entities.data();

    if (m_idCacheSize != n || m_idCacheFirst != firstId ||
        m_idCacheLast != lastId || m_idCacheDataPtr != dataPtr) {
        uint32_t maxSmallId = 0;
        for (const auto& e : entities) {
            if (e.id <= 65536u && e.id > maxSmallId) {
                maxSmallId = e.id;
            }
        }
        m_idFlatCache.assign(static_cast<size_t>(maxSmallId) + 1u, -1);
        m_idOverflowCache.clear();
        for (size_t i = 0; i < n; ++i) {
            const uint32_t eid = entities[i].id;
            if (eid <= maxSmallId) {
                m_idFlatCache[eid] = static_cast<int32_t>(i);
            } else {
                m_idOverflowCache[eid] = i;
            }
        }
        m_idCacheSize = n;
        m_idCacheFirst = firstId;
        m_idCacheLast = lastId;
        m_idCacheDataPtr = dataPtr;
    }

    if (id < m_idFlatCache.size()) {
        const int32_t idx = m_idFlatCache[id];
        if (idx >= 0 && static_cast<size_t>(idx) < n && entities[static_cast<size_t>(idx)].id == id) {
            return &entities[static_cast<size_t>(idx)];
        }
    } else if (!m_idOverflowCache.empty()) {
        auto it = m_idOverflowCache.find(id);
        if (it != m_idOverflowCache.end() && it->second < n && entities[it->second].id == id) {
            return &entities[it->second];
        }
    }

    // Fallback linear scan if an entity ID was mutated in-place without changing vector size/ends
    for (size_t i = 0; i < n; ++i) {
        if (entities[i].id == id) {
            if (id < m_idFlatCache.size()) {
                m_idFlatCache[id] = static_cast<int32_t>(i);
            } else {
                m_idOverflowCache[id] = i;
            }
            return &entities[i];
        }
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
        nlohmann::json jEnt = {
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
            {"is_objective_zone", e.isObjectiveZone},
            {"objective_label", e.objectiveLabel},
            {"trigger_once", e.triggerOnce},
            {"action_list_id", e.actionListId},
            {"pickup_kind", static_cast<int>(e.pickupKind)},
            {"interact_prompt", e.interactPrompt},
            {"interact_radius", e.interactRadius},
            {"interact_angle_deg", e.interactMaxAngleDeg},
            {"interact_once", e.interactOnce},
            {"enemy_behavior", GetEnemyBehaviorName(e.enemyBehavior)},
            {"enemy_archetype", GetEnemyArchetypeName(e.enemyArchetype)},
            {"agent_team", GetAgentTeamName(e.agentTeam)},
            {"spawn_team", e.spawnTeam},
            {"enemy_variant_id", e.enemyVariantId},
            {"spawn_mode", static_cast<int>(e.spawnMode)},
            {"spawn_interval_sec", e.spawnIntervalSec},
            {"max_spawn_count", e.maxSpawnCount},
            {"collider_mode", static_cast<int>(e.colliderMode)},
            {"collider_only", e.colliderOnly},
            {"lod_level", e.lodLevel},
            {"lod_min_dist", e.lodMinDist},
            {"lod_max_dist", e.lodMaxDist},
            {"node_overrides", std::move(jOverrides)}
        };
        if (!e.materialSlotOverrides.empty()) {
            jEnt["material_slot_overrides"] = e.materialSlotOverrides;
        }
        if (e.type == EntityType::Light) {
            jEnt["light"] = {
                {"kind", static_cast<int>(e.lightKind)},
                {"mode", static_cast<int>(e.lightMode)},
                {"color", {e.lightColor.r, e.lightColor.g, e.lightColor.b}},
                {"intensity", e.lightIntensity},
                {"range", e.lightRange},
                {"spot_inner_deg", e.lightSpotInnerDeg},
                {"spot_outer_deg", e.lightSpotOuterDeg},
                {"flicker_amplitude", e.lightFlickerAmplitude},
                {"flicker_speed", e.lightFlickerSpeed}
            };
        }
        if (e.type == EntityType::WaveManager) {
            nlohmann::json jWaves = nlohmann::json::array();
            for (const auto& w : e.waves) {
                jWaves.push_back({
                    {"name", w.name},
                    {"spawn_point_ids", w.spawnPointIds},
                    {"total_enemy_count", w.totalEnemyCount},
                    {"max_concurrent", w.maxConcurrent},
                    {"spawn_interval_sec", w.spawnIntervalSec},
                    {"delay_before_start_sec", w.delayBeforeStartSec},
                    {"on_wave_start_action_list_id", w.onWaveStartActionListId},
                    {"on_wave_end_action_list_id", w.onWaveEndActionListId}
                });
            }
            jEnt["wave_manager"] = {
                {"auto_start", e.waveAutoStart},
                {"auto_advance", e.waveAutoAdvance},
                {"all_complete_action_list_id", e.waveAllCompleteActionListId},
                {"waves", std::move(jWaves)}
            };
        }
        if (e.lightmapScaleOffset.x > 0.0f) {
            jEnt["lightmap_st"] = {e.lightmapScaleOffset.x, e.lightmapScaleOffset.y,
                                   e.lightmapScaleOffset.z, e.lightmapScaleOffset.w};
            jEnt["lightmap_index"] = e.lightmapIndex;
        }
        root["entities"].push_back(std::move(jEnt));
    }

    // Save baked lightmap PNG page(s) next to the level JSON so restarting Editor or running GameRuntime restores them
    std::vector<LevelData::BakedLightmapPage> pagesToSave = level.bakedLightmapPages;
    if (pagesToSave.empty() && level.bakedLightmapSize > 0 && !level.bakedLightmapRGBA.empty()) {
        pagesToSave.push_back({level.bakedLightmapSize, level.bakedLightmapRGBA});
    }
    if (!pagesToSave.empty()) {
        const fs::path levelDir = p.has_parent_path() ? p.parent_path() : fs::path(".");
        const std::string stem = p.stem().string();
        const fs::path lmDir = levelDir / "Lightmaps";
        std::error_code ec;
        fs::create_directories(lmDir, ec);

        nlohmann::json jLmFiles = nlohmann::json::array();
        for (size_t pi = 0; pi < pagesToSave.size(); ++pi) {
            const auto& pg = pagesToSave[pi];
            if (pg.size == 0 || pg.rgbaPixels.size() < static_cast<size_t>(pg.size) * static_cast<size_t>(pg.size) * 4u) {
                continue;
            }
            const std::string relName = "Lightmaps/" + stem + "_lm" + std::to_string(pi) + ".png";
            const fs::path fullPng = levelDir / relName;
            if (stbi_write_png(fullPng.string().c_str(),
                               static_cast<int>(pg.size),
                               static_cast<int>(pg.size),
                               4,
                               pg.rgbaPixels.data(),
                               static_cast<int>(pg.size) * 4) != 0) {
                jLmFiles.push_back(relName);
            }
        }
        if (!jLmFiles.empty()) {
            root["lightmap_files"] = std::move(jLmFiles);
            root["lightmap_bounds"] = {level.lightmapBounds.x, level.lightmapBounds.y,
                                       level.lightmapBounds.z, level.lightmapBounds.w};
        }
    }

    if (!level.externalLightmapFiles.empty()) {
        root["external_lightmap_files"] = level.externalLightmapFiles;
    }
    if (!level.uv2CacheFile.empty()) {
        root["uv2_cache_file"] = level.uv2CacheFile;
    }
    root["game_mode"] = {
        {"type", gameplay::GetGameModeName(level.gameMode.type)},
        {"score_limit", level.gameMode.scoreLimit},
        {"time_limit_sec", level.gameMode.timeLimitSec},
        {"total_waves", level.gameMode.totalWaves},
        {"intermission_sec", level.gameMode.intermissionSec}
    };
    if (level.lightProbes.IsValid()) {
        const fs::path levelDir = p.has_parent_path() ? p.parent_path() : fs::path(".");
        const std::string stem = p.stem().string();
        const std::string relProbe = "Lightmaps/" + stem + "_probes.bin";
        const fs::path fullProbe = levelDir / relProbe;
        std::error_code ec;
        fs::create_directories(fullProbe.parent_path(), ec);
        std::ofstream pos(fullProbe, std::ios::binary);
        if (pos.is_open()) {
            const uint32_t pMagic = 0x4252504Cu; // "LPRB"
            const uint32_t pVer = 1u;
            WritePod(pos, pMagic);
            WritePod(pos, pVer);
            WritePod(pos, level.lightProbes.boundsMin);
            WritePod(pos, level.lightProbes.boundsMax);
            WritePod(pos, static_cast<int32_t>(level.lightProbes.countX));
            WritePod(pos, static_cast<int32_t>(level.lightProbes.countY));
            WritePod(pos, static_cast<int32_t>(level.lightProbes.countZ));
            for (const auto& pr : level.lightProbes.probes) {
                for (int f = 0; f < 6; ++f) WritePod(pos, pr.faces[f]);
                WritePod(pos, pr.skyVisibility);
            }
            if (pos.good()) {
                root["light_probes_file"] = relProbe;
            }
        }
    }
    if (!level.packedNavMesh.empty()) {
        const fs::path levelDir = p.has_parent_path() ? p.parent_path() : fs::path(".");
        const std::string stem = p.stem().string();
        const std::string relNav = "NavMesh/" + stem + ".navbin";
        const fs::path fullNav = levelDir / relNav;
        std::error_code ec;
        fs::create_directories(fullNav.parent_path(), ec);
        std::ofstream nos(fullNav, std::ios::binary | std::ios::trunc);
        if (nos.is_open()) {
            nos.write(reinterpret_cast<const char*>(level.packedNavMesh.data()),
                      static_cast<std::streamsize>(level.packedNavMesh.size()));
            if (nos.good()) {
                root["navmesh_file"] = relNav;
            }
        }
    }

    const auto& env = level.environment;
    root["environment"] = {
        {"sky_mode", static_cast<int>(env.skyMode)},
        {"skybox_path", env.skyboxPath},
        {"sky_zenith_color", {env.skyZenithColor.r, env.skyZenithColor.g, env.skyZenithColor.b}},
        {"sky_horizon_color", {env.skyHorizonColor.r, env.skyHorizonColor.g, env.skyHorizonColor.b}},
        {"ground_color", {env.groundColor.r, env.groundColor.g, env.groundColor.b}},
        {"sun_direction", {env.sunDirection.x, env.sunDirection.y, env.sunDirection.z}},
        {"sun_color", {env.sunColor.r, env.sunColor.g, env.sunColor.b}},
        {"sun_intensity", env.sunIntensity},
        {"ambient_intensity", env.ambientIntensity},
        {"reflection_intensity", env.reflectionIntensity},
        {"sky_exposure", env.skyExposure},
        {"sky_rotation_deg", env.skyRotationDeg},
        {"fog_enabled", env.fogEnabled},
        {"fog_color", {env.fogColor.r, env.fogColor.g, env.fogColor.b}},
        {"fog_start", env.fogStart},
        {"fog_end", env.fogEnd},
        {"realtime_shadows", env.realtimeShadows},
        {"shadow_near_distance", env.shadowNearDistance},
        {"shadow_far_distance", env.shadowFarDistance},
        {"shadow_near_resolution", env.shadowNearResolution},
        {"shadow_far_resolution", env.shadowFarResolution},
        {"tonemap_enabled", env.tonemapEnabled},
        {"tonemap_exposure", env.tonemapExposure},
        {"color_saturation", env.colorSaturation},
        {"color_temperature", env.colorTemperature}
    };

    const auto& lm = level.lightmapBakeSettings;
    root["lightmap_bake_settings"] = {
        {"backend", static_cast<int>(lm.backend)},
        {"texels_per_meter", lm.texelsPerMeter},
        {"resolution", lm.resolution},
        {"max_lightmap_size", lm.maxLightmapSize},
        {"allow_split_lightmaps", lm.allowSplitLightmaps},
        {"bake_custom_meshes", lm.bakeCustomMeshes},
        {"auto_generate_uv2", lm.autoGenerateUV2},
        {"use_xatlas", lm.useXatlas},
        {"overlap_policy", static_cast<int>(lm.overlapPolicy)},
        {"chart_padding_px", lm.chartPaddingPx},
        {"dilation_px", lm.dilationPx},
        {"bake_ao", lm.bakeAo},
        {"ao_samples", lm.aoSamples},
        {"ao_radius", lm.aoRadius},
        {"ao_strength", lm.aoStrength},
        {"sun_samples", lm.sunSamples},
        {"sun_softness", lm.sunSoftness},
        {"direct_strength", lm.directStrength},
        {"ambient_strength", lm.ambientStrength},
        {"blur_pass", lm.blurPass}
    };

    const auto& lp = level.lightProbeBakeSettings;
    root["light_probe_bake_settings"] = {
        {"spacing_xz", lp.spacingXZ},
        {"spacing_y", lp.spacingY},
        {"samples_per_probe", lp.samplesPerProbe},
        {"sky_intensity", lp.skyIntensity},
        {"bounce_intensity", lp.bounceIntensity}
    };

    const auto& nb = level.navBakeSettings;
    root["nav_bake_settings"] = {
        {"cell_size", nb.cellSize},
        {"cell_height", nb.cellHeight},
        {"agent_radius", nb.agentRadius},
        {"agent_height", nb.agentHeight},
        {"agent_max_climb", nb.agentMaxClimb},
        {"agent_max_slope_deg", nb.agentMaxSlopeDeg},
        {"geometry_source", static_cast<int>(nb.geometrySource)},
        {"use_bounds", nb.useBounds},
        {"bounds_center", {nb.boundsCenter.x, nb.boundsCenter.y, nb.boundsCenter.z}},
        {"bounds_size", {nb.boundsSize.x, nb.boundsSize.y, nb.boundsSize.z}}
    };

    root["action_lists"] = nlohmann::json::array();
    for (const auto& al : level.actionLists) {
        nlohmann::json jSteps = nlohmann::json::array();
        for (const auto& st : al.steps) {
            jSteps.push_back({
                {"type", static_cast<int>(st.type)},
                {"wait_time_sec", st.waitTimeSec},
                {"text", st.text},
                {"sub_text", st.subText},
                {"marker_id", st.markerId},
                {"marker_label", st.markerLabel},
                {"marker_kind", static_cast<int>(st.markerKind)},
                {"target_entity_id", st.targetEntityId},
                {"target_position", {st.targetPosition.x, st.targetPosition.y, st.targetPosition.z}},
                {"ai_entity_id", st.aiEntityId},
                {"ai_filter_team", static_cast<int>(st.aiFilterTeam)},
                {"only_if_not_engaged", st.onlyIfNotEngaged},
                {"unlock_level_end", st.unlockLevelEnd},
                {"duration_sec", st.durationSec},
                {"door_offset", {st.doorOffset.x, st.doorOffset.y, st.doorOffset.z}},
                {"door_rot_deg", {st.doorRotDeg.x, st.doorRotDeg.y, st.doorRotDeg.z}},
                {"door_open", st.doorOpen},
                {"disable_collider_when_open", st.disableColliderWhenOpen},
                {"speaker_name", st.speakerName},
                {"audio_clip_path", st.audioClipPath},
                {"cutscene_id", st.cutsceneId},
                {"wave_index", st.waveIndex}
            });
        }
        root["action_lists"].push_back({
            {"id", al.id},
            {"name", al.name},
            {"steps", std::move(jSteps)}
        });
    }

    root["cutscenes"] = nlohmann::json::array();
    for (const auto& cs : level.cutscenes) {
        nlohmann::json jKeys = nlohmann::json::array();
        for (const auto& kf : cs.keyframes) {
            jKeys.push_back({
                {"time_sec", kf.timeSec},
                {"position", {kf.position.x, kf.position.y, kf.position.z}},
                {"look_at", {kf.lookAt.x, kf.lookAt.y, kf.lookAt.z}},
                {"fov_deg", kf.fovDeg},
                {"speaker", kf.speaker},
                {"subtitle", kf.subtitle},
                {"audio_clip_path", kf.audioClipPath}
            });
        }
        root["cutscenes"].push_back({
            {"id", cs.id},
            {"name", cs.name},
            {"play_on_level_start", cs.playOnLevelStart},
            {"skippable", cs.skippable},
            {"letterbox", cs.letterbox},
            {"fade_in_out", cs.fadeInOut},
            {"keyframes", std::move(jKeys)}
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
    std::ifstream is;
    std::vector<char> ioBuf(1024u * 1024u);
    is.rdbuf()->pubsetbuf(ioBuf.data(), static_cast<std::streamsize>(ioBuf.size()));
    is.open(path);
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
            if (je.contains("material_slot_overrides") && je["material_slot_overrides"].is_array()) {
                for (const auto& jms : je["material_slot_overrides"]) {
                    if (jms.is_string()) {
                        e.materialSlotOverrides.push_back(jms.get<std::string>());
                    } else {
                        e.materialSlotOverrides.emplace_back();
                    }
                }
            }
            e.targetSceneName = je.value("target_scene_name", "");
            e.isObjectiveZone = je.value("is_objective_zone", false);
            e.objectiveLabel = je.value("objective_label", "");
            e.triggerOnce = je.value("trigger_once", true);
            e.actionListId = je.value("action_list_id", 0u);
            e.pickupKind = static_cast<PickupType>(je.value("pickup_kind", 0));
            e.interactPrompt = je.value("interact_prompt", "Interact");
            e.interactRadius = je.value("interact_radius", 2.8f);
            e.interactMaxAngleDeg = je.value("interact_angle_deg", 60.0f);
            e.interactOnce = je.value("interact_once", true);
            e.enemyBehavior = ParseEnemyBehaviorType(je.value("enemy_behavior", "Cover"));
            e.enemyArchetype = ParseEnemyArchetype(je.value("enemy_archetype", "Rifleman"));
            e.agentTeam = ParseAgentTeam(je.value("agent_team", "Hostile"));
            e.spawnTeam = static_cast<uint8_t>(std::clamp(je.value("spawn_team", 0), 0, 2));
            e.enemyVariantId = je.value("enemy_variant_id", "");
            e.spawnMode = static_cast<SpawnMode>(je.value("spawn_mode", 0));
            e.spawnIntervalSec = je.value("spawn_interval_sec", 5.0f);
            e.maxSpawnCount = je.value("max_spawn_count", 0);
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
            if (je.contains("light") && je["light"].is_object()) {
                const auto& jl = je["light"];
                e.lightKind = static_cast<LightKind>(jl.value("kind", 0));
                e.lightMode = static_cast<LightBakeMode>(jl.value("mode", 0));
                if (jl.contains("color") && jl["color"].is_array() && jl["color"].size() == 3) {
                    e.lightColor = {jl["color"][0], jl["color"][1], jl["color"][2]};
                }
                e.lightIntensity = jl.value("intensity", e.lightIntensity);
                e.lightRange = jl.value("range", e.lightRange);
                e.lightSpotInnerDeg = jl.value("spot_inner_deg", e.lightSpotInnerDeg);
                e.lightSpotOuterDeg = jl.value("spot_outer_deg", e.lightSpotOuterDeg);
                e.lightFlickerAmplitude = jl.value("flicker_amplitude", e.lightFlickerAmplitude);
                e.lightFlickerSpeed = jl.value("flicker_speed", e.lightFlickerSpeed);
            }
            if (je.contains("wave_manager") && je["wave_manager"].is_object()) {
                const auto& jwm = je["wave_manager"];
                e.waveAutoStart = jwm.value("auto_start", false);
                e.waveAutoAdvance = jwm.value("auto_advance", true);
                e.waveAllCompleteActionListId = jwm.value("all_complete_action_list_id", 0u);
                if (jwm.contains("waves") && jwm["waves"].is_array()) {
                    for (const auto& jw : jwm["waves"]) {
                        EnemyWaveDef w;
                        w.name = jw.value("name", "Wave");
                        w.totalEnemyCount = std::max(1, jw.value("total_enemy_count", 5));
                        w.maxConcurrent = std::max(1, jw.value("max_concurrent", 3));
                        w.spawnIntervalSec = std::max(0.1f, jw.value("spawn_interval_sec", 1.2f));
                        w.delayBeforeStartSec = std::max(0.0f, jw.value("delay_before_start_sec", 1.0f));
                        w.onWaveStartActionListId = jw.value("on_wave_start_action_list_id", 0u);
                        w.onWaveEndActionListId = jw.value("on_wave_end_action_list_id", 0u);
                        if (jw.contains("spawn_point_ids") && jw["spawn_point_ids"].is_array()) {
                            for (const auto& sid : jw["spawn_point_ids"]) {
                                if (sid.is_number_unsigned() || sid.is_number_integer()) {
                                    const uint32_t spId = sid.get<uint32_t>();
                                    if (spId != 0) w.spawnPointIds.push_back(spId);
                                }
                            }
                        }
                        e.waves.push_back(std::move(w));
                    }
                }
            }
            if (je.contains("lightmap_st") && je["lightmap_st"].is_array() && je["lightmap_st"].size() == 4) {
                e.lightmapScaleOffset = {je["lightmap_st"][0], je["lightmap_st"][1],
                                         je["lightmap_st"][2], je["lightmap_st"][3]};
            }
            e.lightmapIndex = je.value("lightmap_index", 0);
            lvl.entities.push_back(std::move(e));
        }
    }

    if (root.contains("lightmap_bounds") && root["lightmap_bounds"].is_array() && root["lightmap_bounds"].size() == 4) {
        lvl.lightmapBounds = {root["lightmap_bounds"][0], root["lightmap_bounds"][1],
                              root["lightmap_bounds"][2], root["lightmap_bounds"][3]};
    }
    {
        namespace fs = std::filesystem;
        const fs::path levelDir = fs::path(path).has_parent_path() ? fs::path(path).parent_path() : fs::path(".");
        std::vector<std::string> lmRelPaths;
        if (root.contains("lightmap_files") && root["lightmap_files"].is_array()) {
            for (const auto& jRel : root["lightmap_files"]) {
                if (jRel.is_string()) lmRelPaths.push_back(jRel.get<std::string>());
            }
        } else {
            // Fallback: if entities have lightmap_st, auto-discover sidecar Lightmaps/<stem>_lm0.png, _lm1.png, ...
            bool anyLightmapped = false;
            for (const auto& e : lvl.entities) {
                if (e.lightmapScaleOffset.x > 0.0f) { anyLightmapped = true; break; }
            }
            if (anyLightmapped) {
                const std::string stem = fs::path(path).stem().string();
                std::error_code ec;
                for (int pi = 0; pi < 32; ++pi) {
                    const std::string rel = "Lightmaps/" + stem + "_lm" + std::to_string(pi) + ".png";
                    if (fs::exists(levelDir / rel, ec)) {
                        lmRelPaths.push_back(rel);
                    } else {
                        break;
                    }
                }
            }
        }
        for (const auto& rel : lmRelPaths) {
            const fs::path pngPath = levelDir / rel;
            int w = 0, h = 0, ch = 0;
            stbi_set_flip_vertically_on_load(0);
            unsigned char* pixels = stbi_load(pngPath.string().c_str(), &w, &h, &ch, 4);
            if (pixels && w > 0 && h > 0) {
                LevelData::BakedLightmapPage pg;
                pg.size = static_cast<uint32_t>(w);
                pg.rgbaPixels.assign(pixels, pixels + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                lvl.bakedLightmapPages.push_back(std::move(pg));
                stbi_image_free(pixels);
            }
        }
        if (!lvl.bakedLightmapPages.empty()) {
            lvl.bakedLightmapSize = lvl.bakedLightmapPages[0].size;
            lvl.bakedLightmapRGBA = lvl.bakedLightmapPages[0].rgbaPixels;
            FPS_LOG_INFO("Loaded %zu baked lightmap page(s) for '%s'", lvl.bakedLightmapPages.size(), lvl.name.c_str());
        }
    }

    if (root.contains("environment") && root["environment"].is_object()) {
        const auto& ej = root["environment"];
        auto readV3 = [&](const char* key, glm::vec3& dst) {
            if (ej.contains(key) && ej[key].is_array() && ej[key].size() == 3) {
                dst = {ej[key][0].get<float>(), ej[key][1].get<float>(), ej[key][2].get<float>()};
            }
        };
        lvl.environment.skyMode = static_cast<SkyMode>(ej.value("sky_mode", static_cast<int>(SkyMode::Procedural)));
        lvl.environment.skyboxPath = ej.value("skybox_path", "");
        readV3("sky_zenith_color", lvl.environment.skyZenithColor);
        readV3("sky_horizon_color", lvl.environment.skyHorizonColor);
        readV3("ground_color", lvl.environment.groundColor);
        readV3("sun_direction", lvl.environment.sunDirection);
        readV3("sun_color", lvl.environment.sunColor);
        lvl.environment.sunIntensity = ej.value("sun_intensity", lvl.environment.sunIntensity);
        lvl.environment.ambientIntensity = ej.value("ambient_intensity", lvl.environment.ambientIntensity);
        lvl.environment.reflectionIntensity = ej.value("reflection_intensity", lvl.environment.reflectionIntensity);
        lvl.environment.skyExposure = ej.value("sky_exposure", lvl.environment.skyExposure);
        lvl.environment.skyRotationDeg = ej.value("sky_rotation_deg", lvl.environment.skyRotationDeg);
        lvl.environment.fogEnabled = ej.value("fog_enabled", lvl.environment.fogEnabled);
        readV3("fog_color", lvl.environment.fogColor);
        lvl.environment.fogStart = ej.value("fog_start", lvl.environment.fogStart);
        lvl.environment.fogEnd = ej.value("fog_end", lvl.environment.fogEnd);
        lvl.environment.realtimeShadows = ej.value("realtime_shadows", lvl.environment.realtimeShadows);
        lvl.environment.shadowNearDistance = ej.value("shadow_near_distance", lvl.environment.shadowNearDistance);
        lvl.environment.shadowFarDistance = ej.value("shadow_far_distance", lvl.environment.shadowFarDistance);
        lvl.environment.shadowNearResolution = ej.value("shadow_near_resolution", lvl.environment.shadowNearResolution);
        lvl.environment.shadowFarResolution = ej.value("shadow_far_resolution", lvl.environment.shadowFarResolution);
        lvl.environment.tonemapEnabled = ej.value("tonemap_enabled", lvl.environment.tonemapEnabled);
        lvl.environment.tonemapExposure = ej.value("tonemap_exposure", lvl.environment.tonemapExposure);
        lvl.environment.colorSaturation = ej.value("color_saturation", lvl.environment.colorSaturation);
        lvl.environment.colorTemperature = ej.value("color_temperature", lvl.environment.colorTemperature);
    }

    if (root.contains("lightmap_bake_settings") && root["lightmap_bake_settings"].is_object()) {
        const auto& lj = root["lightmap_bake_settings"];
        auto& lm = lvl.lightmapBakeSettings;
        lm.backend = static_cast<renderer::LightmapBakeBackend>(lj.value("backend", static_cast<int>(lm.backend)));
        lm.texelsPerMeter = lj.value("texels_per_meter", lm.texelsPerMeter);
        lm.resolution = lj.value("resolution", lm.resolution);
        lm.maxLightmapSize = lj.value("max_lightmap_size", lm.maxLightmapSize);
        lm.allowSplitLightmaps = lj.value("allow_split_lightmaps", lm.allowSplitLightmaps);
        lm.bakeCustomMeshes = lj.value("bake_custom_meshes", lm.bakeCustomMeshes);
        lm.autoGenerateUV2 = lj.value("auto_generate_uv2", lm.autoGenerateUV2);
        lm.useXatlas = lj.value("use_xatlas", false);
        lm.overlapPolicy = static_cast<renderer::OverlapUVPolicy>(lj.value("overlap_policy", static_cast<int>(lm.overlapPolicy)));
        lm.chartPaddingPx = lj.value("chart_padding_px", lm.chartPaddingPx);
        lm.dilationPx = lj.value("dilation_px", lm.dilationPx);
        lm.bakeAo = lj.value("bake_ao", lm.bakeAo);
        lm.aoSamples = lj.value("ao_samples", lm.aoSamples);
        lm.aoRadius = lj.value("ao_radius", lm.aoRadius);
        lm.aoStrength = lj.value("ao_strength", lm.aoStrength);
        lm.sunSamples = lj.value("sun_samples", lm.sunSamples);
        lm.sunSoftness = lj.value("sun_softness", lm.sunSoftness);
        lm.directStrength = lj.value("direct_strength", lm.directStrength);
        lm.ambientStrength = lj.value("ambient_strength", lm.ambientStrength);
        lm.blurPass = lj.value("blur_pass", lm.blurPass);
    }

    if (root.contains("light_probe_bake_settings") && root["light_probe_bake_settings"].is_object()) {
        const auto& pj = root["light_probe_bake_settings"];
        auto& lp = lvl.lightProbeBakeSettings;
        lp.spacingXZ = pj.value("spacing_xz", lp.spacingXZ);
        lp.spacingY = pj.value("spacing_y", lp.spacingY);
        lp.samplesPerProbe = pj.value("samples_per_probe", lp.samplesPerProbe);
        lp.skyIntensity = pj.value("sky_intensity", lp.skyIntensity);
        lp.bounceIntensity = pj.value("bounce_intensity", lp.bounceIntensity);
    }

    if (root.contains("nav_bake_settings") && root["nav_bake_settings"].is_object()) {
        const auto& nj = root["nav_bake_settings"];
        auto& nb = lvl.navBakeSettings;
        nb.cellSize = nj.value("cell_size", nb.cellSize);
        nb.cellHeight = nj.value("cell_height", nb.cellHeight);
        nb.agentRadius = nj.value("agent_radius", nb.agentRadius);
        nb.agentHeight = nj.value("agent_height", nb.agentHeight);
        nb.agentMaxClimb = nj.value("agent_max_climb", nb.agentMaxClimb);
        nb.agentMaxSlopeDeg = nj.value("agent_max_slope_deg", nb.agentMaxSlopeDeg);
        nb.geometrySource = static_cast<nav::NavGeometrySource>(
            nj.value("geometry_source", static_cast<int>(nb.geometrySource)));
        nb.useBounds = nj.value("use_bounds", nb.useBounds);
        if (nj.contains("bounds_center") && nj["bounds_center"].is_array() && nj["bounds_center"].size() == 3) {
            nb.boundsCenter = {nj["bounds_center"][0].get<float>(),
                               nj["bounds_center"][1].get<float>(),
                               nj["bounds_center"][2].get<float>()};
        }
        if (nj.contains("bounds_size") && nj["bounds_size"].is_array() && nj["bounds_size"].size() == 3) {
            nb.boundsSize = {nj["bounds_size"][0].get<float>(),
                             nj["bounds_size"][1].get<float>(),
                             nj["bounds_size"][2].get<float>()};
        }
    }

    if (root.contains("action_lists") && root["action_lists"].is_array()) {
        for (const auto& jal : root["action_lists"]) {
            ActionList al;
            al.id = jal.value("id", 0u);
            al.name = jal.value("name", "Action List");
            if (jal.contains("steps") && jal["steps"].is_array()) {
                for (const auto& js : jal["steps"]) {
                    ActionStep st;
                    st.type = static_cast<ActionType>(js.value("type", 0));
                    st.waitTimeSec = js.value("wait_time_sec", 0.0f);
                    st.text = js.value("text", "");
                    st.subText = js.value("sub_text", "");
                    st.markerId = js.value("marker_id", "");
                    st.markerLabel = js.value("marker_label", "OBJ");
                    st.markerKind = static_cast<uint8_t>(js.value("marker_kind", 1));
                    st.targetEntityId = js.value("target_entity_id", 0u);
                    if (js.contains("target_position") && js["target_position"].is_array() && js["target_position"].size() == 3) {
                        st.targetPosition = {js["target_position"][0].get<float>(),
                                             js["target_position"][1].get<float>(),
                                             js["target_position"][2].get<float>()};
                    }
                    st.aiEntityId = js.value("ai_entity_id", 0u);
                    st.aiFilterTeam = static_cast<uint8_t>(js.value("ai_filter_team", 0));
                    st.onlyIfNotEngaged = js.value("only_if_not_engaged", true);
                    st.unlockLevelEnd = js.value("unlock_level_end", true);
                    st.durationSec = js.value("duration_sec", 4.0f);
                    if (js.contains("door_offset") && js["door_offset"].is_array() && js["door_offset"].size() == 3) {
                        st.doorOffset = {js["door_offset"][0].get<float>(),
                                         js["door_offset"][1].get<float>(),
                                         js["door_offset"][2].get<float>()};
                    }
                    if (js.contains("door_rot_deg") && js["door_rot_deg"].is_array() && js["door_rot_deg"].size() == 3) {
                        st.doorRotDeg = {js["door_rot_deg"][0].get<float>(),
                                         js["door_rot_deg"][1].get<float>(),
                                         js["door_rot_deg"][2].get<float>()};
                    }
                    st.doorOpen = js.value("door_open", true);
                    st.disableColliderWhenOpen = js.value("disable_collider_when_open", true);
                    st.speakerName = js.value("speaker_name", "OVERWATCH");
                    st.audioClipPath = js.value("audio_clip_path", "");
                    st.cutsceneId = js.value("cutscene_id", 0u);
                    st.waveIndex = js.value("wave_index", -1);
                    al.steps.push_back(std::move(st));
                }
            }
            if (al.id != 0) {
                lvl.actionLists.push_back(std::move(al));
            }
        }
    }

    if (root.contains("cutscenes") && root["cutscenes"].is_array()) {
        for (const auto& jcs : root["cutscenes"]) {
            CutsceneSequence cs;
            cs.id = jcs.value("id", 0u);
            cs.name = jcs.value("name", "Cutscene");
            cs.playOnLevelStart = jcs.value("play_on_level_start", false);
            cs.skippable = jcs.value("skippable", true);
            cs.letterbox = jcs.value("letterbox", true);
            cs.fadeInOut = jcs.value("fade_in_out", true);
            if (jcs.contains("keyframes") && jcs["keyframes"].is_array()) {
                for (const auto& jk : jcs["keyframes"]) {
                    CutsceneKeyframe kf;
                    kf.timeSec = jk.value("time_sec", 0.0f);
                    if (jk.contains("position") && jk["position"].is_array() && jk["position"].size() == 3) {
                        kf.position = {jk["position"][0].get<float>(), jk["position"][1].get<float>(), jk["position"][2].get<float>()};
                    }
                    if (jk.contains("look_at") && jk["look_at"].is_array() && jk["look_at"].size() == 3) {
                        kf.lookAt = {jk["look_at"][0].get<float>(), jk["look_at"][1].get<float>(), jk["look_at"][2].get<float>()};
                    }
                    kf.fovDeg = jk.value("fov_deg", 60.0f);
                    kf.speaker = jk.value("speaker", "");
                    kf.subtitle = jk.value("subtitle", "");
                    kf.audioClipPath = jk.value("audio_clip_path", "");
                    cs.keyframes.push_back(std::move(kf));
                }
            }
            if (cs.id != 0) {
                lvl.cutscenes.push_back(std::move(cs));
            }
        }
    }

    if (root.contains("external_lightmap_files") && root["external_lightmap_files"].is_array()) {
        lvl.externalLightmapFiles.clear();
        for (const auto& ef : root["external_lightmap_files"]) {
            if (ef.is_string()) lvl.externalLightmapFiles.push_back(ef.get<std::string>());
        }
    }
    lvl.uv2CacheFile = root.value("uv2_cache_file", "");
    if (lvl.uv2CacheFile.empty()) {
        namespace fs = std::filesystem;
        const fs::path p(path);
        const fs::path levelDir = p.has_parent_path() ? p.parent_path() : fs::path(".");
        const std::string stem = p.stem().string();
        const std::string relUv2 = "Lightmaps/" + stem + "_uv2.bin";
        std::error_code ec;
        if (fs::exists(levelDir / relUv2, ec)) {
            lvl.uv2CacheFile = relUv2;
        }
    }
    if (root.contains("game_mode") && root["game_mode"].is_object()) {
        const auto& gm = root["game_mode"];
        lvl.gameMode.type = gameplay::ParseGameModeType(gm.value("type", "FiringRange"));
        lvl.gameMode.scoreLimit = gm.value("score_limit", lvl.gameMode.scoreLimit);
        lvl.gameMode.timeLimitSec = gm.value("time_limit_sec", lvl.gameMode.timeLimitSec);
        lvl.gameMode.totalWaves = gm.value("total_waves", lvl.gameMode.totalWaves);
        lvl.gameMode.intermissionSec = gm.value("intermission_sec", lvl.gameMode.intermissionSec);
    }
    if (root.contains("light_probes_file") && root["light_probes_file"].is_string()) {
        namespace fs = std::filesystem;
        const fs::path levelDir = fs::path(path).has_parent_path() ? fs::path(path).parent_path() : fs::path(".");
        const fs::path fullProbe = levelDir / root["light_probes_file"].get<std::string>();
        std::ifstream pis(fullProbe, std::ios::binary);
        uint32_t pMagic = 0, pVer = 0;
        int32_t cx = 0, cy = 0, cz = 0;
        if (pis.is_open() && ReadPod(pis, pMagic) && ReadPod(pis, pVer) && pMagic == 0x4252504Cu && pVer == 1u &&
            ReadPod(pis, lvl.lightProbes.boundsMin) && ReadPod(pis, lvl.lightProbes.boundsMax) &&
            ReadPod(pis, cx) && ReadPod(pis, cy) && ReadPod(pis, cz) &&
            cx > 0 && cy > 0 && cz > 0 && static_cast<uint64_t>(cx) * cy * cz <= 262144u) {
            lvl.lightProbes.countX = cx;
            lvl.lightProbes.countY = cy;
            lvl.lightProbes.countZ = cz;
            lvl.lightProbes.probes.resize(static_cast<size_t>(cx) * static_cast<size_t>(cy) * static_cast<size_t>(cz));
            bool ok = true;
            for (auto& pr : lvl.lightProbes.probes) {
                for (int f = 0; f < 6; ++f) {
                    if (!ReadPod(pis, pr.faces[f])) { ok = false; break; }
                }
                if (!ok || !ReadPod(pis, pr.skyVisibility)) { ok = false; break; }
            }
            if (!ok) lvl.lightProbes = {};
        }
    }
    {
        namespace fs = std::filesystem;
        const fs::path levelDir = fs::path(path).has_parent_path() ? fs::path(path).parent_path() : fs::path(".");
        fs::path fullNav;
        if (root.contains("navmesh_file") && root["navmesh_file"].is_string()) {
            fullNav = levelDir / root["navmesh_file"].get<std::string>();
        } else {
            const fs::path fallbackNav = levelDir / "NavMesh" / (fs::path(path).stem().string() + ".navbin");
            std::error_code ec;
            if (fs::exists(fallbackNav, ec)) {
                fullNav = fallbackNav;
            }
        }
        if (!fullNav.empty()) {
            std::ifstream nis(fullNav, std::ios::binary | std::ios::ate);
            if (nis.is_open()) {
                const std::streamsize sz = nis.tellg();
                if (sz > 0 && sz <= 32 * 1024 * 1024) {
                    nis.seekg(0, std::ios::beg);
                    lvl.packedNavMesh.resize(static_cast<size_t>(sz));
                    if (!nis.read(reinterpret_cast<char*>(lvl.packedNavMesh.data()), sz)) {
                        lvl.packedNavMesh.clear();
                    }
                }
            }
        }
    }

    outLevel.name = std::move(lvl.name);
    outLevel.environment = std::move(lvl.environment);
    outLevel.lightmapBounds = lvl.lightmapBounds;
    outLevel.bakedLightmapSize = lvl.bakedLightmapSize;
    outLevel.bakedLightmapRGBA = std::move(lvl.bakedLightmapRGBA);
    outLevel.bakedLightmapPages = std::move(lvl.bakedLightmapPages);
    outLevel.externalLightmapFiles = std::move(lvl.externalLightmapFiles);
    outLevel.uv2CacheFile = std::move(lvl.uv2CacheFile);
    outLevel.lightmapBakeSettings = lvl.lightmapBakeSettings;
    outLevel.lightProbeBakeSettings = lvl.lightProbeBakeSettings;
    outLevel.navBakeSettings = lvl.navBakeSettings;
    outLevel.lightProbes = std::move(lvl.lightProbes);
    outLevel.packedNavMesh = std::move(lvl.packedNavMesh);
    outLevel.gameMode = lvl.gameMode;
    outLevel.actionLists = std::move(lvl.actionLists);
    outLevel.cutscenes = std::move(lvl.cutscenes);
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
        WritePod(os, static_cast<uint8_t>(e.lightKind));
        WritePod(os, static_cast<uint8_t>(e.lightMode));
        WritePod(os, e.lightColor);
        WritePod(os, e.lightIntensity);
        WritePod(os, e.lightRange);
        WritePod(os, e.lightSpotInnerDeg);
        WritePod(os, e.lightSpotOuterDeg);
        WritePod(os, e.lightFlickerAmplitude);
        WritePod(os, e.lightFlickerSpeed);
        WritePod(os, e.lightmapScaleOffset);
        WritePod(os, static_cast<int32_t>(e.lightmapIndex));
        const uint32_t matSlotCount = static_cast<uint32_t>(e.materialSlotOverrides.size());
        WritePod(os, matSlotCount);
        for (const auto& mp : e.materialSlotOverrides) {
            WriteString(os, mp);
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
        WritePod(os, w.viewmodel.idleRange);
        WritePod(os, w.viewmodel.fireRange);
        WritePod(os, w.viewmodel.reloadRange);
        WritePod(os, w.viewmodel.equipRange);
        // v21: Weapon & Hands multi-material overrides + child attach sockets
        WritePod(os, static_cast<uint32_t>(w.viewmodel.materialSlotOverrides.size()));
        for (const auto& s : w.viewmodel.materialSlotOverrides) WriteString(os, s);
        WriteString(os, w.viewmodel.handsModelPath);
        WriteString(os, w.viewmodel.handsTextureDir);
        WriteString(os, w.viewmodel.handsMaterialPath);
        WritePod(os, static_cast<uint32_t>(w.viewmodel.handsMaterialSlotOverrides.size()));
        for (const auto& s : w.viewmodel.handsMaterialSlotOverrides) WriteString(os, s);
        WritePod(os, w.viewmodel.handsOffset);
        WritePod(os, w.viewmodel.handsRotationDeg);
        WritePod(os, w.viewmodel.handsScale);
        WritePod(os, w.viewmodel.bulletSpawnOffset);
        WritePod(os, w.viewmodel.shellEjectOffset);
        WritePod(os, w.viewmodel.shellEjectDir);
        WritePod(os, w.viewmodel.scopeAimOffset);
        WritePod(os, static_cast<uint32_t>(w.viewmodel.childSockets.size()));
        for (const auto& sock : w.viewmodel.childSockets) {
            WriteString(os, sock.name);
            WritePod(os, sock.position);
            WritePod(os, sock.rotationDeg);
            WritePod(os, sock.scale);
            WriteString(os, sock.modelPath);
            WriteString(os, sock.materialPath);
            WritePod(os, static_cast<uint8_t>(sock.visible ? 1 : 0));
        }
        // v41: ADS recoil suppression multiplier + Run/Crouch viewmodel pose offsets & rotations
        WritePod(os, w.recoil.adsRecoilMultiplier);
        WritePod(os, w.viewmodel.runOffset);
        WritePod(os, w.viewmodel.runRotationDeg);
        WritePod(os, w.viewmodel.crouchOffset);
        WritePod(os, w.viewmodel.crouchRotationDeg);
        // v42: Separate weapon charge clip for empty reloads
        WritePod(os, static_cast<int32_t>(w.viewmodel.chargeClipIndex));
        WritePod(os, w.viewmodel.chargeRange);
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
                level.environment.sunDirection,
                level.environment.sunColor * std::max(level.environment.sunIntensity, 0.0f),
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

    // v19: Multi-page baked lightmap PNGs (lossless, compact)
    const uint32_t pageCount = includeLightmap ? static_cast<uint32_t>(level.bakedLightmapPages.size()) : 0u;
    WritePod(os, pageCount);
    for (uint32_t pi = 0; pi < pageCount; ++pi) {
        const auto& pg = level.bakedLightmapPages[pi];
        std::vector<uint8_t> pngBytes;
        if (pg.size > 0 && pg.rgbaPixels.size() >= static_cast<size_t>(pg.size) * static_cast<size_t>(pg.size) * 4u) {
            stbi_write_png_to_func(StbiWriteToVec, &pngBytes,
                                   static_cast<int>(pg.size), static_cast<int>(pg.size), 4,
                                   pg.rgbaPixels.data(), static_cast<int>(pg.size) * 4);
        }
        WritePod(os, pg.size);
        const uint32_t pngLen = static_cast<uint32_t>(pngBytes.size());
        WritePod(os, pngLen);
        if (pngLen > 0) {
            os.write(reinterpret_cast<const char*>(pngBytes.data()), pngLen);
        }
    }

    // v22: Scene Environment, Skybox, IBL & Fog settings
    {
        const auto& env = level.environment;
        WritePod(os, static_cast<uint8_t>(env.skyMode));
        WriteString(os, env.skyboxPath);
        WritePod(os, env.skyZenithColor);
        WritePod(os, env.skyHorizonColor);
        WritePod(os, env.groundColor);
        WritePod(os, env.sunDirection);
        WritePod(os, env.sunColor);
        WritePod(os, env.sunIntensity);
        WritePod(os, env.ambientIntensity);
        WritePod(os, env.reflectionIntensity);
        WritePod(os, env.skyExposure);
        WritePod(os, env.skyRotationDeg);
        WritePod(os, static_cast<uint8_t>(env.fogEnabled ? 1 : 0));
        WritePod(os, env.fogColor);
        WritePod(os, env.fogStart);
        WritePod(os, env.fogEnd);
    }

    // v23: 3D Light Probe Grid (6-face Ambient Cube + skyVisibility)
    {
        const bool validProbes = level.lightProbes.IsValid();
        WritePod(os, static_cast<uint8_t>(validProbes ? 1 : 0));
        if (validProbes) {
            WritePod(os, level.lightProbes.boundsMin);
            WritePod(os, level.lightProbes.boundsMax);
            WritePod(os, static_cast<int32_t>(level.lightProbes.countX));
            WritePod(os, static_cast<int32_t>(level.lightProbes.countY));
            WritePod(os, static_cast<int32_t>(level.lightProbes.countZ));
            for (const auto& pr : level.lightProbes.probes) {
                for (int f = 0; f < 6; ++f) WritePod(os, pr.faces[f]);
                WritePod(os, pr.skyVisibility);
            }
        }
    }

    // v24: Per-scene real-time shadow toggle
    WritePod(os, static_cast<uint8_t>(level.environment.realtimeShadows ? 1 : 0));

    // v25: Per-material shadingModel & surfaceType
    for (const auto& [keyPath, m] : level.materials) {
        (void)keyPath;
        WritePod(os, static_cast<uint8_t>(m.shadingModel));
        WritePod(os, m.surfaceType);
    }

    // v26: Per-entity EnemySpawn AI variation + Level GameModeConfig
    for (const LevelEntity& e : level.entities) {
        WritePod(os, static_cast<uint8_t>(e.enemyBehavior));
        WriteString(os, e.enemyVariantId);
    }
    WritePod(os, static_cast<uint8_t>(level.gameMode.type));
    WritePod(os, static_cast<int32_t>(level.gameMode.scoreLimit));
    WritePod(os, level.gameMode.timeLimitSec);
    WritePod(os, static_cast<int32_t>(level.gameMode.totalWaves));
    WritePod(os, level.gameMode.intermissionSec);

    // v27: Per-entity EnemyArchetype & AgentTeam (Hostile vs Friendly Ally)
    for (const LevelEntity& e : level.entities) {
        WritePod(os, static_cast<uint8_t>(e.enemyArchetype));
        WritePod(os, static_cast<uint8_t>(e.agentTeam));
    }

    // v28: Per-entity Objective Zone metadata (Domination capture points)
    for (const LevelEntity& e : level.entities) {
        WritePod(os, static_cast<uint8_t>(e.isObjectiveZone ? 1 : 0));
        WriteString(os, e.objectiveLabel);
    }

    // v29: Per-scene Tonemapping & Color Grading settings
    WritePod(os, static_cast<uint8_t>(level.environment.tonemapEnabled ? 1 : 0));
    WritePod(os, level.environment.tonemapExposure);
    WritePod(os, level.environment.colorSaturation);
    WritePod(os, level.environment.colorTemperature);

    // v30: Action Lists, Interaction Points, Pickup kinds & Trigger bindings
    for (const LevelEntity& e : level.entities) {
        WritePod(os, static_cast<uint8_t>(e.triggerOnce ? 1 : 0));
        WritePod(os, e.actionListId);
        WritePod(os, static_cast<uint8_t>(e.pickupKind));
        WriteString(os, e.interactPrompt);
        WritePod(os, e.interactRadius);
        WritePod(os, e.interactMaxAngleDeg);
        WritePod(os, static_cast<uint8_t>(e.interactOnce ? 1 : 0));
    }
    WritePod(os, static_cast<uint32_t>(level.actionLists.size()));
    for (const ActionList& al : level.actionLists) {
        WritePod(os, al.id);
        WriteString(os, al.name);
        WritePod(os, static_cast<uint32_t>(al.steps.size()));
        for (const ActionStep& st : al.steps) {
            WritePod(os, static_cast<uint8_t>(st.type));
            WritePod(os, st.waitTimeSec);
            WriteString(os, st.text);
            WriteString(os, st.subText);
            WriteString(os, st.markerId);
            WriteString(os, st.markerLabel);
            WritePod(os, st.markerKind);
            WritePod(os, st.targetEntityId);
            WritePod(os, st.targetPosition);
            WritePod(os, st.aiEntityId);
            WritePod(os, st.aiFilterTeam);
            WritePod(os, static_cast<uint8_t>(st.onlyIfNotEngaged ? 1 : 0));
            WritePod(os, static_cast<uint8_t>(st.unlockLevelEnd ? 1 : 0));
            WritePod(os, st.durationSec);
        }
    }

    // v31: Per-entity EnemySpawn SpawnMode settings
    for (const LevelEntity& e : level.entities) {
        WritePod(os, static_cast<uint8_t>(e.spawnMode));
        WritePod(os, e.spawnIntervalSec);
        WritePod(os, static_cast<int32_t>(e.maxSpawnCount));
    }

    // v32: Lightmap UV2 unwrap settings so runtime regenerates identical UV2 charts to baker
    WritePod(os, static_cast<uint8_t>(level.lightmapBakeSettings.autoGenerateUV2 ? 1 : 0));
    WritePod(os, static_cast<uint8_t>(level.lightmapBakeSettings.overlapPolicy));
    WritePod(os, static_cast<int32_t>(level.lightmapBakeSettings.chartPaddingPx));

    // v33: 2-cascade Near/Far realtime shadow distances & resolutions
    WritePod(os, level.environment.shadowNearDistance);
    WritePod(os, level.environment.shadowFarDistance);
    WritePod(os, static_cast<int32_t>(level.environment.shadowNearResolution));
    WritePod(os, static_cast<int32_t>(level.environment.shadowFarResolution));

    // v34: Per-material foliageUnlit flag
    for (const auto& [keyPath, m] : level.materials) {
        (void)keyPath;
        WritePod(os, static_cast<uint8_t>(m.foliageUnlit ? 1 : 0));
    }

    // v35: Per-material foliage UV gradient darkening
    for (const auto& [keyPath, m] : level.materials) {
        (void)keyPath;
        WritePod(os, static_cast<uint8_t>(m.foliageUvGradient ? 1 : 0));
        WritePod(os, m.foliageUvDarkness);
        WritePod(os, static_cast<uint8_t>(m.foliageUvGradientInvert ? 1 : 0));
    }

    // v36: Persist xatlas UV2 packing toggle so runtime matches bake UV2 layout
    WritePod(os, static_cast<uint8_t>(level.lightmapBakeSettings.useXatlas ? 1 : 0));

    // v37: Persist sidecar UV2 mesh cache filename (xatlas / auto-unwrapped charts)
    WriteString(os, level.uv2CacheFile);

    // v38: Campaign Core ActionStep fields (ToggleDoor / PlayRadioComms / SetCheckpoint / WaitForAreaClear)
    for (const ActionList& al : level.actionLists) {
        for (const ActionStep& st : al.steps) {
            WritePod(os, st.doorOffset);
            WritePod(os, st.doorRotDeg);
            WritePod(os, static_cast<uint8_t>(st.doorOpen ? 1 : 0));
            WritePod(os, static_cast<uint8_t>(st.disableColliderWhenOpen ? 1 : 0));
            WriteString(os, st.speakerName);
            WriteString(os, st.audioClipPath);
        }
    }

    // v39: Cutscene System (ActionStep::cutsceneId + LevelData::cutscenes)
    for (const ActionList& al : level.actionLists) {
        for (const ActionStep& st : al.steps) {
            WritePod(os, st.cutsceneId);
        }
    }
    WritePod(os, static_cast<uint32_t>(level.cutscenes.size()));
    for (const CutsceneSequence& cs : level.cutscenes) {
        WritePod(os, cs.id);
        WriteString(os, cs.name);
        WritePod(os, static_cast<uint8_t>(cs.playOnLevelStart ? 1 : 0));
        WritePod(os, static_cast<uint8_t>(cs.skippable ? 1 : 0));
        WritePod(os, static_cast<uint8_t>(cs.letterbox ? 1 : 0));
        WritePod(os, static_cast<uint8_t>(cs.fadeInOut ? 1 : 0));
        WritePod(os, static_cast<uint32_t>(cs.keyframes.size()));
        for (const CutsceneKeyframe& kf : cs.keyframes) {
            WritePod(os, kf.timeSec);
            WritePod(os, kf.position);
            WritePod(os, kf.lookAt);
            WritePod(os, kf.fovDeg);
            WriteString(os, kf.speaker);
            WriteString(os, kf.subtitle);
            WriteString(os, kf.audioClipPath);
        }
    }

    // v40: WaveManager entities & ActionStep::waveIndex
    for (const ActionList& al : level.actionLists) {
        for (const ActionStep& st : al.steps) {
            WritePod(os, static_cast<int32_t>(st.waveIndex));
        }
    }
    for (const LevelEntity& e : level.entities) {
        if (e.type != EntityType::WaveManager) continue;
        WritePod(os, static_cast<uint8_t>(e.waveAutoStart ? 1 : 0));
        WritePod(os, static_cast<uint8_t>(e.waveAutoAdvance ? 1 : 0));
        WritePod(os, e.waveAllCompleteActionListId);
        WritePod(os, static_cast<uint32_t>(e.waves.size()));
        for (const EnemyWaveDef& w : e.waves) {
            WriteString(os, w.name);
            WritePod(os, static_cast<int32_t>(w.totalEnemyCount));
            WritePod(os, static_cast<int32_t>(w.maxConcurrent));
            WritePod(os, w.spawnIntervalSec);
            WritePod(os, w.delayBeforeStartSec);
            WritePod(os, w.onWaveStartActionListId);
            WritePod(os, w.onWaveEndActionListId);
            WritePod(os, static_cast<uint32_t>(w.spawnPointIds.size()));
            for (uint32_t sid : w.spawnPointIds) {
                WritePod(os, sid);
            }
        }
    }

    // v43: Per-entity PlayerSpawn PvP team tag (0=Any, 1=Blue, 2=Red)
    for (const LevelEntity& e : level.entities) {
        if (e.type != EntityType::PlayerSpawn) continue;
        WritePod(os, e.spawnTeam);
    }

    FPS_LOG_INFO("Packed binary archive v%u: %s (%u entities, %u weapons, %u materials, %u UI widgets, %u NavMesh bytes)",
                 kBinaryVersion, path.c_str(), entityCount, weaponCount, matCount, uiCount, navBytes);
    return os.good();
}

bool LoadBinaryArchive(const std::string& path, LevelData& outLevel) {
    std::ifstream is;
    std::vector<char> ioBuf(1024u * 1024u);
    is.rdbuf()->pubsetbuf(ioBuf.data(), static_cast<std::streamsize>(ioBuf.size()));
    is.open(path, std::ios::binary);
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
        if (version >= 16u) {
            uint8_t lKind = 0;
            uint8_t lMode = 0;
            if (!ReadPod(is, lKind) ||
                !ReadPod(is, lMode) ||
                !ReadPod(is, e.lightColor) ||
                !ReadPod(is, e.lightIntensity) ||
                !ReadPod(is, e.lightRange) ||
                !ReadPod(is, e.lightSpotInnerDeg) ||
                !ReadPod(is, e.lightSpotOuterDeg) ||
                !ReadPod(is, e.lightFlickerAmplitude) ||
                !ReadPod(is, e.lightFlickerSpeed)) {
                return false;
            }
            e.lightKind = static_cast<LightKind>(lKind);
            e.lightMode = static_cast<LightBakeMode>(lMode);
        }
        if (version >= 17u) {
            if (!ReadPod(is, e.lightmapScaleOffset)) {
                return false;
            }
        }
        if (version >= 18u) {
            int32_t lmIdx = 0;
            if (!ReadPod(is, lmIdx)) {
                return false;
            }
            e.lightmapIndex = lmIdx;
        }
        if (version >= 20u) {
            uint32_t matSlotCount = 0;
            if (!ReadPod(is, matSlotCount) || matSlotCount > 4096u) {
                return false;
            }
            e.materialSlotOverrides.resize(matSlotCount);
            for (uint32_t mi = 0; mi < matSlotCount; ++mi) {
                if (!ReadString(is, e.materialSlotOverrides[mi])) {
                    return false;
                }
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
            if (version >= 15u) {
                if (!ReadPod(is, w.viewmodel.idleRange) ||
                    !ReadPod(is, w.viewmodel.fireRange) ||
                    !ReadPod(is, w.viewmodel.reloadRange) ||
                    !ReadPod(is, w.viewmodel.equipRange)) {
                    return false;
                }
            }
            if (version >= 21u) {
                uint32_t matOvCount = 0;
                if (!ReadPod(is, matOvCount) || matOvCount > 256u) return false;
                w.viewmodel.materialSlotOverrides.resize(matOvCount);
                for (uint32_t mi = 0; mi < matOvCount; ++mi) {
                    if (!ReadString(is, w.viewmodel.materialSlotOverrides[mi])) return false;
                }
                if (!ReadString(is, w.viewmodel.handsModelPath) ||
                    !ReadString(is, w.viewmodel.handsTextureDir) ||
                    !ReadString(is, w.viewmodel.handsMaterialPath)) {
                    return false;
                }
                uint32_t hMatOvCount = 0;
                if (!ReadPod(is, hMatOvCount) || hMatOvCount > 256u) return false;
                w.viewmodel.handsMaterialSlotOverrides.resize(hMatOvCount);
                for (uint32_t mi = 0; mi < hMatOvCount; ++mi) {
                    if (!ReadString(is, w.viewmodel.handsMaterialSlotOverrides[mi])) return false;
                }
                if (!ReadPod(is, w.viewmodel.handsOffset) ||
                    !ReadPod(is, w.viewmodel.handsRotationDeg) ||
                    !ReadPod(is, w.viewmodel.handsScale) ||
                    !ReadPod(is, w.viewmodel.bulletSpawnOffset) ||
                    !ReadPod(is, w.viewmodel.shellEjectOffset) ||
                    !ReadPod(is, w.viewmodel.shellEjectDir) ||
                    !ReadPod(is, w.viewmodel.scopeAimOffset)) {
                    return false;
                }
                uint32_t sockCount = 0;
                if (!ReadPod(is, sockCount) || sockCount > 64u) return false;
                w.viewmodel.childSockets.reserve(sockCount);
                for (uint32_t si = 0; si < sockCount; ++si) {
                    shooting::WeaponChildSocket sock{};
                    uint8_t vis = 1;
                    if (!ReadString(is, sock.name) ||
                        !ReadPod(is, sock.position) ||
                        !ReadPod(is, sock.rotationDeg) ||
                        !ReadPod(is, sock.scale) ||
                        !ReadString(is, sock.modelPath) ||
                        !ReadString(is, sock.materialPath) ||
                        !ReadPod(is, vis)) {
                        return false;
                    }
                    sock.visible = (vis != 0);
                    w.viewmodel.childSockets.push_back(std::move(sock));
                }
            }
            if (version >= 41u) {
                if (!ReadPod(is, w.recoil.adsRecoilMultiplier) ||
                    !ReadPod(is, w.viewmodel.runOffset) ||
                    !ReadPod(is, w.viewmodel.runRotationDeg) ||
                    !ReadPod(is, w.viewmodel.crouchOffset) ||
                    !ReadPod(is, w.viewmodel.crouchRotationDeg)) {
                    return false;
                }
            }
            if (version >= 42u) {
                int32_t chgC = -1;
                if (!ReadPod(is, chgC) || !ReadPod(is, w.viewmodel.chargeRange)) {
                    return false;
                }
                w.viewmodel.chargeClipIndex = chgC;
            }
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

    if (version >= 19u) {
        uint32_t pageCount = 0;
        if (!ReadPod(is, pageCount) || pageCount > 32u) {
            return false;
        }
        lvl.bakedLightmapPages.reserve(pageCount);
        for (uint32_t pi = 0; pi < pageCount; ++pi) {
            uint32_t pgSize = 0;
            uint32_t pngLen = 0;
            if (!ReadPod(is, pgSize) || !ReadPod(is, pngLen) || pngLen > 64u * 1024u * 1024u) {
                return false;
            }
            std::vector<uint8_t> pngBytes(pngLen);
            if (pngLen > 0 && !is.read(reinterpret_cast<char*>(pngBytes.data()), pngLen)) {
                return false;
            }
            if (pngLen > 0) {
                int w = 0, h = 0, ch = 0;
                stbi_set_flip_vertically_on_load(0);
                unsigned char* pixels = stbi_load_from_memory(pngBytes.data(), static_cast<int>(pngLen), &w, &h, &ch, 4);
                if (pixels && w > 0 && h > 0) {
                    LevelData::BakedLightmapPage pg;
                    pg.size = static_cast<uint32_t>(w);
                    pg.rgbaPixels.assign(pixels, pixels + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
                    lvl.bakedLightmapPages.push_back(std::move(pg));
                    stbi_image_free(pixels);
                }
            }
        }
        if (!lvl.bakedLightmapPages.empty()) {
            lvl.bakedLightmapSize = lvl.bakedLightmapPages[0].size;
            lvl.bakedLightmapRGBA = lvl.bakedLightmapPages[0].rgbaPixels;
        }
    }

    if (version >= 22u) {
        auto& env = lvl.environment;
        uint8_t skyModeVal = 0;
        uint8_t fogVal = 0;
        if (!ReadPod(is, skyModeVal) ||
            !ReadString(is, env.skyboxPath) ||
            !ReadPod(is, env.skyZenithColor) ||
            !ReadPod(is, env.skyHorizonColor) ||
            !ReadPod(is, env.groundColor) ||
            !ReadPod(is, env.sunDirection) ||
            !ReadPod(is, env.sunColor) ||
            !ReadPod(is, env.sunIntensity) ||
            !ReadPod(is, env.ambientIntensity) ||
            !ReadPod(is, env.reflectionIntensity) ||
            !ReadPod(is, env.skyExposure) ||
            !ReadPod(is, env.skyRotationDeg) ||
            !ReadPod(is, fogVal) ||
            !ReadPod(is, env.fogColor) ||
            !ReadPod(is, env.fogStart) ||
            !ReadPod(is, env.fogEnd)) {
            return false;
        }
        env.skyMode = static_cast<SkyMode>(skyModeVal);
        env.fogEnabled = (fogVal != 0);
    }

    if (version >= 23u) {
        uint8_t hasProbes = 0;
        if (!ReadPod(is, hasProbes)) return false;
        if (hasProbes != 0) {
            int32_t cx = 0, cy = 0, cz = 0;
            if (!ReadPod(is, lvl.lightProbes.boundsMin) ||
                !ReadPod(is, lvl.lightProbes.boundsMax) ||
                !ReadPod(is, cx) || !ReadPod(is, cy) || !ReadPod(is, cz) ||
                cx <= 0 || cy <= 0 || cz <= 0 ||
                static_cast<uint64_t>(cx) * cy * cz > 262144u) {
                return false;
            }
            lvl.lightProbes.countX = cx;
            lvl.lightProbes.countY = cy;
            lvl.lightProbes.countZ = cz;
            lvl.lightProbes.probes.resize(static_cast<size_t>(cx) * static_cast<size_t>(cy) * static_cast<size_t>(cz));
            for (auto& pr : lvl.lightProbes.probes) {
                for (int f = 0; f < 6; ++f) {
                    if (!ReadPod(is, pr.faces[f])) return false;
                }
                if (!ReadPod(is, pr.skyVisibility)) return false;
            }
        }
    }

    if (version >= 24u) {
        uint8_t rtShadows = 1;
        if (!ReadPod(is, rtShadows)) return false;
        lvl.environment.realtimeShadows = (rtShadows != 0);
    }

    if (version >= 25u) {
        for (auto& [keyPath, m] : lvl.materials) {
            (void)keyPath;
            uint8_t smVal = 0;
            if (!ReadPod(is, smVal) || !ReadPod(is, m.surfaceType)) return false;
            m.shadingModel = static_cast<renderer::ShadingModel>(smVal);
        }
    }

    if (version >= 26u) {
        for (LevelEntity& e : lvl.entities) {
            uint8_t beh = 0;
            if (!ReadPod(is, beh) || !ReadString(is, e.enemyVariantId)) return false;
            e.enemyBehavior = static_cast<EnemyBehaviorType>(beh);
        }
        uint8_t gmType = 0;
        int32_t gmScore = 10;
        float gmTime = 300.0f;
        int32_t gmWaves = 5;
        float gmInter = 3.5f;
        if (!ReadPod(is, gmType) || !ReadPod(is, gmScore) || !ReadPod(is, gmTime) ||
            !ReadPod(is, gmWaves) || !ReadPod(is, gmInter)) return false;
        lvl.gameMode.type = static_cast<gameplay::GameModeType>(gmType);
        lvl.gameMode.scoreLimit = gmScore;
        lvl.gameMode.timeLimitSec = gmTime;
        lvl.gameMode.totalWaves = gmWaves;
        lvl.gameMode.intermissionSec = gmInter;
    }

    if (version >= 27u) {
        for (LevelEntity& e : lvl.entities) {
            uint8_t arch = 0;
            uint8_t team = 0;
            if (!ReadPod(is, arch) || !ReadPod(is, team)) return false;
            e.enemyArchetype = static_cast<EnemyArchetype>(arch);
            e.agentTeam = static_cast<AgentTeam>(team);
        }
    }

    if (version >= 28u) {
        for (LevelEntity& e : lvl.entities) {
            uint8_t isObj = 0;
            if (!ReadPod(is, isObj) || !ReadString(is, e.objectiveLabel)) return false;
            e.isObjectiveZone = (isObj != 0);
        }
    }

    if (version >= 29u) {
        uint8_t tmEnabled = 1;
        if (!ReadPod(is, tmEnabled) ||
            !ReadPod(is, lvl.environment.tonemapExposure) ||
            !ReadPod(is, lvl.environment.colorSaturation) ||
            !ReadPod(is, lvl.environment.colorTemperature)) {
            return false;
        }
        lvl.environment.tonemapEnabled = (tmEnabled != 0);
    }

    if (version >= 30u) {
        for (LevelEntity& e : lvl.entities) {
            uint8_t trigOnce = 1, pkKind = 0, interOnce = 1;
            if (!ReadPod(is, trigOnce) ||
                !ReadPod(is, e.actionListId) ||
                !ReadPod(is, pkKind) ||
                !ReadString(is, e.interactPrompt) ||
                !ReadPod(is, e.interactRadius) ||
                !ReadPod(is, e.interactMaxAngleDeg) ||
                !ReadPod(is, interOnce)) {
                return false;
            }
            e.triggerOnce = (trigOnce != 0);
            e.pickupKind = static_cast<PickupType>(pkKind);
            e.interactOnce = (interOnce != 0);
        }
        uint32_t alCount = 0;
        if (!ReadPod(is, alCount) || alCount > 4096u) return false;
        lvl.actionLists.reserve(alCount);
        for (uint32_t i = 0; i < alCount; ++i) {
            ActionList al;
            uint32_t stepCount = 0;
            if (!ReadPod(is, al.id) || !ReadString(is, al.name) || !ReadPod(is, stepCount) || stepCount > 4096u) {
                return false;
            }
            al.steps.reserve(stepCount);
            for (uint32_t s = 0; s < stepCount; ++s) {
                ActionStep st;
                uint8_t typeVal = 0, onlyNotEng = 1, unlockEnd = 1;
                if (!ReadPod(is, typeVal) ||
                    !ReadPod(is, st.waitTimeSec) ||
                    !ReadString(is, st.text) ||
                    !ReadString(is, st.subText) ||
                    !ReadString(is, st.markerId) ||
                    !ReadString(is, st.markerLabel) ||
                    !ReadPod(is, st.markerKind) ||
                    !ReadPod(is, st.targetEntityId) ||
                    !ReadPod(is, st.targetPosition) ||
                    !ReadPod(is, st.aiEntityId) ||
                    !ReadPod(is, st.aiFilterTeam) ||
                    !ReadPod(is, onlyNotEng) ||
                    !ReadPod(is, unlockEnd) ||
                    !ReadPod(is, st.durationSec)) {
                    return false;
                }
                st.type = static_cast<ActionType>(typeVal);
                st.onlyIfNotEngaged = (onlyNotEng != 0);
                st.unlockLevelEnd = (unlockEnd != 0);
                al.steps.push_back(std::move(st));
            }
            lvl.actionLists.push_back(std::move(al));
        }
    }

    if (version >= 31u) {
        for (LevelEntity& e : lvl.entities) {
            uint8_t smVal = 0;
            int32_t maxSc = 0;
            if (!ReadPod(is, smVal) || !ReadPod(is, e.spawnIntervalSec) || !ReadPod(is, maxSc)) {
                return false;
            }
            e.spawnMode = static_cast<SpawnMode>(smVal);
            e.maxSpawnCount = maxSc;
        }
    }

    if (version >= 32u) {
        uint8_t autoUv2 = 1;
        uint8_t ovPolicy = 0;
        int32_t padPx = 2;
        if (!ReadPod(is, autoUv2) || !ReadPod(is, ovPolicy) || !ReadPod(is, padPx)) {
            return false;
        }
        lvl.lightmapBakeSettings.autoGenerateUV2 = (autoUv2 != 0);
        lvl.lightmapBakeSettings.overlapPolicy = static_cast<renderer::OverlapUVPolicy>(ovPolicy);
        lvl.lightmapBakeSettings.chartPaddingPx = padPx;
    }

    if (version >= 33u) {
        int32_t nearRes = 2048, farRes = 1024;
        if (!ReadPod(is, lvl.environment.shadowNearDistance) ||
            !ReadPod(is, lvl.environment.shadowFarDistance) ||
            !ReadPod(is, nearRes) ||
            !ReadPod(is, farRes)) {
            return false;
        }
        lvl.environment.shadowNearResolution = nearRes;
        lvl.environment.shadowFarResolution = farRes;
    }

    if (version >= 34u) {
        for (auto& [keyPath, m] : lvl.materials) {
            (void)keyPath;
            uint8_t folUnlit = 0;
            if (!ReadPod(is, folUnlit)) return false;
            m.foliageUnlit = (folUnlit != 0);
        }
    }

    if (version >= 35u) {
        for (auto& [keyPath, m] : lvl.materials) {
            (void)keyPath;
            uint8_t gradEn = 0, gradInv = 0;
            if (!ReadPod(is, gradEn) || !ReadPod(is, m.foliageUvDarkness) || !ReadPod(is, gradInv)) {
                return false;
            }
            m.foliageUvGradient = (gradEn != 0);
            m.foliageUvGradientInvert = (gradInv != 0);
        }
    }

    if (version >= 36u) {
        uint8_t useXa = 0;
        if (!ReadPod(is, useXa)) return false;
        lvl.lightmapBakeSettings.useXatlas = (useXa != 0);
    }

    if (version >= 37u) {
        if (!ReadString(is, lvl.uv2CacheFile)) return false;
    }

    if (version >= 38u) {
        for (ActionList& al : lvl.actionLists) {
            for (ActionStep& st : al.steps) {
                uint8_t dOpen = 1, dDisCol = 1;
                if (!ReadPod(is, st.doorOffset) ||
                    !ReadPod(is, st.doorRotDeg) ||
                    !ReadPod(is, dOpen) ||
                    !ReadPod(is, dDisCol) ||
                    !ReadString(is, st.speakerName) ||
                    !ReadString(is, st.audioClipPath)) {
                    return false;
                }
                st.doorOpen = (dOpen != 0);
                st.disableColliderWhenOpen = (dDisCol != 0);
            }
        }
    }

    if (version >= 39u) {
        for (ActionList& al : lvl.actionLists) {
            for (ActionStep& st : al.steps) {
                if (!ReadPod(is, st.cutsceneId)) return false;
            }
        }
        uint32_t csCount = 0;
        if (!ReadPod(is, csCount) || csCount > 256u) return false;
        lvl.cutscenes.reserve(csCount);
        for (uint32_t ci = 0; ci < csCount; ++ci) {
            CutsceneSequence cs;
            uint8_t onStart = 0, skip = 1, lbox = 1, fade = 1;
            uint32_t kfCount = 0;
            if (!ReadPod(is, cs.id) || !ReadString(is, cs.name) ||
                !ReadPod(is, onStart) || !ReadPod(is, skip) ||
                !ReadPod(is, lbox) || !ReadPod(is, fade) ||
                !ReadPod(is, kfCount) || kfCount > 1024u) {
                return false;
            }
            cs.playOnLevelStart = (onStart != 0);
            cs.skippable = (skip != 0);
            cs.letterbox = (lbox != 0);
            cs.fadeInOut = (fade != 0);
            cs.keyframes.reserve(kfCount);
            for (uint32_t ki = 0; ki < kfCount; ++ki) {
                CutsceneKeyframe kf;
                if (!ReadPod(is, kf.timeSec) || !ReadPod(is, kf.position) ||
                    !ReadPod(is, kf.lookAt) || !ReadPod(is, kf.fovDeg) ||
                    !ReadString(is, kf.speaker) || !ReadString(is, kf.subtitle) ||
                    !ReadString(is, kf.audioClipPath)) {
                    return false;
                }
                cs.keyframes.push_back(std::move(kf));
            }
            lvl.cutscenes.push_back(std::move(cs));
        }
    }

    if (version >= 40u) {
        for (ActionList& al : lvl.actionLists) {
            for (ActionStep& st : al.steps) {
                int32_t wi = -1;
                if (!ReadPod(is, wi)) return false;
                st.waveIndex = wi;
            }
        }
        for (LevelEntity& e : lvl.entities) {
            if (e.type != EntityType::WaveManager) continue;
            uint8_t autoSt = 0, autoAdv = 1;
            uint32_t wCount = 0;
            if (!ReadPod(is, autoSt) || !ReadPod(is, autoAdv) ||
                !ReadPod(is, e.waveAllCompleteActionListId) ||
                !ReadPod(is, wCount) || wCount > 128u) {
                return false;
            }
            e.waveAutoStart = (autoSt != 0);
            e.waveAutoAdvance = (autoAdv != 0);
            e.waves.reserve(wCount);
            for (uint32_t wi = 0; wi < wCount; ++wi) {
                EnemyWaveDef w;
                int32_t tot = 5, maxC = 3;
                uint32_t spCount = 0;
                if (!ReadString(is, w.name) || !ReadPod(is, tot) || !ReadPod(is, maxC) ||
                    !ReadPod(is, w.spawnIntervalSec) || !ReadPod(is, w.delayBeforeStartSec) ||
                    !ReadPod(is, w.onWaveStartActionListId) || !ReadPod(is, w.onWaveEndActionListId) ||
                    !ReadPod(is, spCount) || spCount > 256u) {
                    return false;
                }
                w.totalEnemyCount = std::max(1, tot);
                w.maxConcurrent = std::max(1, maxC);
                w.spawnPointIds.reserve(spCount);
                for (uint32_t si = 0; si < spCount; ++si) {
                    uint32_t sid = 0;
                    if (!ReadPod(is, sid)) return false;
                    w.spawnPointIds.push_back(sid);
                }
                e.waves.push_back(std::move(w));
            }
        }
    }

    if (version >= 43u) {
        for (LevelEntity& e : lvl.entities) {
            if (e.type != EntityType::PlayerSpawn) continue;
            if (!ReadPod(is, e.spawnTeam)) return false;
        }
    }

    outLevel = std::move(lvl);
    FPS_LOG_INFO("Loaded binary archive v%u: %s (%u entities, %u weapons, %zu PC / %zu Mobile textures)",
                 version, path.c_str(), entityCount, weaponCount,
                 outLevel.packedTexturesPC.size(), outLevel.packedTexturesMobile.size());
    return true;
}

} // namespace fps::scene
