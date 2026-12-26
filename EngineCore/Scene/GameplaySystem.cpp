#include "Scene/GameplaySystem.h"
#include "Core/Log.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/ForwardRenderer.h"
#include "Scene/CombatSystem.h"
#include "Scene/LevelScene.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace fps::scene {

bool GameplaySystem::InitializeResources() {
    DestroyResources();
    m_crateTex.CreateGrayboxGrid(64, 0xE5C130FF, 0x6A550EFF, 0xB8981EFF);
    m_crateMesh = renderer::Mesh::CreateBox({0.65f, 0.45f, 0.65f}, 1.0f);
    m_barrelTex.CreateGrayboxGrid(64, 0xD82820FF, 0x521210FF, 0xF2A61BFF);
    m_barrelMesh = renderer::Mesh::CreateBox({0.62f, 1.05f, 0.62f}, 1.0f);
    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_whiteTex.CreateRGBA8(1, 1, whitePx, false);
    return true;
}

void GameplaySystem::DestroyResources() {
    Reset();
    m_crateMesh.Destroy();
    m_crateTex.Destroy();
    m_barrelMesh.Destroy();
    m_barrelTex.Destroy();
    m_whiteTex.Destroy();
}

void GameplaySystem::Reset() {
    m_pickups.clear();
    for (LootDrop& d : m_lootDrops) d = {};
    m_barrels.clear();
    m_pendingDetonationCount = 0;
    m_triggers.clear();
    m_objectives.clear();
    m_levelEnds.clear();
    m_interactionPoints.clear();
    m_activeInteraction = {};
    m_actionLists.clear();
    m_cutscenes.clear();
    m_activeCutscene = {};
    m_entityWorldPositions.clear();
    m_runningActions.clear();
    m_scriptedMarkers.clear();
    m_scriptedObjective = {};
    m_scriptedBanner = {};
    m_radioComms = {};
    m_checkpointToast = {};
    m_hasPendingRadioAudio = false;
    m_pendingRadioAudioPath.clear();
    m_hasPendingCheckpoint = false;
    m_pendingCheckpointUseOverridePos = false;
    m_pendingCheckpointPos = {0.0f, 0.0f, 0.0f};
    m_pendingCheckpointLabel = "CHECKPOINT";
    m_checkpoint = {};
    m_doors.clear();
    m_pendingAiMoveCount = 0;
    m_pendingSpawnCmdCount = 0;
    m_waveManagers.clear();
    m_pendingWaveSpawnCount = 0;
}

void GameplaySystem::SetLevelEndUnlocked(bool unlocked) {
    for (LevelEndNode& le : m_levelEnds) {
        le.unlocked = unlocked;
    }
}

void GameplaySystem::BuildFromLevel(const LevelData& level, physics::PhysicsWorld* physics) {
    Reset();
    m_actionLists = level.actionLists;
    m_cutscenes = level.cutscenes;
    char nextObjChar = 'A';
    for (const LevelEntity& e : level.entities) {
        const glm::mat4 world = level.ComputeEntityWorldMatrix(e);
        const glm::vec3 worldPos = glm::vec3(world[3]);
        m_entityWorldPositions[e.id] = worldPos;
        if (!e.enabled) continue;

        if (e.type == EntityType::AmmoPickup) {
            PickupNode p;
            p.entityId = e.id;
            p.kind = static_cast<PickupKind>(std::min<int>(static_cast<int>(e.pickupKind), 4));
            p.position = worldPos;
            p.available = true;
            m_pickups.push_back(p);
        } else if (e.type == EntityType::ExplosiveBarrel) {
            ExplosiveBarrelNode b;
            b.entityId = e.id;
            b.position = worldPos;
            b.scale = glm::max(e.scale, glm::vec3{0.4f});
            b.health = 45.0f;
            b.maxHealth = 45.0f;
            b.alive = true;
            if (physics) {
                const glm::vec3 boxSize = glm::vec3{0.66f, 1.08f, 0.66f} * b.scale;
                const glm::vec3 center = b.position + glm::vec3{0.0f, boxSize.y * 0.5f, 0.0f};
                b.staticBodyId = physics->CreateStaticBox(center, boxSize, e.rotationDeg, physics::SurfaceType::Metal);
                b.hitboxBodyId = physics->CreateHitboxBox(center, boxSize * 1.08f, b.entityId, physics::HitboxZone::Torso, 1.0f);
            }
            m_barrels.push_back(b);
        } else if (e.type == EntityType::TriggerVolume) {
            if (e.isObjectiveZone) {
                ObjectiveZoneState oz;
                oz.entityId = e.id;
                oz.label = !e.objectiveLabel.empty() ? e.objectiveLabel : std::string(1, nextObjChar);
                if (nextObjChar < 'Z') ++nextObjChar;
                oz.center = worldPos;
                oz.halfExtents = glm::max(e.scale * 0.5f, glm::vec3{1.5f});
                m_objectives.push_back(std::move(oz));
            } else {
                TriggerZone tz;
                tz.entityId = e.id;
                tz.name = e.name;
                tz.targetSceneName = e.targetSceneName;
                tz.actionListId = e.actionListId;
                tz.triggerOnce = e.triggerOnce;
                tz.center = worldPos;
                tz.halfExtents = glm::max(e.scale * 0.5f, glm::vec3{0.25f});
                m_triggers.push_back(std::move(tz));
            }
        } else if (e.type == EntityType::LevelEnd) {
            LevelEndNode le;
            le.entityId = e.id;
            le.center = worldPos;
            le.halfExtents = glm::max(e.scale * 0.5f, glm::vec3{1.25f});
            le.unlocked = true;
            m_levelEnds.push_back(le);
        } else if (e.type == EntityType::InteractionPoint) {
            InteractionPointNode ip;
            ip.entityId = e.id;
            ip.name = e.name;
            ip.prompt = e.interactPrompt.empty() ? "Interact" : e.interactPrompt;
            ip.position = worldPos;
            ip.radius = std::max(0.75f, e.interactRadius);
            ip.cosMaxAngle = std::cos(glm::radians(std::clamp(e.interactMaxAngleDeg, 5.0f, 179.0f)));
            ip.interactOnce = e.interactOnce;
            ip.actionListId = e.actionListId;
            m_interactionPoints.push_back(std::move(ip));
        } else if (e.type == EntityType::WaveManager) {
            WaveManagerRuntime wm;
            wm.entityId = e.id;
            wm.name = e.name;
            wm.autoStart = e.waveAutoStart;
            wm.autoAdvance = e.waveAutoAdvance;
            wm.allCompleteActionListId = e.waveAllCompleteActionListId;
            wm.waves = e.waves;
            m_waveManagers.push_back(std::move(wm));
        }
    }

    for (const WaveManagerRuntime& wm : m_waveManagers) {
        if (wm.autoStart && !wm.waves.empty()) {
            StartWaveManager(wm.entityId, 0);
        }
    }
}

void GameplaySystem::TriggerActionList(uint32_t actionListId) {
    if (actionListId == 0) return;
    for (const ActionList& al : m_actionLists) {
        if (al.id == actionListId && !al.steps.empty()) {
            RunningActionList run;
            run.actionListId = actionListId;
            run.stepIndex = 0;
            run.waitTimer = std::max(0.0f, al.steps[0].waitTimeSec);
            run.waiting = (run.waitTimer > 0.0f);
            m_runningActions.push_back(run);
            FPS_LOG_INFO("[ACTIONLIST] Started '%s' (%zu steps)", al.name.c_str(), al.steps.size());
            return;
        }
    }
}

int GameplaySystem::ConsumeAiMoveCommands(AiMoveCommand* outCmds, int maxCount) {
    const int n = std::min(m_pendingAiMoveCount, maxCount);
    for (int i = 0; i < n; ++i) {
        if (outCmds) outCmds[i] = m_pendingAiMoves[static_cast<size_t>(i)];
    }
    m_pendingAiMoveCount = 0;
    return n;
}

int GameplaySystem::ConsumeSpawnEnemiesCommands(SpawnEnemiesCommand* outCmds, int maxCount) {
    const int n = std::min(m_pendingSpawnCmdCount, maxCount);
    for (int i = 0; i < n; ++i) {
        if (outCmds) outCmds[i] = m_pendingSpawnCmds[static_cast<size_t>(i)];
    }
    m_pendingSpawnCmdCount = 0;
    return n;
}

int GameplaySystem::ConsumeWaveSpawnCommands(WaveSpawnCommand* outCmds, int maxCount) {
    const int n = std::min(m_pendingWaveSpawnCount, maxCount);
    for (int i = 0; i < n; ++i) {
        if (outCmds) outCmds[i] = m_pendingWaveSpawns[static_cast<size_t>(i)];
    }
    m_pendingWaveSpawnCount = 0;
    return n;
}

void GameplaySystem::StartWaveManager(uint32_t waveManagerEntityId, int waveIndex) {
    for (WaveManagerRuntime& wm : m_waveManagers) {
        if (waveManagerEntityId != 0 && wm.entityId != waveManagerEntityId) continue;
        if (wm.waves.empty()) continue;

        int nextIdx = (waveIndex >= 0) ? waveIndex : (wm.currentWaveIdx + 1);
        if (nextIdx < 0) nextIdx = 0;
        if (nextIdx >= static_cast<int>(wm.waves.size())) {
            wm.running = false;
            wm.finished = true;
            return;
        }
        wm.currentWaveIdx = nextIdx;
        wm.running = true;
        wm.finished = false;
        wm.spawnedInWave = 0;
        wm.nextSpawnCursor = 0;
        const EnemyWaveDef& w = wm.waves[static_cast<size_t>(wm.currentWaveIdx)];
        wm.startDelayTimer = std::max(0.0f, w.delayBeforeStartSec);
        wm.spawnTimer = 0.0f;
        wm.waveCheckGraceTimer = 0.0f;
        FPS_LOG_INFO("[WAVEMANAGER] '%s' started wave %d/%zu ('%s', total=%d, maxConcurrent=%d)",
                     wm.name.c_str(), wm.currentWaveIdx + 1, wm.waves.size(),
                     w.name.c_str(), w.totalEnemyCount, w.maxConcurrent);
        if (w.onWaveStartActionListId != 0) {
            TriggerActionList(w.onWaveStartActionListId);
        }
        if (waveManagerEntityId != 0) return;
    }
}

bool GameplaySystem::EvaluateCutsceneAt(const CutsceneSequence& cs, float timeSec, ActiveCutsceneState& outState) {
    if (cs.keyframes.empty()) return false;
    std::vector<const CutsceneKeyframe*> sorted;
    sorted.reserve(cs.keyframes.size());
    for (const auto& kf : cs.keyframes) sorted.push_back(&kf);
    std::sort(sorted.begin(), sorted.end(), [](const CutsceneKeyframe* a, const CutsceneKeyframe* b) {
        return a->timeSec < b->timeSec;
    });

    const float totalDur = std::max(0.5f, sorted.back()->timeSec);
    const float t = std::clamp(timeSec, 0.0f, totalDur);
    outState.totalDurationSec = totalDur;
    outState.elapsedSec = t;
    outState.letterbox = cs.letterbox;
    outState.skippable = cs.skippable;
    outState.fadeInOut = cs.fadeInOut;

    if (sorted.size() == 1) {
        outState.camPos = sorted[0]->position;
        outState.camLookAt = sorted[0]->lookAt;
        outState.camFovDeg = sorted[0]->fovDeg;
        outState.speaker = sorted[0]->speaker;
        outState.subtitle = sorted[0]->subtitle;
        outState.lastKeyframeIdx = 0;
        return true;
    }

    size_t seg = 0;
    for (size_t i = 0; i + 1 < sorted.size(); ++i) {
        if (t >= sorted[i]->timeSec) seg = i;
    }
    const size_t i0 = (seg > 0) ? (seg - 1) : 0;
    const size_t i1 = seg;
    const size_t i2 = std::min(seg + 1, sorted.size() - 1);
    const size_t i3 = std::min(seg + 2, sorted.size() - 1);

    const float span = std::max(0.001f, sorted[i2]->timeSec - sorted[i1]->timeSec);
    const float u = std::clamp((t - sorted[i1]->timeSec) / span, 0.0f, 1.0f);
    const float u2 = u * u;
    const float u3 = u2 * u;

    auto catmull = [&](const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2, const glm::vec3& p3) -> glm::vec3 {
        return 0.5f * ((2.0f * p1) +
                       (-p0 + p2) * u +
                       (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u2 +
                       (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u3);
    };

    outState.camPos = catmull(sorted[i0]->position, sorted[i1]->position, sorted[i2]->position, sorted[i3]->position);
    outState.camLookAt = catmull(sorted[i0]->lookAt, sorted[i1]->lookAt, sorted[i2]->lookAt, sorted[i3]->lookAt);
    const float smoothU = u * u * (3.0f - 2.0f * u);
    outState.camFovDeg = glm::mix(sorted[i1]->fovDeg, sorted[i2]->fovDeg, smoothU);
    outState.speaker = sorted[i1]->speaker;
    outState.subtitle = sorted[i1]->subtitle;
    outState.lastKeyframeIdx = static_cast<int>(i1);
    return true;
}

bool GameplaySystem::StartCutscene(uint32_t cutsceneId) {
    if (cutsceneId == 0) return false;
    for (const CutsceneSequence& cs : m_cutscenes) {
        if (cs.id == cutsceneId && !cs.keyframes.empty()) {
            m_activeCutscene = {};
            m_activeCutscene.active = true;
            m_activeCutscene.cutsceneId = cs.id;
            m_activeCutscene.lastKeyframeIdx = -1;
            EvaluateCutsceneAt(cs, 0.0f, m_activeCutscene);
            // Trigger first keyframe audio if set
            if (!cs.keyframes[0].audioClipPath.empty()) {
                m_hasPendingRadioAudio = true;
                m_pendingRadioAudioPath = cs.keyframes[0].audioClipPath;
            }
            FPS_LOG_INFO("[CUTSCENE] Started '%s' (%.1fs, %zu keyframes)",
                         cs.name.c_str(), m_activeCutscene.totalDurationSec, cs.keyframes.size());
            return true;
        }
    }
    return false;
}

bool GameplaySystem::StartIntroCutsceneIfAny() {
    for (const CutsceneSequence& cs : m_cutscenes) {
        if (cs.playOnLevelStart && !cs.keyframes.empty()) {
            return StartCutscene(cs.id);
        }
    }
    return false;
}

void GameplaySystem::SkipCutscene() {
    if (!m_activeCutscene.active) return;
    FPS_LOG_INFO("[CUTSCENE] Skipped cutscene #%u", m_activeCutscene.cutsceneId);
    m_activeCutscene.active = false;
}

bool GameplaySystem::ConsumeRadioAudio(std::string& outAudioPath) {
    if (!m_hasPendingRadioAudio) return false;
    outAudioPath = m_pendingRadioAudioPath;
    m_hasPendingRadioAudio = false;
    m_pendingRadioAudioPath.clear();
    return true;
}

bool GameplaySystem::ConsumePendingCheckpoint(glm::vec3& outOverridePos, bool& outUseOverridePos, std::string& outLabel) {
    if (!m_hasPendingCheckpoint) return false;
    outOverridePos = m_pendingCheckpointPos;
    outUseOverridePos = m_pendingCheckpointUseOverridePos;
    outLabel = m_pendingCheckpointLabel;
    m_hasPendingCheckpoint = false;
    return true;
}

void GameplaySystem::CommitCheckpoint(const CheckpointSnapshot& snap) {
    m_checkpoint = snap;
    m_checkpoint.valid = true;
    m_checkpoint.objective = m_scriptedObjective;
    m_checkpoint.markers = m_scriptedMarkers;
    m_checkpoint.levelEndUnlocked = m_levelEnds.empty() ? true : m_levelEnds.front().unlocked;
    m_checkpoint.triggeredZoneIds.clear();
    for (const TriggerZone& tz : m_triggers) {
        if (tz.triggeredOnce) m_checkpoint.triggeredZoneIds.push_back(tz.entityId);
    }
    m_checkpoint.usedInteractionIds.clear();
    for (const InteractionPointNode& ip : m_interactionPoints) {
        if (ip.used) m_checkpoint.usedInteractionIds.push_back(ip.entityId);
    }
    FPS_LOG_INFO("[CHECKPOINT] Saved '%s' at (%.1f, %.1f, %.1f)",
                 m_checkpoint.label.c_str(),
                 m_checkpoint.playerPos.x, m_checkpoint.playerPos.y, m_checkpoint.playerPos.z);
}

void GameplaySystem::RestoreFromCheckpoint(const CheckpointSnapshot& snap) {
    if (!snap.valid) return;
    m_checkpoint = snap;
    m_scriptedObjective = snap.objective;
    m_scriptedMarkers = snap.markers;
    SetLevelEndUnlocked(snap.levelEndUnlocked);
    m_runningActions.clear();
    m_scriptedBanner = {};
    m_radioComms = {};
    m_checkpointToast.active = true;
    m_checkpointToast.label = "CHECKPOINT RESTORED";
    m_checkpointToast.duration = 2.5f;
    m_checkpointToast.timer = 2.5f;

    for (TriggerZone& tz : m_triggers) {
        tz.triggeredOnce = (std::find(snap.triggeredZoneIds.begin(), snap.triggeredZoneIds.end(), tz.entityId) != snap.triggeredZoneIds.end());
        tz.playerInside = false;
    }
    for (InteractionPointNode& ip : m_interactionPoints) {
        ip.used = (std::find(snap.usedInteractionIds.begin(), snap.usedInteractionIds.end(), ip.entityId) != snap.usedInteractionIds.end());
    }
    FPS_LOG_INFO("[CHECKPOINT] Restored '%s'", snap.label.c_str());
}

void GameplaySystem::ApplyDoorUpdates(LevelData& level, LevelScene& levelScene, physics::PhysicsWorld& physics) {
    auto findMutEntity = [&](uint32_t id) -> LevelEntity* {
        for (LevelEntity& e : level.entities) {
            if (e.id == id) return &e;
        }
        return nullptr;
    };
    for (DoorRuntimeState& d : m_doors) {
        if (!d.dirty) continue;
        LevelEntity* ent = findMutEntity(d.entityId);
        if (!ent) {
            d.dirty = false;
            continue;
        }
        if (!d.baseCaptured) {
            d.basePos = ent->position;
            d.baseRotDeg = ent->rotationDeg;
            d.baseCaptured = true;
        }
        // Smoothstep easing for tactile mechanical door motion
        const float t = d.progress * d.progress * (3.0f - 2.0f * d.progress);
        ent->position = d.basePos + d.openOffset * t;
        ent->rotationDeg = d.baseRotDeg + d.openRotDeg * t;

        if (d.disableColliderWhenOpen) {
            const bool shouldDisable = (d.progress > 0.25f);
            if (shouldDisable != d.colliderCurrentlyDisabled) {
                levelScene.SetEntityCollidersEnabled(physics, d.entityId, !shouldDisable);
                d.colliderCurrentlyDisabled = shouldDisable;
            }
        }
        d.dirty = false;
    }
}

void GameplaySystem::RestoreDoorTransforms(LevelData& level) {
    for (DoorRuntimeState& d : m_doors) {
        if (!d.baseCaptured) continue;
        for (LevelEntity& ent : level.entities) {
            if (ent.id == d.entityId) {
                ent.position = d.basePos;
                ent.rotationDeg = d.baseRotDeg;
                break;
            }
        }
    }
}

void GameplaySystem::SpawnLootDrop(const glm::vec3& position, PickupKind kind) {
    // Pick first inactive slot, or recycle the oldest active slot
    size_t slot = 0;
    float minLife = 1e9f;
    for (size_t i = 0; i < m_lootDrops.size(); ++i) {
        if (!m_lootDrops[i].active) {
            slot = i;
            break;
        }
        if (m_lootDrops[i].lifetime < minLife) {
            minLife = m_lootDrops[i].lifetime;
            slot = i;
        }
    }
    LootDrop& d = m_lootDrops[slot];
    d.active = true;
    d.kind = kind;
    d.position = position;
    d.lifetime = 25.0f;
    d.animPhase = 0.0f;
}

void GameplaySystem::SpawnRandomLootDrop(const glm::vec3& position) {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    const float r = static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    PickupKind kind = PickupKind::AmmoBox;
    if (r < 0.40f)      kind = PickupKind::AmmoBox;
    else if (r < 0.70f) kind = PickupKind::ArmorPlate;
    else if (r < 0.90f) kind = PickupKind::Medkit;
    else                kind = PickupKind::GrenadePack;
    SpawnLootDrop(position, kind);
}

void GameplaySystem::DetonateBarrel(ExplosiveBarrelNode& barrel, physics::PhysicsWorld* physics) {
    if (!barrel.alive) return;
    barrel.alive = false;
    barrel.detonating = false;
    if (physics) {
        if (barrel.staticBodyId != 0) physics->SetBodyEnabled(barrel.staticBodyId, false);
        if (barrel.hitboxBodyId != 0) physics->SetBodyEnabled(barrel.hitboxBodyId, false);
    }
    const glm::vec3 expPos = barrel.position + glm::vec3{0.0f, 0.55f * barrel.scale.y, 0.0f};
    if (m_pendingDetonationCount < static_cast<int>(m_pendingDetonations.size())) {
        m_pendingDetonations[static_cast<size_t>(m_pendingDetonationCount++)] = {expPos, 6.5f, 135.0f};
    }
    FPS_LOG_INFO("[BARREL] Explosive barrel #%u detonated!", barrel.entityId);
    // Chain-detonate neighboring barrels within blast radius
    TriggerBarrelsInRadius(expPos, 6.5f, 0.18f);
}

bool GameplaySystem::ApplyBarrelHit(physics::PhysicsWorld& physics, uint32_t entityId, float damage) {
    for (ExplosiveBarrelNode& b : m_barrels) {
        if (!b.alive || b.entityId != entityId) continue;
        b.health = std::max(0.0f, b.health - damage);
        b.hitFlashTimer = 0.22f;
        if (b.health <= 0.0f) {
            DetonateBarrel(b, &physics);
        }
        return true;
    }
    return false;
}

void GameplaySystem::TriggerBarrelsInRadius(const glm::vec3& center, float radius, float chainDelaySec) {
    for (ExplosiveBarrelNode& b : m_barrels) {
        if (!b.alive || b.detonating) continue;
        const glm::vec3 bPos = b.position + glm::vec3{0.0f, 0.55f * b.scale.y, 0.0f};
        if (glm::length(bPos - center) <= radius) {
            b.detonating = true;
            b.fuseDelay = std::max(0.02f, chainDelaySec);
        }
    }
}

int GameplaySystem::ConsumeBarrelDetonations(ExplosiveBarrelDetonation* outExps, int maxCount) {
    const int n = std::min(m_pendingDetonationCount, maxCount);
    for (int i = 0; i < n; ++i) {
        if (outExps) outExps[i] = m_pendingDetonations[static_cast<size_t>(i)];
    }
    m_pendingDetonationCount = 0;
    return n;
}

int GameplaySystem::GetActiveLootDropCount() const {
    int count = 0;
    for (const LootDrop& d : m_lootDrops) {
        if (d.active) ++count;
    }
    return count;
}

int GameplaySystem::GetAliveBarrelCount() const {
    int count = 0;
    for (const ExplosiveBarrelNode& b : m_barrels) {
        if (b.alive) ++count;
    }
    return count;
}

GameplayStepEvents GameplaySystem::FixedUpdate(float fixedDt,
                                               const glm::vec3& playerPos,
                                               physics::PhysicsWorld* physics,
                                               const std::vector<EnemyAgent>* agents,
                                               const glm::vec3& playerForward,
                                               bool interactPressed) {
    GameplayStepEvents ev{};

    // 1. Static map pickups (respects per-entity PickupKind)
    for (PickupNode& p : m_pickups) {
        p.animPhase += fixedDt * 2.2f;
        if (!p.available) {
            p.respawnTimer -= fixedDt;
            if (p.respawnTimer <= 0.0f) {
                p.available = true;
                FPS_LOG_INFO("[PICKUP] Pickup #%u respawned.", p.entityId);
            }
            continue;
        }

        const float dist = glm::length(playerPos - p.position);
        if (dist < 1.65f) {
            p.available = false;
            p.respawnTimer = 12.0f;
            switch (p.kind) {
                case PickupKind::Medkit:
                    ev.pickedUpLoot = true;
                    ev.healthAdded += 40.0f;
                    ev.pickupLabel = "MEDKIT (+40 HP)";
                    break;
                case PickupKind::ArmorPlate:
                    ev.pickedUpLoot = true;
                    ev.armorAdded += 35.0f;
                    ev.pickupLabel = "ARMOR PLATE (+35 ARMOR)";
                    break;
                case PickupKind::AmmoBox:
                    ev.pickedUpLoot = true;
                    ev.ammoRefills += 1;
                    ev.pickupLabel = "AMMO BOX (+AMMO)";
                    break;
                case PickupKind::GrenadePack:
                    ev.pickedUpLoot = true;
                    ev.grenadesAdded += 1;
                    ev.pickupLabel = "FRAG PACK (+1 GRENADE)";
                    break;
                case PickupKind::Supply:
                default:
                    ev.pickedUpSupply = true;
                    ev.ammoRefills += 1;
                    ev.healthAdded += 35.0f;
                    ev.armorAdded += 25.0f;
                    ev.grenadesAdded += 1;
                    ev.pickupLabel = "SUPPLY CRATE (+AMMO, +HP, +ARMOR)";
                    break;
            }
            FPS_LOG_INFO("[PICKUP] Collected #%u (%s)", p.entityId, ev.pickupLabel ? ev.pickupLabel : "Supply");
        }
    }

    // 2. Pooled transient enemy loot drops
    for (LootDrop& d : m_lootDrops) {
        if (!d.active) continue;
        d.animPhase += fixedDt * 3.0f;
        d.lifetime -= fixedDt;
        if (d.lifetime <= 0.0f) {
            d.active = false;
            continue;
        }
        const float dist = glm::length(glm::vec2{playerPos.x - d.position.x, playerPos.z - d.position.z});
        if (dist < 1.60f && std::fabs(playerPos.y - d.position.y) < 2.2f) {
            d.active = false;
            ev.pickedUpLoot = true;
            switch (d.kind) {
                case PickupKind::Medkit:
                    ev.healthAdded += 40.0f;
                    ev.pickupLabel = "MEDKIT (+40 HP)";
                    break;
                case PickupKind::ArmorPlate:
                    ev.armorAdded += 35.0f;
                    ev.pickupLabel = "ARMOR PLATE (+35 ARMOR)";
                    break;
                case PickupKind::AmmoBox:
                    ev.ammoRefills += 1;
                    ev.pickupLabel = "AMMO BOX (+AMMO)";
                    break;
                case PickupKind::GrenadePack:
                    ev.grenadesAdded += 1;
                    ev.pickupLabel = "FRAG PACK (+1 GRENADE)";
                    break;
                case PickupKind::Supply:
                default:
                    ev.pickedUpSupply = true;
                    ev.ammoRefills += 1;
                    ev.healthAdded += 35.0f;
                    ev.armorAdded += 25.0f;
                    ev.grenadesAdded += 1;
                    ev.pickupLabel = "SUPPLY (+ALL)";
                    break;
            }
        }
    }

    // 3. Explosive barrel chain-detonation fuses & hit flashes
    for (ExplosiveBarrelNode& b : m_barrels) {
        if (!b.alive) continue;
        if (b.hitFlashTimer > 0.0f) b.hitFlashTimer = std::max(0.0f, b.hitFlashTimer - fixedDt);
        if (b.detonating) {
            b.fuseDelay -= fixedDt;
            if (b.fuseDelay <= 0.0f) {
                DetonateBarrel(b, physics);
            }
        }
    }

    // 4. Standard TriggerVolumes (scene transitions and/or Action Lists)
    for (TriggerZone& tz : m_triggers) {
        const glm::vec3 d = glm::abs(playerPos - tz.center);
        const bool inside = (d.x <= tz.halfExtents.x && d.y <= tz.halfExtents.y + 1.0f && d.z <= tz.halfExtents.z);
        if (inside && !tz.playerInside && (!tz.triggerOnce || !tz.triggeredOnce)) {
            tz.triggeredOnce = true;
            ev.enteredTrigger = true;
            ev.triggeredName = tz.name.c_str();
            ev.targetSceneName = tz.targetSceneName.empty() ? nullptr : tz.targetSceneName.c_str();
            ev.triggeredActionListId = tz.actionListId;
            if (tz.actionListId != 0) {
                TriggerActionList(tz.actionListId);
            }
            FPS_LOG_INFO("[TRIGGER] Entered zone '%s' (actionList=%u)", tz.name.c_str(), tz.actionListId);
        }
        tz.playerInside = inside;
    }

    // 4b. Interaction Points (player near + facing -> show prompt, press E to trigger Action List)
    m_activeInteraction = {};
    const float fwdLen = glm::length(playerForward);
    const glm::vec3 lookDir = (fwdLen > 1e-4f) ? (playerForward / fwdLen) : glm::vec3{0.0f, 0.0f, -1.0f};
    const glm::vec3 eyeApprox = playerPos + glm::vec3{0.0f, 1.55f, 0.0f};
    float bestScore = -1e9f;
    InteractionPointNode* bestIp = nullptr;
    for (InteractionPointNode& ip : m_interactionPoints) {
        ip.animPhase += fixedDt * 2.4f;
        if (ip.interactOnce && ip.used) continue;
        const glm::vec3 targetPt = ip.position + glm::vec3{0.0f, 1.0f, 0.0f};
        const glm::vec3 toIp = targetPt - eyeApprox;
        const float dist = glm::length(toIp);
        if (dist > ip.radius || dist < 1e-4f) continue;
        const float facingDot = glm::dot(lookDir, toIp / dist);
        if (facingDot < ip.cosMaxAngle) continue;
        const float score = facingDot - (dist / ip.radius) * 0.25f;
        if (score > bestScore) {
            bestScore = score;
            bestIp = &ip;
            m_activeInteraction.active = true;
            m_activeInteraction.entityId = ip.entityId;
            m_activeInteraction.prompt = ip.prompt;
            m_activeInteraction.worldPos = targetPt;
            m_activeInteraction.distance = dist;
        }
    }
    if (bestIp && interactPressed) {
        if (bestIp->interactOnce) bestIp->used = true;
        ev.interacted = true;
        ev.interactedEntityId = bestIp->entityId;
        ev.interactedPrompt = bestIp->prompt.c_str();
        if (bestIp->actionListId != 0) {
            TriggerActionList(bestIp->actionListId);
        }
        FPS_LOG_INFO("[INTERACT] Used '%s' (actionList=%u)", bestIp->name.c_str(), bestIp->actionListId);
    }

    // 4c. Execute active Action Lists in strict order respecting per-step wait times
    if (m_scriptedObjective.active && !m_scriptedObjective.persistent) {
        m_scriptedObjective.timer -= fixedDt;
        if (m_scriptedObjective.timer <= 0.0f) {
            m_scriptedObjective.active = false;
        }
    }
    if (m_scriptedBanner.active) {
        m_scriptedBanner.timer -= fixedDt;
        if (m_scriptedBanner.timer <= 0.0f) {
            m_scriptedBanner.active = false;
        }
    }
    if (m_radioComms.active) {
        m_radioComms.timer -= fixedDt;
        if (m_radioComms.timer <= 0.0f) {
            m_radioComms.active = false;
        }
    }
    if (m_checkpointToast.active) {
        m_checkpointToast.timer -= fixedDt;
        if (m_checkpointToast.timer <= 0.0f) {
            m_checkpointToast.active = false;
        }
    }
    if (m_activeCutscene.active) {
        const CutsceneSequence* activeCs = nullptr;
        for (const CutsceneSequence& cs : m_cutscenes) {
            if (cs.id == m_activeCutscene.cutsceneId) { activeCs = &cs; break; }
        }
        if (!activeCs || activeCs->keyframes.empty()) {
            m_activeCutscene.active = false;
        } else {
            const int prevIdx = m_activeCutscene.lastKeyframeIdx;
            m_activeCutscene.elapsedSec += fixedDt;
            EvaluateCutsceneAt(*activeCs, m_activeCutscene.elapsedSec, m_activeCutscene);
            if (m_activeCutscene.lastKeyframeIdx != prevIdx &&
                m_activeCutscene.lastKeyframeIdx >= 0 &&
                m_activeCutscene.lastKeyframeIdx < static_cast<int>(activeCs->keyframes.size())) {
                const auto& kf = activeCs->keyframes[static_cast<size_t>(m_activeCutscene.lastKeyframeIdx)];
                if (!kf.audioClipPath.empty()) {
                    m_hasPendingRadioAudio = true;
                    m_pendingRadioAudioPath = kf.audioClipPath;
                }
            }
            if (m_activeCutscene.elapsedSec >= m_activeCutscene.totalDurationSec) {
                FPS_LOG_INFO("[CUTSCENE] Finished '%s'", activeCs->name.c_str());
                m_activeCutscene.active = false;
            }
        }
    }
    for (DoorRuntimeState& d : m_doors) {
        const float target = d.targetOpen ? 1.0f : 0.0f;
        if (std::abs(d.progress - target) > 0.0005f) {
            const float step = fixedDt / std::max(0.05f, d.durationSec);
            if (d.progress < target) d.progress = std::min(target, d.progress + step);
            else d.progress = std::max(target, d.progress - step);
            d.dirty = true;
        }
    }
    for (auto it = m_runningActions.begin(); it != m_runningActions.end(); ) {
        const ActionList* al = nullptr;
        for (const ActionList& cand : m_actionLists) {
            if (cand.id == it->actionListId) { al = &cand; break; }
        }
        if (!al || it->stepIndex >= al->steps.size()) {
            it = m_runningActions.erase(it);
            continue;
        }

        if (it->waiting) {
            it->waitTimer -= fixedDt;
            if (it->waitTimer > 0.0f) {
                ++it;
                continue;
            }
            it->waiting = false;
        }

        // Execute current step, then advance to next step (allowing zero-wait steps to fire sequentially)
        int guard = 0;
        while (it->stepIndex < al->steps.size() && guard < 32) {
            ++guard;
            const ActionStep& st = al->steps[it->stepIndex];
            auto resolvePos = [&](uint32_t entId, const glm::vec3& fallback) -> glm::vec3 {
                if (entId != 0) {
                    auto f = m_entityWorldPositions.find(entId);
                    if (f != m_entityWorldPositions.end()) return f->second;
                }
                return fallback;
            };

            switch (st.type) {
                case ActionType::ShowObjectiveText: {
                    m_scriptedObjective.active = true;
                    m_scriptedObjective.title = st.text;
                    m_scriptedObjective.detail = st.subText;
                    m_scriptedObjective.persistent = (st.durationSec <= 0.01f);
                    m_scriptedObjective.timer = st.durationSec;
                    m_scriptedObjective.completed = false;
                    FPS_LOG_INFO("[ACTION] ShowObjectiveText: '%s'", st.text.c_str());
                    break;
                }
                case ActionType::AddObjectiveMarker: {
                    const glm::vec3 pos = resolvePos(st.targetEntityId, st.targetPosition);
                    const std::string mId = st.markerId.empty() ? st.markerLabel : st.markerId;
                    bool updated = false;
                    for (ScriptedMarker& m : m_scriptedMarkers) {
                        if (m.id == mId) {
                            m.label = st.markerLabel.empty() ? "OBJ" : st.markerLabel;
                            m.worldPos = pos;
                            m.kind = st.markerKind;
                            updated = true;
                            break;
                        }
                    }
                    if (!updated) {
                        m_scriptedMarkers.push_back({mId, st.markerLabel.empty() ? "OBJ" : st.markerLabel, pos, st.markerKind});
                    }
                    FPS_LOG_INFO("[ACTION] AddObjectiveMarker: '%s' at (%.1f, %.1f, %.1f)", mId.c_str(), pos.x, pos.y, pos.z);
                    break;
                }
                case ActionType::RemoveObjectiveMarker: {
                    if (st.markerId.empty()) {
                        m_scriptedMarkers.clear();
                    } else {
                        m_scriptedMarkers.erase(
                            std::remove_if(m_scriptedMarkers.begin(), m_scriptedMarkers.end(),
                                           [&](const ScriptedMarker& m) { return m.id == st.markerId; }),
                            m_scriptedMarkers.end());
                    }
                    FPS_LOG_INFO("[ACTION] RemoveObjectiveMarker: '%s'", st.markerId.c_str());
                    break;
                }
                case ActionType::ObjectiveComplete: {
                    m_scriptedObjective.active = true;
                    m_scriptedObjective.title = st.text.empty() ? "OBJECTIVE COMPLETE" : st.text;
                    m_scriptedObjective.detail = st.subText;
                    m_scriptedObjective.completed = true;
                    m_scriptedObjective.persistent = (st.durationSec <= 0.01f);
                    m_scriptedObjective.timer = st.durationSec;

                    m_scriptedBanner.active = true;
                    m_scriptedBanner.message = st.text.empty() ? "OBJECTIVE COMPLETE" : st.text;
                    m_scriptedBanner.duration = std::max(1.5f, st.durationSec > 0.0f ? st.durationSec : 3.5f);
                    m_scriptedBanner.timer = m_scriptedBanner.duration;
                    m_scriptedBanner.isCompletion = true;

                    if (st.unlockLevelEnd) {
                        SetLevelEndUnlocked(true);
                    }
                    FPS_LOG_INFO("[ACTION] ObjectiveComplete: '%s'", m_scriptedBanner.message.c_str());
                    break;
                }
                case ActionType::ShowDangerMessage: {
                    m_scriptedBanner.active = true;
                    m_scriptedBanner.message = st.text.empty() ? "DANGER!" : st.text;
                    m_scriptedBanner.duration = std::max(1.0f, st.durationSec);
                    m_scriptedBanner.timer = m_scriptedBanner.duration;
                    m_scriptedBanner.isCompletion = false;
                    FPS_LOG_INFO("[ACTION] ShowDangerMessage: '%s'", m_scriptedBanner.message.c_str());
                    break;
                }
                case ActionType::MoveAiToLocation: {
                    if (m_pendingAiMoveCount < static_cast<int>(m_pendingAiMoves.size())) {
                        AiMoveCommand cmd;
                        cmd.aiEntityId = st.aiEntityId;
                        cmd.filterTeam = st.aiFilterTeam;
                        cmd.destination = resolvePos(st.targetEntityId, st.targetPosition);
                        cmd.onlyIfNotEngaged = st.onlyIfNotEngaged;
                        m_pendingAiMoves[static_cast<size_t>(m_pendingAiMoveCount++)] = cmd;
                        FPS_LOG_INFO("[ACTION] MoveAiToLocation: aiId=%u team=%u onlyNotEngaged=%d dst=(%.1f,%.1f,%.1f)",
                                     cmd.aiEntityId, static_cast<unsigned>(cmd.filterTeam),
                                     cmd.onlyIfNotEngaged ? 1 : 0,
                                     cmd.destination.x, cmd.destination.y, cmd.destination.z);
                    }
                    break;
                }
                case ActionType::SpawnEnemies: {
                    if (m_pendingSpawnCmdCount < static_cast<int>(m_pendingSpawnCmds.size())) {
                        SpawnEnemiesCommand cmd;
                        cmd.spawnEntityId = st.aiEntityId;
                        cmd.filterTeam = st.aiFilterTeam;
                        m_pendingSpawnCmds[static_cast<size_t>(m_pendingSpawnCmdCount++)] = cmd;
                        FPS_LOG_INFO("[ACTION] SpawnEnemies: spawnEntityId=%u team=%u",
                                     cmd.spawnEntityId, static_cast<unsigned>(cmd.filterTeam));
                    }
                    break;
                }
                case ActionType::WaitForAreaClear: {
                    // Brief grace window so a preceding SpawnEnemies step has time to spawn agents
                    if (it->areaClearGraceTimer < 0.16f) {
                        it->areaClearGraceTimer += fixedDt;
                        guard = 32; // Pause this action list until next tick
                        continue;
                    }
                    int aliveMatching = 0;
                    if (agents) {
                        for (const EnemyAgent& a : *agents) {
                            if (!a.health.alive) continue;
                            if (st.aiEntityId != 0 && a.entityId != st.aiEntityId) continue;
                            const bool teamMatch = (st.aiFilterTeam == 2) ||
                                                   (st.aiFilterTeam == 0 && a.team == AgentTeam::Hostile) ||
                                                   (st.aiFilterTeam == 1 && a.team == AgentTeam::Friendly);
                            if (teamMatch) ++aliveMatching;
                        }
                    }
                    if (aliveMatching > 0) {
                        guard = 32; // Hold on WaitForAreaClear until area is cleared
                        continue;
                    }
                    it->areaClearGraceTimer = 0.0f;
                    FPS_LOG_INFO("[ACTION] WaitForAreaClear satisfied (aiId=%u team=%u)",
                                 st.aiEntityId, static_cast<unsigned>(st.aiFilterTeam));
                    break;
                }
                case ActionType::ToggleDoor: {
                    if (st.targetEntityId != 0) {
                        DoorRuntimeState* door = nullptr;
                        for (DoorRuntimeState& d : m_doors) {
                            if (d.entityId == st.targetEntityId) { door = &d; break; }
                        }
                        if (!door) {
                            DoorRuntimeState nd;
                            nd.entityId = st.targetEntityId;
                            m_doors.push_back(nd);
                            door = &m_doors.back();
                        }
                        door->openOffset = st.doorOffset;
                        door->openRotDeg = st.doorRotDeg;
                        door->targetOpen = st.doorOpen;
                        door->durationSec = std::max(0.1f, st.durationSec > 0.0f ? st.durationSec : 1.2f);
                        door->disableColliderWhenOpen = st.disableColliderWhenOpen;
                        door->dirty = true;
                        FPS_LOG_INFO("[ACTION] ToggleDoor: entity=%u open=%d dur=%.2fs",
                                     st.targetEntityId, st.doorOpen ? 1 : 0, door->durationSec);
                    }
                    break;
                }
                case ActionType::PlayRadioComms: {
                    m_radioComms.active = true;
                    m_radioComms.speaker = st.speakerName.empty() ? "OVERWATCH" : st.speakerName;
                    m_radioComms.message = st.text;
                    m_radioComms.duration = std::max(1.5f, st.durationSec > 0.0f ? st.durationSec : 4.5f);
                    m_radioComms.timer = m_radioComms.duration;
                    m_hasPendingRadioAudio = true;
                    m_pendingRadioAudioPath = st.audioClipPath;
                    FPS_LOG_INFO("[ACTION] PlayRadioComms [%s]: %s",
                                 m_radioComms.speaker.c_str(), m_radioComms.message.c_str());
                    break;
                }
                case ActionType::SetCheckpoint: {
                    m_hasPendingCheckpoint = true;
                    m_pendingCheckpointUseOverridePos = (st.targetEntityId != 0 || glm::length(st.targetPosition) > 0.01f);
                    m_pendingCheckpointPos = resolvePos(st.targetEntityId, st.targetPosition);
                    m_pendingCheckpointLabel = st.text.empty() ? "CHECKPOINT REACHED" : st.text;
                    m_checkpointToast.active = true;
                    m_checkpointToast.label = m_pendingCheckpointLabel;
                    m_checkpointToast.duration = std::max(1.5f, st.durationSec > 0.0f ? st.durationSec : 3.0f);
                    m_checkpointToast.timer = m_checkpointToast.duration;
                    FPS_LOG_INFO("[ACTION] SetCheckpoint: '%s'", m_pendingCheckpointLabel.c_str());
                    break;
                }
                case ActionType::PlayCutscene: {
                    if (!it->waitingForCutscene) {
                        if (StartCutscene(st.cutsceneId)) {
                            it->waitingForCutscene = true;
                            guard = 32;
                            continue;
                        }
                    } else if (m_activeCutscene.active && m_activeCutscene.cutsceneId == st.cutsceneId) {
                        guard = 32; // Hold Action List until cutscene finishes or is skipped
                        continue;
                    } else {
                        it->waitingForCutscene = false;
                    }
                    break;
                }
                case ActionType::StartWaveManager: {
                    StartWaveManager(st.targetEntityId, st.waveIndex);
                    break;
                }
            }

            ++it->stepIndex;
            if (it->stepIndex < al->steps.size() && al->steps[it->stepIndex].waitTimeSec > 0.0f) {
                it->waitTimer = al->steps[it->stepIndex].waitTimeSec;
                it->waiting = true;
                break;
            }
        }

        if (it->stepIndex >= al->steps.size()) {
            it = m_runningActions.erase(it);
        } else {
            ++it;
        }
    }

    // 4.5. Enemy Wave Managers (controlled wave spawning with maxConcurrent + start/end Action Lists)
    for (WaveManagerRuntime& wm : m_waveManagers) {
        if (!wm.running || wm.currentWaveIdx < 0 || wm.currentWaveIdx >= static_cast<int>(wm.waves.size())) {
            continue;
        }
        const EnemyWaveDef& w = wm.waves[static_cast<size_t>(wm.currentWaveIdx)];

        if (wm.startDelayTimer > 0.0f) {
            wm.startDelayTimer -= fixedDt;
            continue;
        }

        int aliveFromManager = 0;
        if (agents) {
            for (const EnemyAgent& a : *agents) {
                if (a.health.alive && a.waveManagerId == wm.entityId) {
                    ++aliveFromManager;
                }
            }
        }

        if (wm.spawnedInWave < w.totalEnemyCount) {
            if (wm.spawnTimer > 0.0f) {
                wm.spawnTimer -= fixedDt;
            }
            if (wm.spawnTimer <= 0.0f && aliveFromManager < std::max(1, w.maxConcurrent)) {
                if (m_pendingWaveSpawnCount < static_cast<int>(m_pendingWaveSpawns.size())) {
                    uint32_t spId = 0;
                    if (!w.spawnPointIds.empty()) {
                        spId = w.spawnPointIds[static_cast<size_t>(wm.nextSpawnCursor % static_cast<int>(w.spawnPointIds.size()))];
                    }
                    m_pendingWaveSpawns[static_cast<size_t>(m_pendingWaveSpawnCount++)] = {wm.entityId, spId};
                    ++wm.spawnedInWave;
                    ++wm.nextSpawnCursor;
                    wm.spawnTimer = std::max(0.15f, w.spawnIntervalSec);
                    wm.waveCheckGraceTimer = 0.25f;
                }
            }
        } else {
            if (wm.waveCheckGraceTimer > 0.0f) {
                wm.waveCheckGraceTimer -= fixedDt;
                continue;
            }
            if (aliveFromManager == 0) {
                FPS_LOG_INFO("[WAVEMANAGER] '%s' cleared wave %d ('%s')!",
                             wm.name.c_str(), wm.currentWaveIdx + 1, w.name.c_str());
                if (w.onWaveEndActionListId != 0) {
                    TriggerActionList(w.onWaveEndActionListId);
                }
                if (wm.currentWaveIdx + 1 < static_cast<int>(wm.waves.size())) {
                    if (wm.autoAdvance) {
                        StartWaveManager(wm.entityId, wm.currentWaveIdx + 1);
                    } else {
                        wm.running = false;
                    }
                } else {
                    wm.running = false;
                    wm.finished = true;
                    FPS_LOG_INFO("[WAVEMANAGER] '%s' completed ALL waves!", wm.name.c_str());
                    if (wm.allCompleteActionListId != 0) {
                        TriggerActionList(wm.allCompleteActionListId);
                    }
                }
            }
        }
    }

    // 5. Domination Objective Capture Zones
    ev.totalObjectives = static_cast<int>(m_objectives.size());
    for (ObjectiveZoneState& oz : m_objectives) {
        const glm::vec3 dp = glm::abs(playerPos - oz.center);
        oz.playerInside = (dp.x <= oz.halfExtents.x && dp.y <= oz.halfExtents.y + 1.5f && dp.z <= oz.halfExtents.z);

        int blueCount = oz.playerInside ? 1 : 0;
        int redCount = 0;
        if (agents) {
            for (const EnemyAgent& a : *agents) {
                if (!a.health.alive) continue;
                const glm::vec3 da = glm::abs(a.position - oz.center);
                if (da.x <= oz.halfExtents.x && da.y <= oz.halfExtents.y + 1.5f && da.z <= oz.halfExtents.z) {
                    if (a.team == AgentTeam::Friendly) ++blueCount;
                    else ++redCount;
                }
            }
        }

        oz.contested = (blueCount > 0 && redCount > 0);
        if (!oz.contested) {
            constexpr float kCaptureRate = 0.28f; // ~3.5s full neutral -> captured
            if (blueCount > 0) {
                oz.progress = std::min(1.0f, oz.progress + kCaptureRate * fixedDt * (1.0f + 0.25f * static_cast<float>(blueCount - 1)));
            } else if (redCount > 0) {
                oz.progress = std::max(-1.0f, oz.progress - kCaptureRate * fixedDt * (1.0f + 0.25f * static_cast<float>(redCount - 1)));
            }
        }

        const ObjectiveOwner prevOwner = oz.owner;
        if (oz.progress >= 1.0f) {
            oz.owner = ObjectiveOwner::Blue;
        } else if (oz.progress <= -1.0f) {
            oz.owner = ObjectiveOwner::Red;
        } else if (prevOwner == ObjectiveOwner::Blue && oz.progress <= 0.0f) {
            oz.owner = ObjectiveOwner::Neutral;
        } else if (prevOwner == ObjectiveOwner::Red && oz.progress >= 0.0f) {
            oz.owner = ObjectiveOwner::Neutral;
        }

        if (oz.owner != prevOwner) {
            if (oz.owner == ObjectiveOwner::Blue) {
                ++ev.blueObjectiveFlips;
                FPS_LOG_INFO("[OBJECTIVE] Zone %s captured by BLUE!", oz.label.c_str());
            } else if (oz.owner == ObjectiveOwner::Red) {
                ++ev.redObjectiveFlips;
                FPS_LOG_INFO("[OBJECTIVE] Zone %s captured by RED!", oz.label.c_str());
            }
        }

        if (oz.owner == ObjectiveOwner::Blue) ++ev.blueObjectivesOwned;
        else if (oz.owner == ObjectiveOwner::Red) ++ev.redObjectivesOwned;
    }

    // 6. Level End / Extraction Beacons
    for (LevelEndNode& le : m_levelEnds) {
        le.animPhase += fixedDt * 2.8f;
        const glm::vec3 d = glm::abs(playerPos - le.center);
        const bool inside = (d.x <= le.halfExtents.x && d.y <= le.halfExtents.y + 1.5f && d.z <= le.halfExtents.z);
        if (inside) {
            if (le.unlocked) {
                ev.reachedLevelEnd = true;
            } else {
                ev.levelEndLocked = true;
            }
        }
        le.playerInside = inside;
    }

    return ev;
}

void GameplaySystem::SubmitDraws(renderer::ForwardRenderer& renderer) const {
    // 1. Static map pickups (color-coded by PickupKind)
    for (const PickupNode& p : m_pickups) {
        if (!p.available) continue;
        const float bob = std::sin(p.animPhase) * 0.09f;
        glm::mat4 m = glm::translate(glm::mat4(1.0f), p.position + glm::vec3{0.0f, 0.25f + bob, 0.0f});
        m = glm::rotate(m, p.animPhase * 0.7f, glm::vec3{0.0f, 1.0f, 0.0f});
        glm::vec4 tint{1.0f, 0.92f, 0.35f, 1.0f};
        const renderer::Texture* tex = &m_crateTex;
        if (p.kind == PickupKind::Medkit)           { tint = {0.22f, 0.95f, 0.42f, 1.0f}; tex = &m_whiteTex; }
        else if (p.kind == PickupKind::ArmorPlate)  { tint = {0.24f, 0.82f, 1.0f, 1.0f};  tex = &m_whiteTex; }
        else if (p.kind == PickupKind::AmmoBox)     { tint = {1.0f, 0.86f, 0.25f, 1.0f};  tex = &m_whiteTex; }
        else if (p.kind == PickupKind::GrenadePack) { tint = {0.62f, 0.82f, 0.30f, 1.0f}; tex = &m_whiteTex; }
        renderer.Submit({
            .mesh = &m_crateMesh,
            .texture = tex,
            .model = m,
            .tint = tint
        });
    }

    // 2. Pooled enemy loot drops (color-coded & blinking during final 4s)
    for (const LootDrop& d : m_lootDrops) {
        if (!d.active) continue;
        if (d.lifetime < 4.0f && (static_cast<int>(d.lifetime * 8.0f) % 2 == 0)) continue;
        const float bob = std::sin(d.animPhase) * 0.08f;
        glm::mat4 m = glm::translate(glm::mat4(1.0f), d.position + glm::vec3{0.0f, 0.24f + bob, 0.0f});
        m = glm::rotate(m, d.animPhase * 0.9f, glm::vec3{0.0f, 1.0f, 0.0f});
        m = glm::scale(m, {0.62f, 0.62f, 0.62f});
        glm::vec4 tint{1.0f, 0.88f, 0.28f, 1.0f}; // Ammo (Yellow)
        if (d.kind == PickupKind::Medkit)           tint = {0.22f, 0.95f, 0.42f, 1.0f}; // Green
        else if (d.kind == PickupKind::ArmorPlate)  tint = {0.24f, 0.82f, 1.0f, 1.0f};  // Cyan
        else if (d.kind == PickupKind::GrenadePack) tint = {0.62f, 0.78f, 0.28f, 1.0f}; // Olive
        renderer.Submit({
            .mesh = &m_crateMesh,
            .texture = &m_whiteTex,
            .model = m,
            .tint = tint
        });
    }

    // 3. Explosive Barrels
    for (const ExplosiveBarrelNode& b : m_barrels) {
        if (!b.alive) continue;
        const float flash = std::clamp(b.hitFlashTimer / 0.22f, 0.0f, 1.0f);
        glm::mat4 m = glm::translate(glm::mat4(1.0f), b.position + glm::vec3{0.0f, 0.525f * b.scale.y, 0.0f});
        m = glm::scale(m, b.scale);
        const glm::vec4 baseCol = b.detonating
            ? glm::vec4{1.0f, 0.72f, 0.15f, 1.0f}
            : glm::vec4{0.96f, 0.24f, 0.18f, 1.0f};
        renderer.Submit({
            .mesh = &m_barrelMesh,
            .texture = &m_barrelTex,
            .model = m,
            .tint = glm::mix(baseCol, glm::vec4{1.0f, 1.0f, 1.0f, 1.0f}, flash * 0.75f)
        });
    }

    // 4. Domination Objective Zone 3D ground pads
    for (const ObjectiveZoneState& oz : m_objectives) {
        glm::vec4 col{0.72f, 0.75f, 0.80f, 1.0f}; // Neutral
        if (oz.contested)                           col = {1.0f, 0.82f, 0.18f, 1.0f}; // Contested Yellow
        else if (oz.owner == ObjectiveOwner::Blue)  col = {0.20f, 0.62f, 1.0f, 1.0f}; // Blue
        else if (oz.owner == ObjectiveOwner::Red)   col = {0.95f, 0.24f, 0.20f, 1.0f}; // Red

        glm::mat4 pad = glm::translate(glm::mat4(1.0f), glm::vec3{oz.center.x, oz.center.y + 0.04f, oz.center.z});
        pad = glm::scale(pad, {oz.halfExtents.x * 2.0f, 0.06f, oz.halfExtents.z * 2.0f});
        renderer.Submit({
            .mesh = &m_crateMesh,
            .texture = &m_whiteTex,
            .model = pad,
            .tint = col
        });
    }

    // 5. Level End / Extraction Beacons (only visible once unlocked so early objectives stay clean)
    for (const LevelEndNode& le : m_levelEnds) {
        if (!le.unlocked) continue;
        const float pulse = 0.72f + 0.28f * std::sin(le.animPhase * 2.0f);
        const glm::vec4 padCol = le.unlocked
            ? glm::vec4{0.14f, 0.94f, 0.44f, 0.85f}
            : glm::vec4{0.92f, 0.62f, 0.14f, 0.55f};
        const glm::vec4 beamCol = le.unlocked
            ? glm::vec4{0.20f, 1.0f, 0.52f, 0.32f * pulse}
            : glm::vec4{0.95f, 0.68f, 0.18f, 0.22f * pulse};

        glm::mat4 pad = glm::translate(glm::mat4(1.0f), glm::vec3{le.center.x, le.center.y + 0.05f, le.center.z});
        pad = glm::scale(pad, {le.halfExtents.x * 2.0f, 0.08f, le.halfExtents.z * 2.0f});
        renderer.Submit({.mesh = &m_crateMesh, .texture = &m_whiteTex, .model = pad, .tint = padCol});

        // Vertical extraction light beacon column
        glm::mat4 beam = glm::translate(glm::mat4(1.0f), glm::vec3{le.center.x, le.center.y + 2.8f, le.center.z});
        beam = glm::scale(beam, {0.55f, 5.6f, 0.55f});
        renderer.Submit({.mesh = &m_crateMesh, .texture = &m_whiteTex, .model = beam, .tint = beamCol});
    }

    // 6. Interaction Points (subtle pulsing cyan beacon so players notice usable objects)
    for (const InteractionPointNode& ip : m_interactionPoints) {
        if (ip.interactOnce && ip.used) continue;
        const float pulse = 0.65f + 0.35f * std::sin(ip.animPhase * 2.2f);
        const float bob = std::sin(ip.animPhase * 1.5f) * 0.08f;
        glm::mat4 nodeMat = glm::translate(glm::mat4(1.0f), ip.position + glm::vec3{0.0f, 0.95f + bob, 0.0f});
        nodeMat = glm::rotate(nodeMat, ip.animPhase * 0.8f, glm::vec3{0.0f, 1.0f, 0.0f});
        nodeMat = glm::rotate(nodeMat, glm::radians(45.0f), glm::vec3{1.0f, 0.0f, 1.0f});
        nodeMat = glm::scale(nodeMat, {0.42f, 0.42f, 0.42f});
        renderer.Submit({
            .mesh = &m_crateMesh,
            .texture = &m_whiteTex,
            .model = nodeMat,
            .tint = {0.22f, 0.88f, 1.0f, 0.55f + 0.35f * pulse}
        });
    }
}

} // namespace fps::scene
