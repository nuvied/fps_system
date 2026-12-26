#include "Renderer/Viewmodel.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/MaterialManager.h"
#include "Renderer/Model.h"
#include "Scene/ModelManager.h"
#include "Shooting/WeaponStateMachine.h"

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace fps::renderer {

bool Viewmodel::Initialize() {
    Destroy();

    m_metalTex.CreateGrayboxGrid(128, 0x3A404AFF, 0x22262DFF, 0x2F353EFF);
    m_armTex.CreateGrayboxGrid(128, 0x5A6454FF, 0x3D4439FF, 0x4E5748FF);

    m_armMesh = Mesh::CreateBox({0.07f, 0.07f, 0.34f}, 0.5f);

    // Pistol parts
    m_pistolSlide = Mesh::CreateBox({0.036f, 0.042f, 0.22f}, 0.3f);
    m_pistolGrip  = Mesh::CreateBox({0.032f, 0.11f,  0.055f}, 0.3f);

    // Rifle parts
    m_rifleReceiver = Mesh::CreateBox({0.052f, 0.075f, 0.36f}, 0.4f);
    m_rifleBarrel   = Mesh::CreateBox({0.022f, 0.022f, 0.32f}, 0.4f);
    m_rifleMag      = Mesh::CreateBox({0.034f, 0.14f,  0.065f}, 0.4f);

    // Sniper parts
    m_sniperBody   = Mesh::CreateBox({0.056f, 0.072f, 0.48f}, 0.5f);
    m_sniperBarrel = Mesh::CreateBox({0.024f, 0.024f, 0.52f}, 0.5f);
    m_sniperScope  = Mesh::CreateBox({0.042f, 0.042f, 0.24f}, 0.4f);
    return true;
}

void Viewmodel::Destroy() {
    m_armMesh.Destroy();
    m_pistolSlide.Destroy();
    m_pistolGrip.Destroy();
    m_rifleReceiver.Destroy();
    m_rifleBarrel.Destroy();
    m_rifleMag.Destroy();
    m_sniperBody.Destroy();
    m_sniperBarrel.Destroy();
    m_sniperScope.Destroy();
    m_metalTex.Destroy();
    m_armTex.Destroy();
    m_boundModelKey.clear();
    m_boundHandsModelKey.clear();
    m_lastSlot = -1;
    m_lastAmmoInMag = -1;
    m_oneShotTimer = 0.0f;
    m_inIdleAnim = false;
    m_pendingChargeAnim = false;
    m_bobPhase = 0.0f;
    m_idlePhase = 0.0f;
    m_bobWeight = 0.0f;
    m_sprintAlpha = 0.0f;
    m_crouchAlpha = 0.0f;
    m_landDip = 0.0f;
    m_wasGrounded = true;
    m_cameraBobOffset = glm::vec3{0.0f};
    m_weaponBobOffset = glm::vec3{0.0f};
    m_weaponBobRot = glm::vec3{0.0f};
    m_swayOffset = glm::vec2{0.0f};
    m_swayRot = glm::vec3{0.0f};
}

void Viewmodel::Update(float dt,
                       const shooting::WeaponStateMachine& weapons,
                       scene::ModelManager& models,
                       const ViewmodelMotionInput& motion) {
    // 1. Procedural FPS Head Bob, Weapon Bob, Landing Dip & Look/Strafe Sway
    {
        const float adsAlpha = weapons.HasActiveWeapon() ? weapons.GetAdsAlpha() : 0.0f;
        const float adsDamp = 1.0f - adsAlpha * 0.82f;
        const float smooth10 = 1.0f - std::exp(-10.0f * dt);
        const float smooth12 = 1.0f - std::exp(-12.0f * dt);

        // Idle breathing phase
        m_idlePhase += dt * 1.65f;
        if (m_idlePhase > 62.83185f) m_idlePhase -= 62.83185f;

        // Stride bob phase & weight
        const bool isMovingOnGround = motion.grounded && !motion.sliding && motion.horizontalSpeed > 0.35f;
        const float speedNorm = std::clamp(motion.horizontalSpeed / 7.5f, 0.0f, 1.45f);
        const float targetBobWeight = isMovingOnGround ? std::clamp(motion.horizontalSpeed / 5.5f, 0.0f, 1.35f) : 0.0f;
        m_bobWeight = glm::mix(m_bobWeight, targetBobWeight, smooth10);

        if (m_bobWeight > 0.005f) {
            const float strideFreq = motion.sprinting ? 12.2f : (motion.crouching ? 7.2f : 9.6f);
            m_bobPhase += dt * strideFreq * std::max(0.55f, speedNorm);
            if (m_bobPhase > 62.83185f) m_bobPhase -= 62.83185f;
        }

        // Landing dip on touchdown
        if (motion.grounded && !m_wasGrounded) {
            m_landDip = 1.0f;
        }
        m_wasGrounded = motion.grounded;
        m_landDip = std::max(0.0f, m_landDip - dt * 5.5f);
        const float landOffset = -std::sin(m_landDip * 3.14159265f) * 0.032f * adsDamp;

        // Camera head-bob (local right, up, forward)
        const float camAmp = m_bobWeight * (motion.crouching ? 0.55f : 1.0f) * (1.0f - adsAlpha * 0.75f);
        m_cameraBobOffset = glm::vec3{
            std::cos(m_bobPhase) * 0.018f * camAmp,
            std::sin(m_bobPhase * 2.0f) * 0.028f * camAmp + landOffset * 0.7f,
            0.0f
        };

        // Sprint & Crouch weapon pose blending (customizable per-weapon in Live Weapon Tuner)
        const bool wantSprintPose = motion.sprinting && isMovingOnGround && adsAlpha < 0.15f &&
                                    weapons.GetState() == shooting::WeaponState::Idle;
        m_sprintAlpha = glm::mix(m_sprintAlpha, wantSprintPose ? 1.0f : 0.0f, smooth10);

        const bool wantCrouchPose = motion.crouching && !wantSprintPose && adsAlpha < 0.25f;
        m_crouchAlpha = glm::mix(m_crouchAlpha, wantCrouchPose ? 1.0f : 0.0f, smooth10);

        glm::vec3 runOff{-0.035f, -0.030f, 0.015f};
        glm::vec3 runRotRad{-0.14f, 0.22f, 0.12f};
        glm::vec3 crouchOff{-0.025f, -0.020f, 0.010f};
        glm::vec3 crouchRotRad{0.0f, 0.0f, glm::radians(-6.0f)};
        if (weapons.HasActiveWeapon()) {
            const auto& vmPose = weapons.GetActiveWeapon().config.viewmodel;
            runOff = vmPose.runOffset;
            runRotRad = glm::radians(vmPose.runRotationDeg);
            crouchOff = vmPose.crouchOffset;
            crouchRotRad = glm::radians(vmPose.crouchRotationDeg);
        }

        // Weapon figure-8 bob + subtle breathing + sprint/crouch poses
        const float breathX = std::cos(m_idlePhase * 0.7f) * 0.0022f * adsDamp;
        const float breathY = std::sin(m_idlePhase) * 0.0030f * adsDamp;
        const float wpAmp = m_bobWeight * adsDamp;
        const float crouchPoseWeight = m_crouchAlpha * (1.0f - adsAlpha);
        m_weaponBobOffset = glm::vec3{
            std::cos(m_bobPhase) * 0.012f * wpAmp + breathX,
            std::sin(m_bobPhase * 2.0f) * 0.010f * wpAmp + breathY + landOffset,
            std::sin(m_bobPhase) * 0.005f * wpAmp
        } + runOff * m_sprintAlpha + crouchOff * crouchPoseWeight;
        m_weaponBobRot = glm::vec3{
            std::sin(m_bobPhase * 2.0f) * 0.014f * wpAmp,
            std::cos(m_bobPhase) * 0.014f * wpAmp,
            std::cos(m_bobPhase) * 0.022f * wpAmp
        } + runRotRad * m_sprintAlpha + crouchRotRad * crouchPoseWeight;

        // Mouse/look inertia weapon sway + strafe bank
        const float swayScale = 1.0f - adsAlpha * 0.76f;
        const float targetSwayX = std::clamp(-motion.lookDelta.x * 0.00055f, -0.028f, 0.028f) * swayScale
                                - motion.moveInput.x * 0.009f * swayScale;
        const float targetSwayY = std::clamp(motion.lookDelta.y * 0.00045f, -0.022f, 0.022f) * swayScale;
        m_swayOffset.x = glm::mix(m_swayOffset.x, targetSwayX, smooth12);
        m_swayOffset.y = glm::mix(m_swayOffset.y, targetSwayY, smooth12);

        const float targetPitch = std::clamp(motion.lookDelta.y * 0.0018f, -0.09f, 0.09f) * swayScale;
        const float targetYaw   = std::clamp(-motion.lookDelta.x * 0.0022f, -0.11f, 0.11f) * swayScale;
        const float targetRoll  = std::clamp(-motion.lookDelta.x * 0.0020f, -0.10f, 0.10f) * swayScale
                                - motion.moveInput.x * 0.042f * swayScale
                                + (motion.sliding ? 0.22f : 0.0f);
        m_swayRot.x = glm::mix(m_swayRot.x, targetPitch, smooth12);
        m_swayRot.y = glm::mix(m_swayRot.y, targetYaw, smooth12);
        m_swayRot.z = glm::mix(m_swayRot.z, targetRoll, smooth12);
    }

    if (!weapons.HasActiveWeapon()) {
        return;
    }

    const auto& active = weapons.GetActiveWeapon();
    const auto& vm = active.config.viewmodel;
    const int slot = weapons.GetActiveSlot();
    const auto state = weapons.GetState();

    // Update optional separate hands skeleton animator if configured
    if (!vm.handsModelPath.empty()) {
        if (const Model* hMdl = models.GetOrLoad(vm.handsModelPath, vm.handsTextureDir); hMdl && hMdl->HasSkinning()) {
            const std::string hKey = vm.handsModelPath + "|" + vm.handsTextureDir;
            if (m_boundHandsModelKey != hKey || m_lastSlot != slot) {
                m_boundHandsModelKey = hKey;
                m_handsAnimator.SetSkeleton(&hMdl->GetSkeleton());
                m_handsAnimator.SetSpeed(std::max(vm.animSpeed, 0.05f));
                if (!hMdl->GetSkeleton().clips.empty()) {
                    m_handsAnimator.Play(0, true);
                }
            }
            m_handsAnimator.SetSpeed(std::max(vm.animSpeed, 0.05f));
            m_handsAnimator.Update(dt);
        }
    }

    if (vm.modelPath.empty()) {
        m_lastSlot = slot;
        m_lastAmmoInMag = active.ammoInMag;
        m_lastState = state;
        return;
    }

    const Model* mdl = models.GetOrLoad(vm.modelPath, vm.textureDir);
    if (!mdl || !mdl->HasSkinning()) {
        m_lastSlot = slot;
        m_lastAmmoInMag = active.ammoInMag;
        m_lastState = state;
        return;
    }

    const std::string key = vm.modelPath + "|" + vm.textureDir;
    const auto& clips = mdl->GetSkeleton().clips;
    const int clipCount = static_cast<int>(clips.size());

    auto playClip = [&](int clipIdx, glm::vec2 range, bool loop, bool oneShot) {
        if (clipIdx < 0 || clipIdx >= clipCount) return;
        m_animator.PlayRange(clipIdx, range.x, range.y, loop);
        m_inIdleAnim = !oneShot;
        if (oneShot) {
            const float spd = std::max(vm.animSpeed, 0.1f);
            const float dur = (range.y > range.x + 0.0001f)
                ? (range.y - range.x)
                : clips[clipIdx].duration;
            m_oneShotTimer = dur / spd;
        } else {
            m_oneShotTimer = 0.0f;
        }
    };

    if (m_boundModelKey != key || m_lastSlot != slot) {
        m_boundModelKey = key;
        m_pendingChargeAnim = false;
        m_animator.SetSkeleton(&mdl->GetSkeleton());
        m_animator.SetSpeed(std::max(vm.animSpeed, 0.05f));
        if (vm.equipClipIndex >= 0 && vm.equipClipIndex < clipCount) {
            playClip(vm.equipClipIndex, vm.equipRange, false, true);
        } else if (vm.idleClipIndex >= 0 && vm.idleClipIndex < clipCount) {
            playClip(vm.idleClipIndex, vm.idleRange, true, false);
        }
        m_lastSlot = slot;
        m_lastAmmoInMag = active.ammoInMag;
        m_lastState = state;
    }

    m_animator.SetSpeed(std::max(vm.animSpeed, 0.05f));

    // Trigger Reload clip on entering Reloading (and queue separate Charge clip if mag was empty)
    if (state == shooting::WeaponState::Reloading && m_lastState != shooting::WeaponState::Reloading) {
        m_pendingChargeAnim = weapons.IsEmptyReload() && (vm.chargeClipIndex >= 0 && vm.chargeClipIndex < clipCount);
        if (vm.reloadClipIndex >= 0 && vm.reloadClipIndex < clipCount) {
            playClip(vm.reloadClipIndex, vm.reloadRange, false, true);
        } else if (m_pendingChargeAnim) {
            m_pendingChargeAnim = false;
            playClip(vm.chargeClipIndex, vm.chargeRange, false, true);
        }
    }
    // Trigger Equip clip on entering Equipping
    else if (state == shooting::WeaponState::Equipping && m_lastState != shooting::WeaponState::Equipping) {
        m_pendingChargeAnim = false;
        if (vm.equipClipIndex >= 0 && vm.equipClipIndex < clipCount) {
            playClip(vm.equipClipIndex, vm.equipRange, false, true);
        }
    }
    // Trigger Fire clip whenever a round is fired
    else if (slot == m_lastSlot && active.ammoInMag < m_lastAmmoInMag && m_lastAmmoInMag >= 0) {
        m_pendingChargeAnim = false;
        if (vm.fireClipIndex >= 0 && vm.fireClipIndex < clipCount) {
            playClip(vm.fireClipIndex, vm.fireRange, false, true);
        }
    }

    if (m_oneShotTimer > 0.0f) {
        m_oneShotTimer = std::max(0.0f, m_oneShotTimer - dt);
        if (m_oneShotTimer <= 0.0f) {
            if (m_pendingChargeAnim && vm.chargeClipIndex >= 0 && vm.chargeClipIndex < clipCount) {
                m_pendingChargeAnim = false;
                playClip(vm.chargeClipIndex, vm.chargeRange, false, true);
            } else if (state != shooting::WeaponState::Reloading) {
                if (vm.idleClipIndex >= 0 && vm.idleClipIndex < clipCount) {
                    m_animator.CrossFadeRange(vm.idleClipIndex, vm.idleRange.x, vm.idleRange.y, 0.10f, true);
                    m_inIdleAnim = true;
                }
            }
        }
    } else if (state == shooting::WeaponState::Idle || state == shooting::WeaponState::ADS) {
        if (vm.idleClipIndex >= 0 && vm.idleClipIndex < clipCount && !m_inIdleAnim) {
            m_animator.CrossFadeRange(vm.idleClipIndex, vm.idleRange.x, vm.idleRange.y, 0.10f, true);
            m_inIdleAnim = true;
        }
    }

    m_animator.Update(dt);
    m_lastSlot = slot;
    m_lastAmmoInMag = active.ammoInMag;
    m_lastState = state;
}

glm::mat4 Viewmodel::ComputeBaseMatrix(const shooting::WeaponStateMachine& weapons) const {
    if (!weapons.HasActiveWeapon()) {
        return glm::mat4(1.0f);
    }

    const auto& active = weapons.GetActiveWeapon();
    const auto& vmCfg = active.config.viewmodel;
    const float adsAlpha = weapons.GetAdsAlpha();

    const glm::vec3 hipOffset = active.config.handling.viewmodelOffset;
    const glm::vec3 adsOffset = vmCfg.adsOffset;
    glm::vec3 offset = glm::mix(hipOffset, adsOffset, adsAlpha);

    // Apply procedural weapon bob & look/strafe sway
    offset += m_weaponBobOffset;
    offset.x += m_swayOffset.x;
    offset.y += m_swayOffset.y;

    // Recoil kickback
    const float kick = weapons.GetViewmodelKick();
    offset.z += kick * 0.055f;
    offset.y += kick * 0.012f;

    float pitchTilt = kick * 0.14f + m_weaponBobRot.x + m_swayRot.x;
    float yawTilt   = m_weaponBobRot.y + m_swayRot.y;
    float rollTilt  = m_weaponBobRot.z + m_swayRot.z;

    // Procedural fallback tilt when no custom animation clip is mapped for the active state
    const auto state = weapons.GetState();
    const float prog = weapons.GetStateProgress();
    const bool hasCustomReload = !vmCfg.modelPath.empty() && vmCfg.reloadClipIndex >= 0;
    const bool hasCustomEquip = !vmCfg.modelPath.empty() && vmCfg.equipClipIndex >= 0;

    if (state == shooting::WeaponState::Reloading && !hasCustomReload) {
        const float wave = std::sin(prog * 3.14159265f);
        offset.y -= wave * 0.16f;
        pitchTilt -= wave * 0.55f;
        rollTilt += wave * 0.35f;
    } else if (state == shooting::WeaponState::Unequipping && !hasCustomEquip) {
        offset.y -= prog * 0.28f;
        pitchTilt -= prog * 0.5f;
    } else if (state == shooting::WeaponState::Equipping && !hasCustomEquip) {
        const float inv = 1.0f - prog;
        offset.y -= inv * 0.28f;
        pitchTilt -= inv * 0.5f;
    }

    glm::mat4 base(1.0f);
    base = glm::translate(base, offset);
    base = glm::rotate(base, yawTilt, glm::vec3{0.0f, 1.0f, 0.0f});
    base = glm::rotate(base, pitchTilt, glm::vec3{1.0f, 0.0f, 0.0f});
    base = glm::rotate(base, rollTilt, glm::vec3{0.0f, 0.0f, 1.0f});
    return base;
}

glm::vec3 Viewmodel::GetMuzzleViewSpacePos(const shooting::WeaponStateMachine& weapons) const {
    if (!weapons.HasActiveWeapon()) return {0.10f, -0.09f, -0.52f};
    const glm::mat4 base = ComputeBaseMatrix(weapons);
    const glm::vec3 localMuzzle = weapons.GetActiveWeapon().config.viewmodel.bulletSpawnOffset;
    return glm::vec3(base * glm::vec4(localMuzzle, 1.0f));
}

glm::vec3 Viewmodel::GetMuzzleWorldPos(const shooting::WeaponStateMachine& weapons,
                                       const glm::vec3& camPos,
                                       const glm::vec3& camRight,
                                       const glm::vec3& camUp,
                                       const glm::vec3& camForward) const {
    const glm::vec3 viewPos = GetMuzzleViewSpacePos(weapons);
    return camPos + camRight * viewPos.x + camUp * viewPos.y - camForward * viewPos.z;
}

glm::vec3 Viewmodel::GetShellEjectWorldPos(const shooting::WeaponStateMachine& weapons,
                                           const glm::vec3& camPos,
                                           const glm::vec3& camRight,
                                           const glm::vec3& camUp,
                                           const glm::vec3& camForward) const {
    if (!weapons.HasActiveWeapon()) return camPos + camRight * 0.22f - camUp * 0.12f + camForward * 0.25f;
    const glm::mat4 base = ComputeBaseMatrix(weapons);
    const glm::vec3 localEject = weapons.GetActiveWeapon().config.viewmodel.shellEjectOffset;
    const glm::vec3 viewPos = glm::vec3(base * glm::vec4(localEject, 1.0f));
    return camPos + camRight * viewPos.x + camUp * viewPos.y - camForward * viewPos.z;
}

glm::vec3 Viewmodel::GetShellEjectWorldDir(const shooting::WeaponStateMachine& weapons,
                                           const glm::vec3& camRight,
                                           const glm::vec3& camUp,
                                           const glm::vec3& camForward) const {
    if (!weapons.HasActiveWeapon()) return camRight;
    const glm::mat4 base = ComputeBaseMatrix(weapons);
    const glm::vec3 localDir = weapons.GetActiveWeapon().config.viewmodel.shellEjectDir;
    const glm::vec3 viewDir = glm::vec3(base * glm::vec4(localDir, 0.0f));
    const glm::vec3 worldDir = camRight * viewDir.x + camUp * viewDir.y - camForward * viewDir.z;
    const float len = glm::length(worldDir);
    return (len > 1e-4f) ? (worldDir / len) : camRight;
}

void Viewmodel::SubmitConfigDraws(ForwardRenderer& renderer,
                                  const shooting::WeaponConfig& cfg,
                                  const glm::mat4& baseMatrix,
                                  scene::ModelManager* models,
                                  MaterialManager* materials,
                                  bool asViewmodel,
                                  bool useLiveAnimator,
                                  const glm::mat4* customWeaponBones,
                                  int customWeaponBoneCount,
                                  const glm::mat4* customHandsBones,
                                  int customHandsBoneCount) const {
    const auto& vmCfg = cfg.viewmodel;
    const std::string& id = cfg.id;

    auto submitModelWithSlotOverrides = [&](const Model* mdl,
                                            const glm::mat4& modelWorld,
                                            const std::string& wholeMatPath,
                                            const std::vector<std::string>& slotOverrides,
                                            const glm::mat4* bonePtr,
                                            int boneCount) {
        if (!mdl) return;
        const GpuMaterial* wholeMat = (materials && !wholeMatPath.empty())
            ? materials->GetOrLoad(wholeMatPath) : nullptr;

        auto isSlotDeleted = [&](int slotIdx) -> bool {
            return slotIdx >= 0 &&
                   slotIdx < static_cast<int>(slotOverrides.size()) &&
                   slotOverrides[static_cast<size_t>(slotIdx)] == shooting::ViewmodelVisualConfig::kDeletedMaterialSlot;
        };
        auto resolveSlotMat = [&](int slotIdx) -> const GpuMaterial* {
            if (materials && slotIdx >= 0 && slotIdx < static_cast<int>(slotOverrides.size())) {
                const std::string& ov = slotOverrides[static_cast<size_t>(slotIdx)];
                if (!ov.empty() && ov != shooting::ViewmodelVisualConfig::kDeletedMaterialSlot) {
                    if (const GpuMaterial* m = materials->GetOrLoad(ov)) return m;
                }
            }
            return wholeMat;
        };

        auto emitCmd = [&](const SkinnedDrawCommand& cmd) {
            if (asViewmodel) renderer.SubmitViewmodelSkinned(cmd);
            else renderer.SubmitSkinned(cmd);
        };

        const auto& nodes = mdl->GetNodes();
        const auto& subs = mdl->GetSubMeshes();
        if (nodes.empty()) {
            for (size_t si = 0; si < subs.size(); ++si) {
                if (isSlotDeleted(subs[si].materialSlotIndex)) continue;
                SkinnedDrawCommand cmd{};
                cmd.modelAsset = mdl;
                cmd.model = modelWorld;
                cmd.tint = {1.0f, 1.0f, 1.0f, 1.0f};
                cmd.boneMatrices = bonePtr;
                cmd.boneCount = boneCount;
                cmd.subMeshIndex = static_cast<int>(si);
                cmd.materialOverride = resolveSlotMat(subs[si].materialSlotIndex);
                emitCmd(cmd);
            }
        } else {
            std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
            for (size_t ni = 0; ni < nodes.size(); ++ni) {
                const auto& nd = nodes[ni];
                const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                    ? nodeWorld[nd.parentIndex] : modelWorld;
                nodeWorld[ni] = pMat * nd.localMatrix;
                if (nd.subMeshIndices.empty() || nd.isColliderNode) continue;

                for (int subIdx : nd.subMeshIndices) {
                    if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
                    if (isSlotDeleted(subs[subIdx].materialSlotIndex)) continue;
                    SkinnedDrawCommand cmd{};
                    cmd.modelAsset = mdl;
                    cmd.model = subs[subIdx].isSkinned ? modelWorld : nodeWorld[ni];
                    cmd.tint = {1.0f, 1.0f, 1.0f, 1.0f};
                    cmd.boneMatrices = bonePtr;
                    cmd.boneCount = boneCount;
                    cmd.subMeshIndex = subIdx;
                    cmd.materialOverride = resolveSlotMat(subs[subIdx].materialSlotIndex);
                    emitCmd(cmd);
                }
            }
        }
    };

    // 1. Primary Weapon Model (Custom FBX/glTF or Procedural Graybox)
    bool drewCustomWeapon = false;
    if (models && !vmCfg.modelPath.empty()) {
        if (const Model* mdl = models->GetOrLoad(vmCfg.modelPath, vmCfg.textureDir)) {
            glm::mat4 modelWorld = baseMatrix;
            modelWorld = glm::rotate(modelWorld, glm::radians(vmCfg.rotationDeg.y), {0.0f, 1.0f, 0.0f});
            modelWorld = glm::rotate(modelWorld, glm::radians(vmCfg.rotationDeg.x), {1.0f, 0.0f, 0.0f});
            modelWorld = glm::rotate(modelWorld, glm::radians(vmCfg.rotationDeg.z), {0.0f, 0.0f, 1.0f});
            modelWorld = glm::scale(modelWorld, glm::vec3{std::max(vmCfg.scale, 0.001f)});

            const glm::mat4* bonePtr = nullptr;
            int boneCount = 0;
            if (mdl->HasSkinning()) {
                if (customWeaponBones && customWeaponBoneCount > 0) {
                    bonePtr = customWeaponBones;
                    boneCount = customWeaponBoneCount;
                } else if (useLiveAnimator && m_animator.GetBoneCount() > 0) {
                    bonePtr = m_animator.GetFinalBoneMatrices().data();
                    boneCount = m_animator.GetBoneCount();
                }
            }

            submitModelWithSlotOverrides(mdl, modelWorld, vmCfg.materialPath, vmCfg.materialSlotOverrides, bonePtr, boneCount);
            drewCustomWeapon = true;
        }
    }

    if (!drewCustomWeapon) {
        auto submitPart = [&](const Mesh& mesh, const Texture& tex, const glm::vec3& localPos, const glm::vec4& tint) {
            DrawCommand dc{};
            dc.mesh = &mesh;
            dc.texture = &tex;
            dc.model = glm::translate(baseMatrix, localPos);
            dc.tint = tint;
            dc.boundingRadius = 2.0f;
            if (asViewmodel) renderer.SubmitViewmodel(dc);
            else renderer.Submit(dc);
        };

        // Procedural fallback arm (only if no separate custom hands model is set)
        if (vmCfg.handsModelPath.empty()) {
            submitPart(m_armMesh, m_armTex, {0.05f, -0.09f, 0.22f}, {0.9f, 0.92f, 0.88f, 1.0f});
        }

        if (id == "pistol_m9") {
            submitPart(m_pistolSlide, m_metalTex, {0.0f, 0.01f, -0.02f}, {0.65f, 0.68f, 0.74f, 1.0f});
            submitPart(m_pistolGrip,  m_metalTex, {0.0f, -0.055f, 0.045f}, {0.32f, 0.34f, 0.38f, 1.0f});
        } else if (id == "sniper_m24") {
            submitPart(m_sniperBody,   m_metalTex, {0.0f, -0.01f, -0.05f}, {0.42f, 0.48f, 0.38f, 1.0f});
            submitPart(m_sniperBarrel, m_metalTex, {0.0f,  0.015f, -0.45f}, {0.26f, 0.28f, 0.32f, 1.0f});
            submitPart(m_sniperScope,  m_metalTex, {0.0f,  0.058f, -0.08f}, {0.18f, 0.20f, 0.24f, 1.0f});
            if (vmCfg.handsModelPath.empty()) {
                submitPart(m_armMesh, m_armTex, {-0.10f, -0.09f, 0.02f}, {0.88f, 0.90f, 0.86f, 1.0f});
            }
        } else {
            submitPart(m_rifleReceiver, m_metalTex, {0.0f, 0.0f, -0.04f}, {0.35f, 0.38f, 0.44f, 1.0f});
            submitPart(m_rifleBarrel,   m_metalTex, {0.0f, 0.012f, -0.34f}, {0.24f, 0.26f, 0.30f, 1.0f});
            submitPart(m_rifleMag,      m_metalTex, {0.0f, -0.095f, -0.06f}, {0.28f, 0.30f, 0.34f, 1.0f});
            if (vmCfg.handsModelPath.empty()) {
                submitPart(m_armMesh, m_armTex, {-0.09f, -0.085f, 0.04f}, {0.88f, 0.90f, 0.86f, 1.0f});
            }
        }
    }

    // 2. Optional Separate FPS Hands Model (with full multi-material slot overrides)
    if (models && !vmCfg.handsModelPath.empty()) {
        if (const Model* hMdl = models->GetOrLoad(vmCfg.handsModelPath, vmCfg.handsTextureDir)) {
            glm::mat4 handsWorld = baseMatrix;
            handsWorld = glm::translate(handsWorld, vmCfg.handsOffset);
            handsWorld = glm::rotate(handsWorld, glm::radians(vmCfg.handsRotationDeg.y), {0.0f, 1.0f, 0.0f});
            handsWorld = glm::rotate(handsWorld, glm::radians(vmCfg.handsRotationDeg.x), {1.0f, 0.0f, 0.0f});
            handsWorld = glm::rotate(handsWorld, glm::radians(vmCfg.handsRotationDeg.z), {0.0f, 0.0f, 1.0f});
            handsWorld = glm::scale(handsWorld, glm::vec3{std::max(vmCfg.handsScale, 0.001f)});

            const glm::mat4* hBonePtr = nullptr;
            int hBoneCount = 0;
            if (hMdl->HasSkinning()) {
                if (customHandsBones && customHandsBoneCount > 0) {
                    hBonePtr = customHandsBones;
                    hBoneCount = customHandsBoneCount;
                } else if (useLiveAnimator && m_handsAnimator.GetBoneCount() > 0) {
                    hBonePtr = m_handsAnimator.GetFinalBoneMatrices().data();
                    hBoneCount = m_handsAnimator.GetBoneCount();
                }
            }

            submitModelWithSlotOverrides(hMdl, handsWorld, vmCfg.handsMaterialPath, vmCfg.handsMaterialSlotOverrides, hBonePtr, hBoneCount);
        }
    }

    // 3. Custom Child Attachments / Sockets with optional 3D models
    if (models && !vmCfg.childSockets.empty()) {
        static const std::vector<std::string> kEmptySlots;
        for (const auto& sock : vmCfg.childSockets) {
            if (!sock.visible || sock.modelPath.empty()) continue;
            if (const Model* cMdl = models->GetOrLoad(sock.modelPath, "")) {
                glm::mat4 cWorld = baseMatrix;
                cWorld = glm::translate(cWorld, sock.position);
                cWorld = glm::rotate(cWorld, glm::radians(sock.rotationDeg.y), {0.0f, 1.0f, 0.0f});
                cWorld = glm::rotate(cWorld, glm::radians(sock.rotationDeg.x), {1.0f, 0.0f, 0.0f});
                cWorld = glm::rotate(cWorld, glm::radians(sock.rotationDeg.z), {0.0f, 0.0f, 1.0f});
                cWorld = glm::scale(cWorld, sock.scale);
                submitModelWithSlotOverrides(cMdl, cWorld, sock.materialPath, kEmptySlots, nullptr, 0);
            }
        }
    }
}

void Viewmodel::SubmitDraws(ForwardRenderer& renderer,
                            const shooting::WeaponStateMachine& weapons,
                            scene::ModelManager* models,
                            MaterialManager* materials) const {
    if (!weapons.HasActiveWeapon()) {
        return;
    }

    const auto& active = weapons.GetActiveWeapon();
    // Hide sniper mesh when fully scoped in
    if (active.config.id == "sniper_m24" && weapons.GetAdsAlpha() > 0.78f) {
        return;
    }

    const glm::mat4 base = ComputeBaseMatrix(weapons);
    SubmitConfigDraws(renderer, active.config, base, models, materials, true, true);
}

} // namespace fps::renderer
