#pragma once

#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"
#include "Scene/LevelData.h"

#include <glm/vec3.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace fps::physics {
class PhysicsWorld;
}

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::scene {

struct EnemyAgent;

enum class PickupKind : uint8_t {
    Supply      = 0, // Classic supply crate (+Ammo, +1 Grenade, +35 HP, +25 Armor)
    Medkit      = 1, // +40 HP
    ArmorPlate  = 2, // +35 Armor
    AmmoBox     = 3, // +Ammo refill
    GrenadePack = 4  // +1 Frag Grenade
};

struct PickupNode {
    uint32_t entityId = 0;
    PickupKind kind = PickupKind::Supply;
    glm::vec3 position{0.0f};
    bool available = true;
    float respawnTimer = 0.0f;
    float animPhase = 0.0f;
};

struct LootDrop {
    bool active = false;
    PickupKind kind = PickupKind::AmmoBox;
    glm::vec3 position{0.0f};
    float lifetime = 0.0f;
    float animPhase = 0.0f;
};

struct ExplosiveBarrelNode {
    uint32_t entityId = 0;
    glm::vec3 position{0.0f};
    glm::vec3 scale{1.0f};
    float health = 45.0f;
    float maxHealth = 45.0f;
    bool alive = true;
    bool detonating = false;
    float fuseDelay = 0.0f;
    float hitFlashTimer = 0.0f;
    uint32_t staticBodyId = 0;
    uint32_t hitboxBodyId = 0;
};

struct ExplosiveBarrelDetonation {
    glm::vec3 position{0.0f};
    float radius = 6.5f;
    float maxDamage = 135.0f;
};

enum class ObjectiveOwner : uint8_t {
    Neutral = 0,
    Blue    = 1,
    Red     = 2
};

struct ObjectiveZoneState {
    uint32_t entityId = 0;
    std::string label = "A";
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{2.5f};
    ObjectiveOwner owner = ObjectiveOwner::Neutral;
    float progress = 0.0f; // [-1.0 = Red .. 0.0 = Neutral .. +1.0 = Blue]
    bool contested = false;
    bool playerInside = false;
};

struct TriggerZone {
    uint32_t entityId = 0;
    std::string name;
    std::string targetSceneName;
    uint32_t actionListId = 0;
    bool triggerOnce = true;
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{1.0f};
    bool triggeredOnce = false;
    bool playerInside = false;
};

struct InteractionPointNode {
    uint32_t entityId = 0;
    std::string name;
    std::string prompt = "Interact";
    glm::vec3 position{0.0f};
    float radius = 2.8f;
    float cosMaxAngle = 0.5f; // cos(60 deg)
    bool interactOnce = true;
    bool used = false;
    uint32_t actionListId = 0;
    float animPhase = 0.0f;
};

struct ActiveInteractionPrompt {
    bool active = false;
    uint32_t entityId = 0;
    std::string prompt;
    glm::vec3 worldPos{0.0f};
    float distance = 0.0f;
};

struct ScriptedMarker {
    std::string id;
    std::string label = "OBJ";
    glm::vec3 worldPos{0.0f};
    uint8_t kind = 1; // 0 = Extraction (Green), 1 = Objective (Amber/Cyan), 2 = Target (Red)
};

struct ScriptedObjectiveText {
    bool active = false;
    std::string title;
    std::string detail;
    float timer = 0.0f;
    bool persistent = true;
    bool completed = false;
};

struct ScriptedBanner {
    bool active = false;
    std::string message;
    float timer = 0.0f;
    float duration = 4.0f;
    bool isCompletion = false;
};

struct AiMoveCommand {
    uint32_t aiEntityId = 0;
    uint8_t filterTeam = 0; // 0 = Hostile, 1 = Friendly, 2 = All
    glm::vec3 destination{0.0f};
    bool onlyIfNotEngaged = true;
};

struct SpawnEnemiesCommand {
    uint32_t spawnEntityId = 0;
    uint8_t filterTeam = 0; // 0 = Hostile, 1 = Friendly, 2 = All
};

struct WaveSpawnCommand {
    uint32_t waveManagerEntityId = 0;
    uint32_t spawnPointEntityId = 0;
};

struct WaveManagerRuntime {
    uint32_t entityId = 0;
    std::string name;
    bool autoStart = false;
    bool autoAdvance = true;
    uint32_t allCompleteActionListId = 0;
    std::vector<EnemyWaveDef> waves;

    bool running = false;
    bool finished = false;
    int currentWaveIdx = -1;
    int spawnedInWave = 0;
    int nextSpawnCursor = 0;
    float startDelayTimer = 0.0f;
    float spawnTimer = 0.0f;
    float waveCheckGraceTimer = 0.0f;
};

struct RadioCommsState {
    bool active = false;
    std::string speaker = "OVERWATCH";
    std::string message;
    float timer = 0.0f;
    float duration = 4.5f;
};

struct CheckpointToastState {
    bool active = false;
    std::string label = "CHECKPOINT REACHED";
    float timer = 0.0f;
    float duration = 3.0f;
};

struct CheckpointSnapshot {
    bool valid = false;
    glm::vec3 playerPos{0.0f};
    float playerYaw = 0.0f;
    float playerHealth = 100.0f;
    float playerArmor = 50.0f;
    std::string label = "CHECKPOINT";
    ScriptedObjectiveText objective{};
    std::vector<ScriptedMarker> markers;
    bool levelEndUnlocked = true;
    std::vector<uint32_t> triggeredZoneIds;
    std::vector<uint32_t> usedInteractionIds;
};

struct DoorRuntimeState {
    uint32_t entityId = 0;
    glm::vec3 basePos{0.0f};
    glm::vec3 baseRotDeg{0.0f};
    glm::vec3 openOffset{0.0f, 3.0f, 0.0f};
    glm::vec3 openRotDeg{0.0f, 0.0f, 0.0f};
    float progress = 0.0f;     // 0.0 = closed, 1.0 = open
    float durationSec = 1.2f;
    bool targetOpen = false;
    bool disableColliderWhenOpen = true;
    bool colliderCurrentlyDisabled = false;
    bool baseCaptured = false;
    bool dirty = false;
};

struct ActiveCutsceneState {
    bool active = false;
    uint32_t cutsceneId = 0;
    float elapsedSec = 0.0f;
    float totalDurationSec = 0.0f;
    glm::vec3 camPos{0.0f, 2.5f, 0.0f};
    glm::vec3 camLookAt{0.0f, 1.5f, -6.0f};
    float camFovDeg = 60.0f;
    bool letterbox = true;
    bool skippable = true;
    bool fadeInOut = true;
    int lastKeyframeIdx = -1;
    std::string speaker;
    std::string subtitle;
};

struct RunningActionList {
    uint32_t actionListId = 0;
    size_t stepIndex = 0;
    float waitTimer = 0.0f;
    bool waiting = false;
    float areaClearGraceTimer = 0.0f;
    bool waitingForCutscene = false;
};

struct LevelEndNode {
    uint32_t entityId = 0;
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{1.5f};
    bool unlocked = true;
    bool playerInside = false;
    float animPhase = 0.0f;
};

struct GameplayStepEvents {
    bool pickedUpSupply = false;
    bool pickedUpLoot = false;
    int ammoRefills = 0;
    float healthAdded = 0.0f;
    float armorAdded = 0.0f;
    int grenadesAdded = 0;
    const char* pickupLabel = nullptr;

    bool enteredTrigger = false;
    const char* triggeredName = nullptr;
    const char* targetSceneName = nullptr;
    uint32_t triggeredActionListId = 0;
    bool interacted = false;
    uint32_t interactedEntityId = 0;
    const char* interactedPrompt = nullptr;

    bool reachedLevelEnd = false;
    bool levelEndLocked = false;

    int blueObjectivesOwned = 0;
    int redObjectivesOwned = 0;
    int totalObjectives = 0;
    int blueObjectiveFlips = 0;
    int redObjectiveFlips = 0;
};

class GameplaySystem {
public:
    bool InitializeResources();
    void DestroyResources();

    void BuildFromLevel(const LevelData& level, physics::PhysicsWorld* physics = nullptr);
    void Reset();

    // Pooled transient enemy loot drops
    void SpawnLootDrop(const glm::vec3& position, PickupKind kind);
    void SpawnRandomLootDrop(const glm::vec3& position);

    // Shootable Explosive Barrels with chain reactions
    bool ApplyBarrelHit(physics::PhysicsWorld& physics, uint32_t entityId, float damage);
    void TriggerBarrelsInRadius(const glm::vec3& center, float radius, float chainDelaySec = 0.18f);
    int ConsumeBarrelDetonations(ExplosiveBarrelDetonation* outExps, int maxCount);

    GameplayStepEvents FixedUpdate(float fixedDt,
                                   const glm::vec3& playerPos,
                                   physics::PhysicsWorld* physics = nullptr,
                                   const std::vector<EnemyAgent>* agents = nullptr,
                                   const glm::vec3& playerForward = {0.0f, 0.0f, -1.0f},
                                   bool interactPressed = false);

    // Manually triggers a level Action List by ID (safe to call from triggers, interactions, or code)
    void TriggerActionList(uint32_t actionListId);
    void StartWaveManager(uint32_t waveManagerEntityId, int waveIndex = -1);
    int ConsumeAiMoveCommands(AiMoveCommand* outCmds, int maxCount);
    int ConsumeSpawnEnemiesCommands(SpawnEnemiesCommand* outCmds, int maxCount);
    int ConsumeWaveSpawnCommands(WaveSpawnCommand* outCmds, int maxCount);
    bool ConsumeRadioAudio(std::string& outAudioPath);

    // Door / Gate animation sync (updates LevelData entity transforms & LevelScene colliders)
    void ApplyDoorUpdates(LevelData& level, class LevelScene& levelScene, physics::PhysicsWorld& physics);
    void RestoreDoorTransforms(LevelData& level);

    // Cutscene playback & static spline evaluator (for both runtime & Editor preview)
    bool StartCutscene(uint32_t cutsceneId);
    bool StartIntroCutsceneIfAny();
    void SkipCutscene();
    [[nodiscard]] bool IsCutsceneActive() const { return m_activeCutscene.active; }
    [[nodiscard]] const ActiveCutsceneState& GetActiveCutscene() const { return m_activeCutscene; }
    static bool EvaluateCutsceneAt(const CutsceneSequence& cs, float timeSec, ActiveCutsceneState& outState);

    // Mid-mission Checkpoints
    bool ConsumePendingCheckpoint(glm::vec3& outOverridePos, bool& outUseOverridePos, std::string& outLabel);
    void CommitCheckpoint(const CheckpointSnapshot& snap);
    [[nodiscard]] bool HasCheckpoint() const { return m_checkpoint.valid; }
    [[nodiscard]] const CheckpointSnapshot& GetCheckpoint() const { return m_checkpoint; }
    void RestoreFromCheckpoint(const CheckpointSnapshot& snap);

    void SubmitDraws(renderer::ForwardRenderer& renderer) const;

    [[nodiscard]] const std::vector<ObjectiveZoneState>& GetObjectives() const { return m_objectives; }
    [[nodiscard]] const std::vector<LevelEndNode>& GetLevelEnds() const { return m_levelEnds; }
    [[nodiscard]] const std::vector<InteractionPointNode>& GetInteractionPoints() const { return m_interactionPoints; }
    [[nodiscard]] const ActiveInteractionPrompt& GetActiveInteraction() const { return m_activeInteraction; }
    [[nodiscard]] const std::vector<ScriptedMarker>& GetScriptedMarkers() const { return m_scriptedMarkers; }
    [[nodiscard]] const ScriptedObjectiveText& GetScriptedObjectiveText() const { return m_scriptedObjective; }
    [[nodiscard]] const ScriptedBanner& GetScriptedBanner() const { return m_scriptedBanner; }
    [[nodiscard]] const RadioCommsState& GetRadioComms() const { return m_radioComms; }
    [[nodiscard]] const CheckpointToastState& GetCheckpointToast() const { return m_checkpointToast; }
    [[nodiscard]] bool HasLevelEndPoint() const { return !m_levelEnds.empty(); }
    void SetLevelEndUnlocked(bool unlocked);
    [[nodiscard]] int GetActiveLootDropCount() const;
    [[nodiscard]] int GetAliveBarrelCount() const;

private:
    void DetonateBarrel(ExplosiveBarrelNode& barrel, physics::PhysicsWorld* physics);

    renderer::Mesh m_crateMesh;
    renderer::Texture m_crateTex;
    renderer::Mesh m_barrelMesh;
    renderer::Texture m_barrelTex;
    renderer::Texture m_whiteTex;

    std::vector<PickupNode> m_pickups;
    std::array<LootDrop, 16> m_lootDrops{};
    std::vector<ExplosiveBarrelNode> m_barrels;
    std::array<ExplosiveBarrelDetonation, 8> m_pendingDetonations{};
    int m_pendingDetonationCount = 0;
    std::vector<TriggerZone> m_triggers;
    std::vector<ObjectiveZoneState> m_objectives;
    std::vector<LevelEndNode> m_levelEnds;
    std::vector<InteractionPointNode> m_interactionPoints;
    ActiveInteractionPrompt m_activeInteraction{};
    std::vector<ActionList> m_actionLists;
    std::vector<CutsceneSequence> m_cutscenes;
    ActiveCutsceneState m_activeCutscene{};
    std::unordered_map<uint32_t, glm::vec3> m_entityWorldPositions;
    std::vector<RunningActionList> m_runningActions;
    std::vector<ScriptedMarker> m_scriptedMarkers;
    ScriptedObjectiveText m_scriptedObjective{};
    ScriptedBanner m_scriptedBanner{};
    RadioCommsState m_radioComms{};
    CheckpointToastState m_checkpointToast{};
    bool m_hasPendingRadioAudio = false;
    std::string m_pendingRadioAudioPath;
    bool m_hasPendingCheckpoint = false;
    bool m_pendingCheckpointUseOverridePos = false;
    glm::vec3 m_pendingCheckpointPos{0.0f};
    std::string m_pendingCheckpointLabel = "CHECKPOINT";
    CheckpointSnapshot m_checkpoint{};
    std::vector<DoorRuntimeState> m_doors;
    std::array<AiMoveCommand, 16> m_pendingAiMoves{};
    int m_pendingAiMoveCount = 0;
    std::array<SpawnEnemiesCommand, 16> m_pendingSpawnCmds{};
    int m_pendingSpawnCmdCount = 0;
    std::vector<WaveManagerRuntime> m_waveManagers;
    std::array<WaveSpawnCommand, 16> m_pendingWaveSpawns{};
    int m_pendingWaveSpawnCount = 0;
    uint32_t m_rngState = 0xA3C59AC3u;
};

} // namespace fps::scene
