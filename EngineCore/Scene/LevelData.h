#pragma once

#include "Gameplay/GameMode.h"
#include "Navigation/NavMesh.h"
#include "Renderer/CompressedTexture.h"
#include "Renderer/LightmapBaker.h"
#include "Renderer/Material.h"
#include "Shooting/WeaponConfig.h"
#include "UI/UILayout.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace fps::scene {

enum class EntityType : uint8_t {
    StaticMesh       = 0,
    PlayerSpawn      = 1,
    EnemySpawn       = 2,
    CoverNode        = 3,
    AmmoPickup       = 4,
    TriggerVolume    = 5,
    Empty            = 6,
    Light            = 7,
    ExplosiveBarrel  = 8,
    LevelEnd         = 9,
    InteractionPoint = 10,
    WaveManager      = 11
};

inline const char* GetEntityTypeName(EntityType type) {
    switch (type) {
        case EntityType::StaticMesh:       return "StaticMesh";
        case EntityType::PlayerSpawn:      return "PlayerSpawn";
        case EntityType::EnemySpawn:       return "EnemySpawn";
        case EntityType::CoverNode:        return "CoverNode";
        case EntityType::AmmoPickup:       return "AmmoPickup";
        case EntityType::TriggerVolume:    return "TriggerVolume";
        case EntityType::Empty:            return "Empty";
        case EntityType::Light:            return "Light";
        case EntityType::ExplosiveBarrel:  return "ExplosiveBarrel";
        case EntityType::LevelEnd:         return "LevelEnd";
        case EntityType::InteractionPoint: return "InteractionPoint";
        case EntityType::WaveManager:      return "WaveManager";
    }
    return "Unknown";
}

enum class PickupType : uint8_t {
    Supply      = 0, // +Ammo, +1 Grenade, +35 HP, +25 Armor
    Medkit      = 1, // +40 HP
    ArmorPlate  = 2, // +35 Armor
    AmmoBox     = 3, // +Ammo refill
    GrenadePack = 4  // +1 Frag Grenade
};

inline const char* GetPickupTypeName(PickupType p) {
    switch (p) {
        case PickupType::Supply:      return "Supply Crate (All)";
        case PickupType::Medkit:      return "Medkit (+40 HP)";
        case PickupType::ArmorPlate:  return "Armor Plate (+35)";
        case PickupType::AmmoBox:     return "Ammo Box";
        case PickupType::GrenadePack: return "Grenade Pack (+1)";
    }
    return "Supply Crate (All)";
}

enum class SpawnMode : uint8_t {
    OneTime    = 0, // Spawns once when the level starts
    Continuous = 1, // Spawns on start and respawns continuously after interval
    OnEvent    = 2  // Spawns only when triggered by an Action List "Spawn Enemies" step
};

inline const char* GetSpawnModeName(SpawnMode m) {
    switch (m) {
        case SpawnMode::OneTime:    return "One Time";
        case SpawnMode::Continuous: return "Continuous";
        case SpawnMode::OnEvent:    return "On Event (Action List)";
    }
    return "One Time";
}

enum class DifficultyPreset : uint8_t {
    Recruit = 0, // Forgiving: lower enemy damage/accuracy, faster health regen
    Regular = 1, // Balanced default campaign experience
    Veteran = 2  // Brutal: high enemy accuracy/damage, faster bursts, no auto health regen
};

inline const char* GetDifficultyPresetName(DifficultyPreset d) {
    switch (d) {
        case DifficultyPreset::Recruit: return "RECRUIT";
        case DifficultyPreset::Regular: return "REGULAR";
        case DifficultyPreset::Veteran: return "VETERAN";
    }
    return "REGULAR";
}

inline DifficultyPreset ParseDifficultyPreset(const std::string& s) {
    if (s == "Recruit" || s == "RECRUIT" || s == "recruit" || s == "Easy") return DifficultyPreset::Recruit;
    if (s == "Veteran" || s == "VETERAN" || s == "veteran" || s == "Hard") return DifficultyPreset::Veteran;
    return DifficultyPreset::Regular;
}

enum class ActionType : uint8_t {
    ShowObjectiveText     = 0,
    AddObjectiveMarker    = 1,
    RemoveObjectiveMarker = 2,
    ObjectiveComplete     = 3,
    ShowDangerMessage     = 4,
    MoveAiToLocation      = 5,
    SpawnEnemies          = 6,
    WaitForAreaClear      = 7,
    ToggleDoor            = 8,
    PlayRadioComms        = 9,
    SetCheckpoint         = 10,
    PlayCutscene          = 11,
    StartWaveManager      = 12
};

inline const char* GetActionTypeName(ActionType t) {
    switch (t) {
        case ActionType::ShowObjectiveText:     return "Show Objective Text";
        case ActionType::AddObjectiveMarker:    return "Add Objective Marker";
        case ActionType::RemoveObjectiveMarker: return "Remove Objective Marker";
        case ActionType::ObjectiveComplete:     return "Objective Complete";
        case ActionType::ShowDangerMessage:     return "Show Danger Message";
        case ActionType::MoveAiToLocation:      return "Move AI To Location";
        case ActionType::SpawnEnemies:          return "Spawn Enemies";
        case ActionType::WaitForAreaClear:      return "Wait For Area Clear";
        case ActionType::ToggleDoor:            return "Toggle Door / Gate";
        case ActionType::PlayRadioComms:        return "Play Radio Comms";
        case ActionType::SetCheckpoint:         return "Set Checkpoint";
        case ActionType::PlayCutscene:          return "Play Cutscene";
        case ActionType::StartWaveManager:      return "Start Wave Manager";
    }
    return "Unknown";
}

struct ActionStep {
    ActionType type = ActionType::ShowObjectiveText;
    float waitTimeSec = 0.0f;           // Delay before executing this step (in sequence)
    std::string text;                   // Objective title / Danger message / Completion text
    std::string subText;                // Optional objective detail text
    std::string markerId;               // Unique ID for add/remove objective marker
    std::string markerLabel = "OBJ";    // Label shown on 3D waypoint marker
    uint8_t markerKind = 1;             // 0 = Extraction (Green), 1 = Objective (Amber/Cyan), 2 = Target (Red)
    uint32_t targetEntityId = 0;        // Optional entity ID for marker/move destination (0 = use customPos)
    glm::vec3 targetPosition{0.0f};     // Fallback world XYZ if targetEntityId == 0
    uint32_t aiEntityId = 0;            // 0 = all matching team, >0 = specific EnemySpawn entity ID
    uint8_t aiFilterTeam = 0;           // 0 = Hostile, 1 = Friendly, 2 = All (used when aiEntityId == 0)
    bool onlyIfNotEngaged = true;       // Move AI only if it is not currently engaged in combat
    bool unlockLevelEnd = true;         // For ObjectiveComplete: unlock extraction beacon
    float durationSec = 4.0f;           // Banner/radio/door animation duration (0 = persistent for objective text)

    // Pass 1 Campaign Core fields (v38)
    glm::vec3 doorOffset{0.0f, 3.0f, 0.0f};   // ToggleDoor: translation delta when open
    glm::vec3 doorRotDeg{0.0f, 0.0f, 0.0f};   // ToggleDoor: rotation delta (degrees) when open
    bool doorOpen = true;                     // ToggleDoor: true = open, false = close
    bool disableColliderWhenOpen = true;      // ToggleDoor: disable static collider while open
    std::string speakerName = "OVERWATCH";    // PlayRadioComms: radio speaker label
    std::string audioClipPath;                // PlayRadioComms: optional custom audio clip path
    uint32_t cutsceneId = 0;                  // PlayCutscene: ID of CutsceneSequence to play (v39)
    int waveIndex = -1;                       // StartWaveManager: -1 = start/next wave, >= 0 = specific wave index (v40)
};

// Enemy Wave definition inside an EntityType::WaveManager scene object (v40)
struct EnemyWaveDef {
    std::string name = "Wave 1";
    std::vector<uint32_t> spawnPointIds;     // Specific EnemySpawn entity IDs used by this wave
    int totalEnemyCount = 5;                 // Total enemies to spawn across this wave
    int maxConcurrent = 3;                   // Max enemies alive at the same time in this wave
    float spawnIntervalSec = 1.2f;           // Stagger delay between spawns
    float delayBeforeStartSec = 1.0f;        // Delay before first enemy spawns after wave starts
    uint32_t onWaveStartActionListId = 0;    // ActionList fired when wave begins
    uint32_t onWaveEndActionListId = 0;      // ActionList fired when all wave enemies are eliminated
};

struct CutsceneKeyframe {
    float timeSec = 0.0f;
    glm::vec3 position{0.0f, 2.5f, 0.0f};
    glm::vec3 lookAt{0.0f, 1.5f, -6.0f};
    float fovDeg = 60.0f;
    std::string speaker;
    std::string subtitle;
    std::string audioClipPath;
};

struct CutsceneSequence {
    uint32_t id = 0;
    std::string name = "Intro Cutscene";
    bool playOnLevelStart = false;
    bool skippable = true;
    bool letterbox = true;
    bool fadeInOut = true;
    std::vector<CutsceneKeyframe> keyframes;
};

struct ActionList {
    uint32_t id = 0;
    std::string name = "New Action List";
    std::vector<ActionStep> steps;
};

enum class EnemyBehaviorType : uint8_t {
    Cover         = 0, // Sight player -> Take Cover -> Wait -> Peek & Shoot -> Cover loop
    StandAndShoot = 1, // Stationary guard: stands in place, turns & shoots on sight
    Searcher      = 2  // Hunter: pursues & searches player's last known position
};

enum class EnemyArchetype : uint8_t {
    Rifleman = 0, // Balanced assault rifleman
    Rusher   = 1, // Fast close-quarters breacher / shotgunner
    Heavy    = 2, // Armored juggernaut with suppressing fire
    Sniper   = 3  // Long-range marksman with laser-sight telegraph
};

inline const char* GetEnemyArchetypeName(EnemyArchetype a) {
    switch (a) {
        case EnemyArchetype::Rifleman: return "Rifleman";
        case EnemyArchetype::Rusher:   return "Rusher";
        case EnemyArchetype::Heavy:    return "Heavy";
        case EnemyArchetype::Sniper:   return "Sniper";
    }
    return "Rifleman";
}

inline EnemyArchetype ParseEnemyArchetype(const std::string& s) {
    if (s == "Rusher" || s == "rusher" || s == "Shotgunner" || s == "Breacher") return EnemyArchetype::Rusher;
    if (s == "Heavy"  || s == "heavy"  || s == "Juggernaut")                    return EnemyArchetype::Heavy;
    if (s == "Sniper" || s == "sniper" || s == "Marksman")                      return EnemyArchetype::Sniper;
    return EnemyArchetype::Rifleman;
}

enum class AgentTeam : uint8_t {
    Hostile  = 0, // Red team (fights Player & Friendlies)
    Friendly = 1  // Blue team (allied squadmate fighting Hostiles)
};

inline const char* GetAgentTeamName(AgentTeam t) {
    return (t == AgentTeam::Friendly) ? "Friendly" : "Hostile";
}

inline AgentTeam ParseAgentTeam(const std::string& s) {
    if (s == "Friendly" || s == "friendly" || s == "Ally" || s == "Blue") return AgentTeam::Friendly;
    return AgentTeam::Hostile;
}

inline const char* GetEnemyBehaviorName(EnemyBehaviorType b) {
    switch (b) {
        case EnemyBehaviorType::Cover:         return "Cover";
        case EnemyBehaviorType::StandAndShoot: return "StandAndShoot";
        case EnemyBehaviorType::Searcher:      return "Searcher";
    }
    return "Cover";
}

inline EnemyBehaviorType ParseEnemyBehaviorType(const std::string& s) {
    if (s == "StandAndShoot" || s == "stand_and_shoot" || s == "Stationary" || s == "Turret") {
        return EnemyBehaviorType::StandAndShoot;
    }
    if (s == "Searcher" || s == "searcher" || s == "Hunter") {
        return EnemyBehaviorType::Searcher;
    }
    return EnemyBehaviorType::Cover;
}

enum class LightKind : uint8_t {
    Point = 0, // Omnidirectional lamp / fire / torch
    Spot  = 1  // Directional cone streetlamp / floodlight
};

inline const char* GetLightKindName(LightKind kind) {
    switch (kind) {
        case LightKind::Point: return "Point";
        case LightKind::Spot:  return "Spot";
    }
    return "Point";
}

enum class LightBakeMode : uint8_t {
    RealtimePixel = 0, // Full PBR per-pixel lighting (affects baked & dynamic objects)
    Vertex        = 1, // Fast per-vertex lighting (great for mobile & many fill lights)
    BakedOnly     = 2, // Baked into lightmap only (zero runtime GPU cost)
    Mixed         = 3  // Baked into static lightmaps + realtime PBR on viewmodels & dynamic objects
};

inline const char* GetLightBakeModeName(LightBakeMode mode) {
    switch (mode) {
        case LightBakeMode::RealtimePixel: return "Realtime (Per-Pixel)";
        case LightBakeMode::Vertex:        return "Vertex Light (Fast)";
        case LightBakeMode::BakedOnly:     return "Baked Only (Lightmap)";
        case LightBakeMode::Mixed:         return "Mixed (Baked + Dynamic)";
    }
    return "Realtime (Per-Pixel)";
}

enum class ColliderMode : uint8_t {
    Auto          = 0, // Primitive boxes = Box; custom models = COL_/UCX_ nodes if present, else non-skinned LOD0 MeshTriangles
    None          = 1, // Purely visual (no physics collider)
    Box           = 2, // Jolt static box collider (fitted to entity scale or submesh AABB)
    MeshTriangles = 3  // Jolt exact triangle-mesh collider from model submesh geometry
};

inline const char* GetColliderModeName(ColliderMode mode) {
    switch (mode) {
        case ColliderMode::Auto:          return "Auto";
        case ColliderMode::None:          return "None";
        case ColliderMode::Box:           return "Box";
        case ColliderMode::MeshTriangles: return "MeshTriangles";
    }
    return "Auto";
}

struct ModelNodeOverride {
    int nodeIndex = -1;
    bool visible = true;
    glm::vec3 positionOffset{0.0f, 0.0f, 0.0f};
    glm::vec3 rotationOffsetDeg{0.0f, 0.0f, 0.0f};
    glm::vec3 scaleMultiplier{1.0f, 1.0f, 1.0f};
};

struct LevelEntity {
    uint32_t id = 0;
    uint32_t parentId = 0; // 0 = root entity; >0 = child of parentId
    bool enabled = true;   // Toggle visibility & participation in scene
    std::string name = "Entity";
    EntityType type = EntityType::StaticMesh;
    glm::vec3 position{0.0f, 0.0f, 0.0f};
    glm::vec3 rotationDeg{0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f, 1.0f, 1.0f};
    glm::vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    int textureIndex = 0; // 0 = floor, 1 = wall, 2 = accent
    std::string modelPath; // Optional custom .fbx / .gltf / .glb asset path
    std::string modelTexturePath; // Optional textures folder override for imported glTF/FBX
    int modelSubMeshIndex = -1; // -1 = render full model, >= 0 = render only that specific submesh
    int animationClipIndex = 0;
    std::string materialPath; // Optional custom .mat.json PBR-lite material path (whole-entity override)
    std::vector<std::string> materialSlotOverrides; // Optional per-material-slot .mat.json overrides (indexed by ModelMaterialSlot; "__DELETED__" excludes slot)

    static constexpr const char* kDeletedMaterialSlot = "__DELETED__";
    [[nodiscard]] bool IsMaterialSlotDeleted(int slotIndex) const {
        return slotIndex >= 0 &&
               slotIndex < static_cast<int>(materialSlotOverrides.size()) &&
               materialSlotOverrides[static_cast<size_t>(slotIndex)] == kDeletedMaterialSlot;
    }
    void SetMaterialSlotDeleted(int slotIndex, bool deleted) {
        if (slotIndex < 0) return;
        if (deleted) {
            if (materialSlotOverrides.size() <= static_cast<size_t>(slotIndex)) {
                materialSlotOverrides.resize(static_cast<size_t>(slotIndex) + 1);
            }
            materialSlotOverrides[static_cast<size_t>(slotIndex)] = kDeletedMaterialSlot;
        } else if (slotIndex < static_cast<int>(materialSlotOverrides.size()) &&
                   materialSlotOverrides[static_cast<size_t>(slotIndex)] == kDeletedMaterialSlot) {
            materialSlotOverrides[static_cast<size_t>(slotIndex)].clear();
        }
    }
    std::string targetSceneName; // Optional scene name/next for TriggerVolume transitions
    bool isObjectiveZone = false; // When true on TriggerVolume, acts as a Domination capture point
    std::string objectiveLabel;   // Objective badge label (e.g. "A", "B", "C")
    bool triggerOnce = true;      // When true, TriggerVolume fires its Action List only once
    uint32_t actionListId = 0;    // Linked ActionList ID for TriggerVolume or InteractionPoint
    PickupType pickupKind = PickupType::Supply; // Used when type == EntityType::AmmoPickup

    // Interaction Point properties (used when type == EntityType::InteractionPoint)
    std::string interactPrompt = "Interact";
    float interactRadius = 2.8f;
    float interactMaxAngleDeg = 60.0f;
    bool interactOnce = true;
    EnemyBehaviorType enemyBehavior = EnemyBehaviorType::Cover; // Used when type == EntityType::EnemySpawn
    EnemyArchetype enemyArchetype = EnemyArchetype::Rifleman;   // Combat class preset for EnemySpawn
    AgentTeam agentTeam = AgentTeam::Hostile;                   // Hostile (Red) vs Friendly Ally (Blue)
    uint8_t spawnTeam = 0;                                      // Used when type == EntityType::PlayerSpawn: 0=Any/Campaign, 1=Blue(PvP), 2=Red(PvP)
    std::string enemyVariantId;  // Optional custom variant name/ID for EnemySpawn (e.g. "cover", "guard", "searcher")
    SpawnMode spawnMode = SpawnMode::OneTime;                   // OneTime / Continuous / OnEvent (Action List)
    float spawnIntervalSec = 5.0f;                              // Delay between respawns for Continuous mode
    int maxSpawnCount = 0;                                      // Max total spawns for Continuous mode (0 = unlimited)
    ColliderMode colliderMode = ColliderMode::Auto;
    bool colliderOnly = false; // Invisible at runtime (Blender COL_ / UCX_ collider)
    int lodLevel = -1;         // -1 = always visible, 0/1/2 = LOD tier
    float lodMinDist = 0.0f;
    float lodMaxDist = 0.0f;   // > 0 enables distance-based LOD visibility [lodMinDist, lodMaxDist)
    std::vector<ModelNodeOverride> nodeOverrides; // Per-child node visibility & transform edits

    // Light properties (used when type == EntityType::Light)
    LightKind lightKind = LightKind::Point;
    LightBakeMode lightMode = LightBakeMode::RealtimePixel;
    glm::vec3 lightColor{1.0f, 0.86f, 0.65f};
    float lightIntensity = 3.0f;
    float lightRange = 14.0f;
    float lightSpotInnerDeg = 22.0f;
    float lightSpotOuterDeg = 38.0f;
    float lightFlickerAmplitude = 0.0f; // 0 = steady lamp; ~0.25-0.45 = fire/torch flicker
    float lightFlickerSpeed = 8.0f;     // Flicker frequency (Hz)

    // WaveManager properties (used when type == EntityType::WaveManager, v40)
    bool waveAutoStart = false;                 // Start Wave 1 automatically on level start
    bool waveAutoAdvance = true;                // Automatically advance to next wave when current wave is cleared
    uint32_t waveAllCompleteActionListId = 0;   // ActionList fired when all waves are cleared
    std::vector<EnemyWaveDef> waves;

    // Per-entity UV2 lightmap atlas transform: xy = scale, zw = offset (x > 0 enables UV2 atlas lightmap)
    glm::vec4 lightmapScaleOffset{0.0f, 0.0f, 0.0f, 0.0f};
    int lightmapIndex = 0; // Page index into LevelData::bakedLightmapPages (0 = first lightmap, 1 = second, ...)

    [[nodiscard]] glm::mat4 ComputeModelMatrix() const;
    static void DecomposeMatrixYXZ(const glm::mat4& m, glm::vec3& outPos, glm::vec3& outRotDeg, glm::vec3& outScale);
    [[nodiscard]] const ModelNodeOverride* FindNodeOverride(int nodeIndex) const {
        for (const auto& ov : nodeOverrides) {
            if (ov.nodeIndex == nodeIndex) return &ov;
        }
        return nullptr;
    }
    ModelNodeOverride& GetOrCreateNodeOverride(int nodeIndex) {
        for (auto& ov : nodeOverrides) {
            if (ov.nodeIndex == nodeIndex) return ov;
        }
        ModelNodeOverride ov;
        ov.nodeIndex = nodeIndex;
        nodeOverrides.push_back(ov);
        return nodeOverrides.back();
    }
};

enum class PackTextureProfile : uint8_t {
    Universal = 0, // Packs both PC (BC1/DXT1) and Mobile (ASTC 4x4) compressed textures
    PC_BC     = 1, // Packs PC (BC1/DXT1) only
    Mobile_ASTC = 2 // Packs Mobile (ASTC 4x4) only
};

enum class SkyMode : uint8_t {
    Procedural = 0, // Analytic zenith/horizon/ground gradient + sun disc/halo
    Panorama   = 1  // Equirectangular .png/.jpg/.hdr skybox texture
};

struct EnvironmentSettings {
    SkyMode skyMode = SkyMode::Procedural;
    std::string skyboxPath;
    glm::vec3 skyZenithColor{0.16f, 0.34f, 0.68f};
    glm::vec3 skyHorizonColor{0.58f, 0.72f, 0.88f};
    glm::vec3 groundColor{0.18f, 0.19f, 0.21f};
    glm::vec3 sunDirection{-0.45f, -0.85f, -0.35f};
    glm::vec3 sunColor{1.0f, 0.97f, 0.92f};
    float sunIntensity = 1.0f;
    float ambientIntensity = 1.0f;
    float reflectionIntensity = 0.85f;
    float skyExposure = 1.0f;
    float skyRotationDeg = 0.0f;
    bool fogEnabled = false;
    glm::vec3 fogColor{0.58f, 0.72f, 0.88f};
    float fogStart = 25.0f;
    float fogEnd = 120.0f;
    bool realtimeShadows = true;
    float shadowNearDistance = 25.0f;
    float shadowFarDistance = 95.0f;
    int shadowNearResolution = 2048;
    int shadowFarResolution = 1024;
    bool tonemapEnabled = true;
    float tonemapExposure = 1.12f;
    float colorSaturation = 1.06f;
    float colorTemperature = 1.0f;
};

struct LightProbe {
    glm::vec3 faces[6] = { // +X, -X, +Y, -Y, +Z, -Z (6-face Ambient Cube)
        {0.35f, 0.37f, 0.40f}, {0.35f, 0.37f, 0.40f},
        {0.45f, 0.48f, 0.54f}, {0.20f, 0.22f, 0.25f},
        {0.35f, 0.37f, 0.40f}, {0.35f, 0.37f, 0.40f}
    };
    float skyVisibility = 1.0f; // 0 = enclosed indoor, 1 = open outdoor sky
};

struct LightProbeGrid {
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    int countX = 0;
    int countY = 0;
    int countZ = 0;
    std::vector<LightProbe> probes; // x + countX * (z + countZ * y)

    [[nodiscard]] bool IsValid() const {
        return countX > 0 && countY > 0 && countZ > 0 &&
               probes.size() == static_cast<size_t>(countX) * static_cast<size_t>(countY) * static_cast<size_t>(countZ);
    }
    [[nodiscard]] LightProbe SampleTrilinear(const glm::vec3& worldPos) const;
};

struct LevelData {
    std::string name = "Untitled Level";
    EnvironmentSettings environment{};
    std::vector<LevelEntity> entities;
    std::vector<shooting::WeaponConfig> weapons;

    // Optional packed compressed textures (index 0=floor, 1=wall, 2=accent, 3=baked lightmap)
    std::vector<renderer::PackedTextureAsset> packedTexturesPC;
    std::vector<renderer::PackedTextureAsset> packedTexturesMobile;

    // Optional packed PBR-lite material definitions (keyPath -> MaterialAsset)
    std::vector<std::pair<std::string, renderer::MaterialAsset>> materials;

    // Anchored runtime HUD layout (PC + Mobile)
    ui::UILayout hudLayout;
    bool hasPackedHudLayout = false;

    // Pre-baked Detour NavMesh binary tile bytes + bake settings
    std::vector<uint8_t> packedNavMesh;
    nav::NavBakeSettings navBakeSettings{};

    // CPU/GPU-baked lightmap pages (page 0 also mirrored into bakedLightmapSize/RGBA for legacy compatibility)
    struct BakedLightmapPage {
        uint32_t size = 0;
        std::vector<uint8_t> rgbaPixels;
    };
    glm::vec4 lightmapBounds{0.0f, 0.0f, 0.0f, 0.0f};
    uint32_t bakedLightmapSize = 0;
    std::vector<uint8_t> bakedLightmapRGBA;
    std::vector<BakedLightmapPage> bakedLightmapPages;
    std::vector<std::string> externalLightmapFiles; // Optional external Blender/Cycles lightmap image paths
    std::string uv2CacheFile; // Optional sidecar binary cache of auto-generated/xatlas UV2 charts (Lightmaps/<stem>_uv2.bin)
    renderer::LightmapBakeSettings lightmapBakeSettings{};
    renderer::LightProbeBakeSettings lightProbeBakeSettings{};
    LightProbeGrid lightProbes;
    gameplay::GameModeConfig gameMode{};
    std::vector<ActionList> actionLists;
    std::vector<CutsceneSequence> cutscenes;

    uint32_t AllocateCutsceneId() const {
        uint32_t maxId = 0;
        for (const auto& cs : cutscenes) {
            if (cs.id > maxId) maxId = cs.id;
        }
        return maxId + 1;
    }
    [[nodiscard]] const CutsceneSequence* FindCutsceneById(uint32_t id) const {
        if (id == 0) return nullptr;
        for (const auto& cs : cutscenes) {
            if (cs.id == id) return &cs;
        }
        return nullptr;
    }

    uint32_t AllocateActionListId() const {
        uint32_t maxId = 0;
        for (const auto& al : actionLists) {
            if (al.id > maxId) maxId = al.id;
        }
        return maxId + 1;
    }
    [[nodiscard]] const ActionList* FindActionListById(uint32_t id) const {
        if (id == 0) return nullptr;
        for (const auto& al : actionLists) {
            if (al.id == id) return &al;
        }
        return nullptr;
    }
    [[nodiscard]] ActionList* FindActionListById(uint32_t id) {
        if (id == 0) return nullptr;
        for (auto& al : actionLists) {
            if (al.id == id) return &al;
        }
        return nullptr;
    }

    uint32_t AllocateEntityId() const;
    [[nodiscard]] const LevelEntity* FindEntityById(uint32_t id) const;
    [[nodiscard]] glm::mat4 ComputeEntityWorldMatrix(const LevelEntity& e) const;
    [[nodiscard]] bool IsEntityEffectivelyEnabled(const LevelEntity& e) const;

private:
    // O(1) ID -> entity index cache (lazily rebuilt when entities vector changes)
    mutable std::vector<int32_t> m_idFlatCache;
    mutable std::unordered_map<uint32_t, size_t> m_idOverflowCache;
    mutable size_t m_idCacheSize = 0;
    mutable uint32_t m_idCacheFirst = 0;
    mutable uint32_t m_idCacheLast = 0;
    mutable const LevelEntity* m_idCacheDataPtr = nullptr;
};

LevelData CreateDefaultGrayboxLevel();
LevelData CreateMinimalNewLevel();

bool SaveLevelJson(const std::string& path, const LevelData& level);
bool LoadLevelJson(const std::string& path, LevelData& outLevel);

// Compact binary archive ("FPSB" v2) containing level entities, weapon configs, baked lightmap, and compressed textures
bool PackBinaryArchive(const std::string& path,
                       const LevelData& level,
                       PackTextureProfile profile = PackTextureProfile::Universal,
                       bool includeLightmap = true);
bool LoadBinaryArchive(const std::string& path, LevelData& outLevel);

} // namespace fps::scene
