#pragma once

#include "Assets/AnimStateMachine.h"
#include "Assets/AnimationBlender.h"
#include "Assets/AnimationRetargeter.h"
#include "Assets/Skeleton.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/Material.h"
#include "Renderer/Mesh.h"
#include "Renderer/Model.h"
#include "Renderer/Texture.h"
#include "Scene/LevelData.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::core {
class EventBus;
}

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::nav {
class NavMesh;
}

namespace fps::scene {

struct HealthComponent {
    float health = 100.0f;
    float maxHealth = 100.0f;
    bool alive = true;
    float timeSinceDamaged = 0.0f;
    float respawnTimer = 0.0f;
    float armor = 50.0f;
    float maxArmor = 100.0f;

    [[nodiscard]] float GetFraction() const {
        return (maxHealth > 0.0f) ? (health / maxHealth) : 0.0f;
    }
    [[nodiscard]] float GetArmorFraction() const {
        return (maxArmor > 0.0f) ? (armor / maxArmor) : 0.0f;
    }
};

enum class AiState : uint8_t {
    Idle         = 0,
    Patrol       = 1,
    Engage       = 2,
    MoveToCover  = 3,
    InCover      = 4,
    PeekAndShoot = 5,
    Flank        = 6,
    Search       = 7,
    EvadeGrenade = 8
};

enum class SquadRole : uint8_t {
    None       = 0,
    Suppressor = 1,
    Flanker    = 2,
    Overwatch  = 3
};

struct EnemyArchetypePreset {
    EnemyArchetype archetype = EnemyArchetype::Rifleman;
    float maxHealth = 100.0f;
    float maxArmor = 0.0f;
    float speedMult = 1.0f;
    float scaleMult = 1.0f;
    float damagePerShot = 7.0f;
    int pelletsPerShot = 1;
    int burstMin = 3;
    int burstMax = 5;
    float burstInterval = 0.13f;
    float fireCooldownMin = 1.0f;
    float fireCooldownMax = 1.8f;
    float hitChance = 0.42f;
    float shotSpread = 0.06f;
    float sightRange = 28.0f;
    float preferredRangeMin = 7.0f;
    float preferredRangeMax = 20.0f;
    float meleeRushMult = 1.0f;
    int grenadeCount = 2;
    float laserTelegraphSec = 0.0f;
    glm::vec4 accentTint{1.0f, 1.0f, 1.0f, 1.0f};
};

struct CoverPoint {
    glm::vec3 position{0.0f};
    glm::vec3 coverNormal{0.0f, 0.0f, 1.0f}; // Direction from cover node toward the blocking obstacle
    bool isLowCover = true;                  // True = waist blocked & head clear (can pop up over cover)
    bool canPeekLeft = true;
    bool canPeekRight = true;
    float peekLeftDist = 0.80f;
    float peekRightDist = 0.80f;
    uint32_t occupantEntityId = 0;           // 0 = free, else entityId of reserving enemy
    float compromisedTimer = 0.0f;           // Cooldown after being flanked so AI picks another cover
};

struct EnemyHitboxPart {
    uint32_t bodyId = 0;
    glm::vec3 localOffset{0.0f};
    glm::vec3 size{0.2f};
    glm::vec4 baseTint{1.0f};
    physics::HitboxZone zone = physics::HitboxZone::Torso;
    float hitFlashTimer = 0.0f;
    glm::vec3 worldCenter{0.0f};
    glm::quat worldRotation{1.0f, 0.0f, 0.0f, 0.0f};
    bool hasBoneTransform = false;
};

struct EnemyGrenadeThrow {
    glm::vec3 origin{0.0f};
    glm::vec3 velocity{0.0f};
};

struct EnemyAgent {
    uint32_t entityId = 0;
    glm::vec3 spawnPos{0.0f};
    glm::vec3 position{0.0f};
    glm::vec3 patrolOffset{2.2f, 0.0f, 0.0f};
    float patrolPhase = 0.0f;
    float strafeDir = 1.0f;
    float yaw = 0.0f;

    HealthComponent health{100.0f, 100.0f, true, 0.0f, 0.0f};
    float armor = 0.0f;
    float maxArmor = 0.0f;
    AgentTeam team = AgentTeam::Hostile;
    EnemyArchetype archetype = EnemyArchetype::Rifleman;
    EnemyBehaviorType behavior = EnemyBehaviorType::Cover;
    SquadRole squadRole = SquadRole::None;
    uint32_t waveManagerId = 0; // Non-zero when spawned by an EntityType::WaveManager
    std::string variantId;
    AiState state = AiState::Idle;
    float fireCooldown = 1.2f;
    float stateTimer = 0.0f;
    float searchScanTimer = 0.0f;
    glm::vec3 searchTargetPos{0.0f};
    bool reachedSearchPos = false;

    // Sniper telegraph, grenade evasion & faction targeting
    float sniperChargeTimer = 0.0f;
    bool sniperLaserActive = false;
    glm::vec3 sniperLaserEnd{0.0f};
    glm::vec3 evadeTargetPos{0.0f};
    float evadeTimer = 0.0f;
    int targetAgentIdx = -1; // -1 = Player, >= 0 = index into m_enemies (AI-vs-AI)

    // Cover Combat AI state
    int reservedCoverIdx = -1;
    glm::vec3 peekOriginPos{0.0f};
    glm::vec3 peekTargetPos{0.0f};
    float coverHideTimer = 0.0f;
    float peekTimer = 0.0f;
    int peekCycleCount = 0;
    int burstShotsRemaining = 0;
    float burstShotTimer = 0.0f;
    float suppression = 0.0f;           // [0..1] spikes on damage or near-miss player gunfire
    glm::vec3 lastKnownPlayerPos{0.0f};
    float timeSinceSawPlayer = 999.0f;
    bool hasSeenPlayer = false;
    bool isMeleeRushing = false;
    float meleeCooldown = 0.0f;
    float coverSearchCooldown = 0.0f;
    int grenadeCount = 2;
    float grenadeCooldown = 6.0f;
    glm::vec3 pendingGrenadeTarget{0.0f};

    // Tactical Slide-into-Cover state (with brief i-frames)
    float slideTimer = 0.0f;
    float slideIFramesTimer = 0.0f;
    float slideCooldown = 0.0f;
    glm::vec3 slideDir{0.0f, 0.0f, -1.0f};

    // Fixed-capacity NavMesh path corridor (zero combat allocations)
    std::array<glm::vec3, 16> pathWaypoints{};
    int pathCount = 0;
    int pathIndex = 0;
    float repathTimer = 0.0f;

    // Scripted Action List Move-To command state
    bool hasScriptedMoveGoal = false;
    glm::vec3 scriptedMoveGoal{0.0f};
    bool scriptedMoveOnlyIfNotEngaged = true;

    // Per-spawn-point spawn mode state
    SpawnMode spawnMode = SpawnMode::OneTime;
    float spawnIntervalSec = 5.0f;
    int maxSpawnCount = 0; // 0 = unlimited for Continuous
    int totalSpawnsDone = 1;

    // Rigged character animation & attached weapon state
    assets::AnimStateMachine animStateMachine{};
    assets::SkeletonPose animPose{};
    std::array<glm::mat4, assets::kMaxBones> skinMatrices{};
    glm::mat4 weaponWorldMatrix{1.0f};
    glm::vec3 weaponMuzzleWorldPos{0.0f};
    float moveSpeedNorm = 0.0f;
    float moveForwardNorm = 0.0f;
    float moveRightNorm = 0.0f;
    float aimPitchRad = 0.0f;
    bool isAlert = false;
    bool isCrouching = false;
    bool isSprinting = false;
    bool isInCover = false;
    assets::CoverPeekDir coverPeek = assets::CoverPeekDir::None;
    int ammoInMag = 24;
    int magSize = 24;
    float fireAnimTimer = 0.0f;
    float deathAnimTimer = 0.0f;

    std::array<EnemyHitboxPart, 6> parts{};
};

struct EnemyCharacterConfig {
    std::string modelPath;
    std::string materialPath;
    bool skipUnskinnedSubmeshes = true;
    float scale = 1.0f;
    float yawOffsetDeg = 0.0f;
    float yOffset = 0.0f;
    bool lockRootXZ = true;
    float sourceYawOffsetDeg = 0.0f;
    float armRestAngleDeg = 0.0f;
    glm::vec3 upperArmRestRotDeg{0.0f}; // X=Twist, Y=Forward/Back, Z=Up/Down
    glm::vec3 lowerArmRestRotDeg{0.0f}; // X=Twist, Y=Forward/Back, Z=Up/Down
    glm::vec3 handRestRotDeg{0.0f};     // X=Twist, Y=Forward/Back, Z=Up/Down
    // Per-slot bone name overrides ("" = AutoMap, "__NONE__" = Unmapped, else exact bone name)
    std::array<std::string, assets::kHumanoidBoneCount> sourceRigOverrides{};
    std::array<std::string, assets::kHumanoidBoneCount> targetRigOverrides{};
    std::vector<std::string> animationSources;
    // Standing / directional locomotion clips
    std::string clipIdle;
    std::string clipIdleRelaxed;
    std::string clipWalk;
    std::string clipWalkBwd;
    std::string clipWalkLeft;
    std::string clipWalkRight;
    std::string clipRun;
    std::string clipRunBwd;
    std::string clipRunLeft;
    std::string clipRunRight;
    std::string clipSprint;
    // Crouch, cover & traversal clips
    std::string clipCrouchIdle;
    std::string clipCrouchWalk;
    std::string clipIdleToCrouch;
    std::string clipCrouchToIdle;
    std::string clipCoverPeekLeft;
    std::string clipCoverPeekRight;
    std::string clipCoverPeekUp;
    std::string clipVault;
    // Upper-body combat actions
    std::string clipFire;
    std::string clipReload;
    std::string clipThrowGrenade;
    std::string clipMelee;
    // Hit reactions & death variants
    std::string clipHitReactCenter;
    std::string clipHitReactLeft;
    std::string clipHitReactRight;
    std::string clipDeath;
    std::string clipDeathAlt;
    std::string upperBodyMaskBone;

    std::string weaponModelPath;
    std::string weaponMaterialPath;
    std::string weaponAttachBone;
    glm::vec3 weaponLocalPos{0.0f};
    glm::vec3 weaponLocalRotDeg{0.0f};
    glm::vec3 weaponLocalScale{1.0f};
    glm::vec3 weaponMuzzleLocalPos{0.0f, 0.0f, 0.6f};

    // Health, AI & Shooting settings
    float maxHealth = 100.0f;
    float respawnDelay = 4.5f;
    float deathAnimDuration = 2.6f;
    float patrolSpeed = 2.4f;
    float engageSpeed = 3.2f;
    float coverSpeed = 4.6f;
    float sightRange = 28.0f;
    float coverHealthThreshold = 0.55f;
    float fireCooldownMin = 1.0f;
    float fireCooldownMax = 1.8f;
    float damagePerShot = 7.0f;
    float hitChance = 0.42f;
    float shotSpread = 0.06f;

    // Tactical Cover Combat & Burst Fire settings
    int magSize = 24;
    int burstMin = 3;
    int burstMax = 5;
    float burstShotInterval = 0.13f;
    float coverHideMin = 1.0f;
    float coverHideMax = 2.1f;
    float coverPeekMin = 1.1f;
    float coverPeekMax = 2.0f;
    float suppressionThreshold = 0.55f;
    float preferredRangeMin = 7.0f;
    float preferredRangeMax = 20.0f;
    float squadAlertRadius = 18.0f;
    float meleeRange = 1.85f;
    float meleeDamage = 45.0f;
};

bool LoadEnemyCharacterConfigJson(const std::string& path, EnemyCharacterConfig& outCfg);
bool SaveEnemyCharacterConfigJson(const std::string& path, const EnemyCharacterConfig& cfg);

class CombatSystem {
public:
    bool InitializeResources();
    void DestroyResources();

    // Loads rigged humanoid character FBX, retargeted animation clips, and hand-attached weapon from JSON config
    bool LoadEnemyCharacterConfig(const std::string& jsonPath, const std::string& assetsRoot = "");
    bool ApplyEnemyCharacterConfig(const EnemyCharacterConfig& cfg, const std::string& assetsRoot = "");
    bool LoadArchetypePresets(const std::string& jsonPath, const std::string& assetsRoot = "");
    [[nodiscard]] const EnemyArchetypePreset& GetArchetypePreset(EnemyArchetype arch) const;
    [[nodiscard]] bool HasRiggedCharacter() const { return m_hasRiggedCharacter; }
    [[nodiscard]] const EnemyCharacterConfig& GetCharacterConfig() const { return m_charConfig; }

    void SpawnFromLevel(physics::PhysicsWorld& physics, const LevelData& level);
    void ClearAgents();
    void StartWave(physics::PhysicsWorld& physics, int waveNumber);
    void SetAutoRespawn(bool enabled) { m_autoRespawn = enabled; }
    void SetFriendlyFire(bool enabled) { m_friendlyFire = enabled; }
    [[nodiscard]] bool IsFriendlyFireEnabled() const { return m_friendlyFire; }
    [[nodiscard]] int GetAliveEnemyCount() const;
    [[nodiscard]] int GetAliveFriendlyCount() const;
    [[nodiscard]] bool IsAliveHostile(uint32_t entityId) const;
    [[nodiscard]] const std::vector<EnemyAgent>& GetAgents() const { return m_enemies; }
    void Reset();

    // Feeds active live grenade positions each tick so nearby AI scatter & evade
    void NotifyActiveGrenades(const glm::vec3* positions, int count);

    // Optional objective world positions (e.g. Domination capture points) for AI pursuit
    void SetObjectiveTargets(const glm::vec3* positions, int count);
    // Orders one AI agent (aiEntityId > 0) or all living agents matching filterTeam (0=Hostile,1=Friendly,2=All)
    // to navigate to destination via NavMesh. If onlyIfNotEngaged is true, engaged agents ignore/cancel it.
    int CommandMoveAgentsTo(uint32_t aiEntityId,
                            uint8_t filterTeam,
                            const glm::vec3& destination,
                            bool onlyIfNotEngaged,
                            const nav::NavMesh* navMesh = nullptr);
    // Spawns/revives enemies from SpawnPointTemplate(s) triggered by an Action List "Spawn Enemies" step.
    // spawnEntityId == 0 triggers all OnEvent spawn points matching filterTeam (0=Hostile, 1=Friendly, 2=All).
    int SpawnEnemiesFromEvent(physics::PhysicsWorld& physics, uint32_t spawnEntityId, uint8_t filterTeam = 0);

    // Spawns a wave enemy from a specific EnemySpawn template tagged with `waveManagerEntityId`
    uint32_t SpawnWaveEnemyFromPoint(physics::PhysicsWorld& physics, uint32_t spawnEntityId, uint32_t waveManagerEntityId);

    // Applies damage to an agent; publishes HitConfirmed / EntityDamaged / EntityKilled
    bool ApplyEnemyHit(physics::PhysicsWorld& physics,
                       core::EventBus& bus,
                       uint32_t entityId,
                       physics::HitboxZone zone,
                       float damage,
                       const glm::vec3& hitPoint,
                       const glm::vec3& hitNormal,
                       AgentTeam attackerTeam = AgentTeam::Friendly,
                       bool attackerIsPlayer = true);

    // Notifies AI of player gunfire for suppression & alertness reactions
    void NotifyPlayerShot(const glm::vec3& origin, const glm::vec3& impactPos, bool isSuppressed = false);

    // Advances tactical Cover Combat AI, NavMesh steering, bone-bound hitboxes, burst gunfire, and player regen
    void FixedUpdate(physics::PhysicsWorld& physics,
                     core::EventBus& bus,
                     float fixedDt,
                     const glm::vec3& playerEyePos,
                     const nav::NavMesh* navMesh = nullptr);

    void SubmitDraws(renderer::ForwardRenderer& renderer, const LightProbeGrid* lightProbes = nullptr) const;
    void SubmitCoverDebug(renderer::ForwardRenderer& renderer) const;

    // Consumes queued enemy grenade throws emitted by AnimEvent_GrenadeRelease
    int ConsumeEnemyGrenadeThrows(EnemyGrenadeThrow* outThrows, int maxCount);

    // Applies wall-occluded radial splash damage (e.g., frag grenade detonation)
    int ApplyRadialExplosion(physics::PhysicsWorld& physics,
                             core::EventBus& bus,
                             const glm::vec3& center,
                             float radius,
                             float maxDamage);

    // Applies wall-occluded radial splash damage to the player (e.g., incoming enemy frag grenade)
    bool ApplyPlayerRadialExplosion(physics::PhysicsWorld& physics,
                                    core::EventBus& bus,
                                    const glm::vec3& center,
                                    float radius,
                                    float maxDamage,
                                    const glm::vec3& playerEyePos);

    void HealPlayer(float amount);
    void AddPlayerArmor(float amount);
    void RestorePlayerState(float health, float armor);
    void SetDifficulty(DifficultyPreset difficulty);
    [[nodiscard]] DifficultyPreset GetDifficulty() const { return m_difficulty; }
    void SetPlayerInvulnerable(bool invulnerable) { m_playerInvulnerable = invulnerable; }
    [[nodiscard]] bool IsPlayerInvulnerable() const { return m_playerInvulnerable; }
    void ApplyDamageToPlayer(core::EventBus& bus,
                             float damage,
                             const glm::vec3& sourcePos,
                             const glm::vec3& playerEyePos,
                             bool isMelee = false,
                             const glm::vec3& impulseDir = {0.0f, 0.0f, 0.0f});

    [[nodiscard]] const HealthComponent& GetPlayerHealth() const { return m_playerHealth; }
    [[nodiscard]] float GetPlayerDamageFlash() const { return m_playerDamageFlash; }
    [[nodiscard]] bool HasRecentDamageSource() const { return m_hasDamageSource && m_playerDamageFlash > 0.01f; }
    [[nodiscard]] const glm::vec3& GetLastDamageSourcePos() const { return m_lastDamageSourcePos; }
    [[nodiscard]] bool ConsumePlayerRespawnRequest();

private:
    void SyncEnemyHitboxes(physics::PhysicsWorld& physics, const EnemyAgent& enemy);
    void SetEnemyHitboxesEnabled(physics::PhysicsWorld& physics, const EnemyAgent& enemy, bool enabled);
    void InitializeEnemyAnimation(EnemyAgent& enemy);
    void UpdateEnemyAnimation(EnemyAgent& enemy, float dt);
    void BuildCoverPoints(const physics::PhysicsWorld& physics, const LevelData& level);
    int FindBestCoverIndex(const physics::PhysicsWorld& physics,
                           const EnemyAgent& enemy,
                           const glm::vec3& threatPos,
                           bool wantFlank) const;
    void ReserveCover(EnemyAgent& enemy, int coverIdx);
    void ReleaseCover(EnemyAgent& enemy);
    void AlertSquadNear(const glm::vec3& origin, const glm::vec3& targetPos, uint32_t sourceEntityId, AgentTeam team);
    void InitDefaultArchetypePresets();
    void ApplyArchetypeToAgent(EnemyAgent& agent, float hpScale = 1.0f);
    void UpdateSquadTactics(const glm::vec3& playerEyePos);
    void FireSingleEnemyRound(physics::PhysicsWorld& physics,
                              core::EventBus& bus,
                              EnemyAgent& enemy,
                              const glm::vec3& targetEyePos,
                              int targetAgentIdx);
    float NextRandom(float minVal, float maxVal);

    renderer::Texture m_whiteTex;
    renderer::Mesh m_unitBoxMesh;

    // Optional rigged humanoid enemy character + hand-attached weapon
    bool m_hasRiggedCharacter = false;
    EnemyCharacterConfig m_charConfig{};
    renderer::Model m_charModel;
    renderer::GpuMaterial m_charMaterial;
    bool m_hasCharMaterial = false;
    renderer::Model m_weaponModel;
    renderer::GpuMaterial m_weaponMaterial;
    bool m_hasWeaponModel = false;
    bool m_hasWeaponMaterial = false;
    int m_clipIdle = -1;
    int m_clipIdleRelaxed = -1;
    int m_clipWalk = -1;
    int m_clipWalkBwd = -1;
    int m_clipWalkLeft = -1;
    int m_clipWalkRight = -1;
    int m_clipRun = -1;
    int m_clipRunBwd = -1;
    int m_clipRunLeft = -1;
    int m_clipRunRight = -1;
    int m_clipSprint = -1;
    int m_clipCrouchIdle = -1;
    int m_clipCrouchWalk = -1;
    int m_clipIdleToCrouch = -1;
    int m_clipCrouchToIdle = -1;
    int m_clipCoverPeekLeft = -1;
    int m_clipCoverPeekRight = -1;
    int m_clipCoverPeekUp = -1;
    int m_clipVault = -1;
    int m_clipFire = -1;
    int m_clipReload = -1;
    int m_clipThrowGrenade = -1;
    int m_clipMelee = -1;
    int m_clipHitReactCenter = -1;
    int m_clipHitReactLeft = -1;
    int m_clipHitReactRight = -1;
    int m_clipDeath = -1;
    int m_clipDeathAlt = -1;
    int m_upperMaskBoneIdx = -1;
    int m_aimSpineBoneIdx = -1;
    int m_aimChestBoneIdx = -1;
    int m_aimHeadBoneIdx = -1;
    int m_weaponAttachBoneIdx = -1;
    assets::HumanoidRigMap m_charRigMap{};
    glm::mat4 m_weaponLocalOffsetMat{1.0f};

    struct SpawnPointTemplate {
        uint32_t entityId = 0;
        glm::vec3 worldPos{0.0f};
        EnemyBehaviorType behavior = EnemyBehaviorType::Cover;
        EnemyArchetype archetype = EnemyArchetype::Rifleman;
        AgentTeam team = AgentTeam::Hostile;
        std::string variantId;
        SpawnMode spawnMode = SpawnMode::OneTime;
        float spawnIntervalSec = 5.0f;
        int maxSpawnCount = 0;
        int idx = 0;
    };
    void SpawnAgentFromTemplate(physics::PhysicsWorld& physics, const SpawnPointTemplate& tpl);

    std::vector<SpawnPointTemplate> m_spawnTemplates;
    std::vector<EnemyAgent> m_enemies;
    std::vector<CoverPoint> m_coverPoints;
    std::array<EnemyArchetypePreset, 4> m_archetypePresets{};
    bool m_archetypesInitialized = false;
    std::array<glm::vec3, 8> m_activeGrenades{};
    int m_activeGrenadeCount = 0;
    std::array<glm::vec3, 8> m_objectiveTargets{};
    int m_objectiveTargetCount = 0;
    float m_squadEvalTimer = 0.0f;
    bool m_friendlyFire = false;
    std::array<EnemyGrenadeThrow, 8> m_pendingGrenades{};
    int m_pendingGrenadeCount = 0;
    HealthComponent m_playerHealth{100.0f, 100.0f, true, 0.0f, 0.0f};
    float m_playerDamageFlash = 0.0f;
    glm::vec3 m_lastDamageSourcePos{0.0f};
    bool m_hasDamageSource = false;
    bool m_playerNeedsRespawn = false;
    bool m_playerInvulnerable = false;
    bool m_autoRespawn = true;
    DifficultyPreset m_difficulty = DifficultyPreset::Regular;
    uint32_t m_nextWaveAgentId = 900001u;
    uint32_t m_rngState = 0x517CC1B7u;
};

} // namespace fps::scene
