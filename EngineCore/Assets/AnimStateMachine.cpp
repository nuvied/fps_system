#include "Assets/AnimStateMachine.h"

#include <algorithm>
#include <cmath>

namespace fps::assets {

namespace {

bool IsLocomotionState(AnimStateId s) {
    return s == AnimStateId::Walk || s == AnimStateId::Run ||
           s == AnimStateId::Sprint || s == AnimStateId::CrouchWalk;
}

} // namespace

AnimStateMachine::AnimStateMachine() {
    m_upperMask.fill(0.0f);
    for (auto& s : m_states) {
        s = {-1, true, 1.0f, 0.16f};
    }
    // Non-looping defaults for one-shot & terminal states
    m_states[static_cast<size_t>(AnimStateId::Death)].loop          = false;
    m_states[static_cast<size_t>(AnimStateId::DeathAlt)].loop       = false;
    m_states[static_cast<size_t>(AnimStateId::Reload)].loop         = false;
    m_states[static_cast<size_t>(AnimStateId::ThrowGrenade)].loop   = false;
    m_states[static_cast<size_t>(AnimStateId::Melee)].loop          = false;
    m_states[static_cast<size_t>(AnimStateId::Vault)].loop          = false;
    m_states[static_cast<size_t>(AnimStateId::IdleToCrouch)].loop   = false;
    m_states[static_cast<size_t>(AnimStateId::CrouchToIdle)].loop   = false;
    m_states[static_cast<size_t>(AnimStateId::HitReactCenter)].loop = false;
    m_states[static_cast<size_t>(AnimStateId::HitReactLeft)].loop   = false;
    m_states[static_cast<size_t>(AnimStateId::HitReactRight)].loop  = false;
}

void AnimStateMachine::Reset() {
    m_currentState = AnimStateId::Idle;
    m_prevState = AnimStateId::Idle;
    m_currentTime = 0.0f;
    m_prevTime = 0.0f;
    m_blendTimer = 0.0f;
    m_blendDuration = 0.0f;
    m_locoNormTime = 0.0f;
    m_wasCrouching = false;
    m_vaultActive = false;
    m_meleeActive = false;
    m_meleeImpactSent = false;
    m_deathEventSent = false;
    m_deathVariant = 0;

    m_upperWeight = 0.0f;
    m_upperTime = 0.0f;
    m_upperNormTime = 0.0f;
    m_upperState = AnimStateId::Fire;
    m_upperOneShotActive = false;
    m_upperMidEventSent = false;

    m_hitReactActive = false;
    m_hitReactState = AnimStateId::HitReactCenter;
    m_hitReactTime = 0.0f;
    m_hitReactWeight = 0.0f;

    m_lastFrameEvents = AnimEvent_None;
    m_pendingEvents = AnimEvent_None;
}

void AnimStateMachine::ConfigureState(AnimStateId state, int clipIndex, bool loop, float speed, float fadeDuration) {
    auto& cfg = m_states[static_cast<size_t>(state)];
    cfg.clipIndex = clipIndex;
    cfg.loop = loop;
    cfg.speed = speed;
    cfg.fadeDuration = std::max(0.0f, fadeDuration);
}

void AnimStateMachine::SetUpperBodyMask(const Skeleton& skeleton, int maskRootBoneIndex) {
    AnimationBlender::BuildSubtreeMask(skeleton, maskRootBoneIndex, m_upperMask);
    m_hasUpperMask = (maskRootBoneIndex >= 0);
}

void AnimStateMachine::ClearUpperBodyMask() {
    m_upperMask.fill(0.0f);
    m_hasUpperMask = false;
}

void AnimStateMachine::SetAimOffsetBones(int spineBoneIdx, int chestBoneIdx, int headBoneIdx) {
    m_aimSpineBone = spineBoneIdx;
    m_aimChestBone = chestBoneIdx;
    m_aimHeadBone = headBoneIdx;
}

void AnimStateMachine::TriggerReload() {
    if (m_currentState == AnimStateId::Death || m_currentState == AnimStateId::DeathAlt) return;
    if (m_upperOneShotActive && m_upperState == AnimStateId::Reload) return;
    m_upperState = AnimStateId::Reload;
    m_upperTime = 0.0f;
    m_upperNormTime = 0.0f;
    m_upperOneShotActive = true;
    m_upperMidEventSent = false;
}

void AnimStateMachine::TriggerGrenadeThrow() {
    if (m_currentState == AnimStateId::Death || m_currentState == AnimStateId::DeathAlt) return;
    m_upperState = AnimStateId::ThrowGrenade;
    m_upperTime = 0.0f;
    m_upperNormTime = 0.0f;
    m_upperOneShotActive = true;
    m_upperMidEventSent = false;
}

void AnimStateMachine::TriggerMelee() {
    if (m_currentState == AnimStateId::Death || m_currentState == AnimStateId::DeathAlt) return;
    if (m_meleeActive) return;
    m_meleeActive = true;
    m_meleeImpactSent = false;
    // Clear any upper-body action (e.g. reload/fire) so the full-body melee animation plays cleanly
    m_upperOneShotActive = false;
    m_upperWeight = 0.0f;
}

void AnimStateMachine::TriggerVault() {
    if (m_currentState == AnimStateId::Death || m_currentState == AnimStateId::DeathAlt) return;
    m_vaultActive = true;
}

void AnimStateMachine::TriggerHitReact(int direction) {
    if (m_currentState == AnimStateId::Death || m_currentState == AnimStateId::DeathAlt) return;
    if (direction < 0)      m_hitReactState = AnimStateId::HitReactLeft;
    else if (direction > 0) m_hitReactState = AnimStateId::HitReactRight;
    else                    m_hitReactState = AnimStateId::HitReactCenter;
    m_hitReactActive = true;
    m_hitReactTime = 0.0f;
}

void AnimStateMachine::TriggerDeath(int variantIndex) {
    m_deathVariant = (variantIndex & 1);
    m_deathEventSent = false;
}

bool AnimStateMachine::HasValidClip(const Skeleton& skeleton, AnimStateId state) const {
    const int idx = m_states[static_cast<size_t>(state)].clipIndex;
    return idx >= 0 && idx < static_cast<int>(skeleton.clips.size());
}

float AnimStateMachine::GetClipDuration(const Skeleton& skeleton, int clipIndex) const {
    if (clipIndex < 0 || clipIndex >= static_cast<int>(skeleton.clips.size())) {
        return 0.0f;
    }
    return skeleton.clips[clipIndex].duration;
}

AnimStateId AnimStateMachine::EvaluateDesiredBaseState(const Skeleton& skeleton, const AnimParams& params) const {
    if (params.dead) {
        if (m_deathVariant == 1 && HasValidClip(skeleton, AnimStateId::DeathAlt)) {
            return AnimStateId::DeathAlt;
        }
        return AnimStateId::Death;
    }

    if (m_vaultActive && HasValidClip(skeleton, AnimStateId::Vault)) {
        return AnimStateId::Vault;
    }

    if (m_meleeActive && HasValidClip(skeleton, AnimStateId::Melee)) {
        return AnimStateId::Melee;
    }

    if (!params.grounded && HasValidClip(skeleton, AnimStateId::Jump)) {
        return AnimStateId::Jump;
    }

    // Sprinting overrides crouch/cover posture transitions for crisp tactical dashes
    if (params.sprinting && params.speed >= 0.45f) {
        if (HasValidClip(skeleton, AnimStateId::Sprint)) {
            return AnimStateId::Sprint;
        }
        return AnimStateId::Run;
    }

    // Cover peeking states (when stationed at cover and leaning/popping out)
    if (params.inCover && params.coverPeek != CoverPeekDir::None && params.speed < 0.25f) {
        if (params.coverPeek == CoverPeekDir::Left && HasValidClip(skeleton, AnimStateId::CoverPeekLeft)) {
            return AnimStateId::CoverPeekLeft;
        }
        if (params.coverPeek == CoverPeekDir::Right && HasValidClip(skeleton, AnimStateId::CoverPeekRight)) {
            return AnimStateId::CoverPeekRight;
        }
        if (params.coverPeek == CoverPeekDir::Up) {
            if (HasValidClip(skeleton, AnimStateId::CoverPeekUp)) {
                return AnimStateId::CoverPeekUp;
            }
            // Pop up over low cover into standing combat-ready Idle
            return AnimStateId::Idle;
        }
        // Fallback for Left/Right peek without dedicated clip: standing combat Idle (procedural lean applied in Layer 3)
        return AnimStateId::Idle;
    }

    // Posture transition one-shots (Idle <-> Crouch)
    if (m_currentState == AnimStateId::IdleToCrouch && params.crouching) {
        const auto& cfg = m_states[static_cast<size_t>(AnimStateId::IdleToCrouch)];
        const float dur = GetClipDuration(skeleton, cfg.clipIndex);
        if (dur > 0.01f && m_currentTime < dur * 0.92f) {
            return AnimStateId::IdleToCrouch;
        }
    }
    if (m_currentState == AnimStateId::CrouchToIdle && !params.crouching) {
        const auto& cfg = m_states[static_cast<size_t>(AnimStateId::CrouchToIdle)];
        const float dur = GetClipDuration(skeleton, cfg.clipIndex);
        if (dur > 0.01f && m_currentTime < dur * 0.92f) {
            return AnimStateId::CrouchToIdle;
        }
    }

    // Crouch posture
    if (params.crouching) {
        if (!m_wasCrouching && params.speed < 0.25f && HasValidClip(skeleton, AnimStateId::IdleToCrouch)) {
            return AnimStateId::IdleToCrouch;
        }
        if (params.speed >= 0.12f && HasValidClip(skeleton, AnimStateId::CrouchWalk)) {
            return AnimStateId::CrouchWalk;
        }
        if (HasValidClip(skeleton, AnimStateId::CrouchIdle)) {
            return AnimStateId::CrouchIdle;
        }
        // Fallback if no crouch clip configured
        return (params.speed >= 0.12f) ? AnimStateId::Walk : AnimStateId::Idle;
    } else if (m_wasCrouching && params.speed < 0.25f && HasValidClip(skeleton, AnimStateId::CrouchToIdle)) {
        return AnimStateId::CrouchToIdle;
    }

    // Standing directional locomotion
    if (params.speed >= 0.65f) return AnimStateId::Run;
    if (params.speed >= 0.12f) return AnimStateId::Walk;

    // Stationary standing: relaxed (gun down) vs combat-alert Idle
    if (!params.alert && !params.firing && HasValidClip(skeleton, AnimStateId::IdleRelaxed)) {
        return AnimStateId::IdleRelaxed;
    }
    return AnimStateId::Idle;
}

float AnimStateMachine::AdvanceClipTime(const Skeleton& skeleton, int clipIndex, float time, float dt, float speed, bool loop) {
    if (clipIndex < 0 || clipIndex >= static_cast<int>(skeleton.clips.size())) {
        return 0.0f;
    }
    const float dur = skeleton.clips[clipIndex].duration;
    if (dur <= 0.0001f) {
        return 0.0f;
    }
    float next = time + dt * speed;
    if (loop) {
        next = std::fmod(next, dur);
        if (next < 0.0f) next += dur;
    } else {
        next = std::clamp(next, 0.0f, dur);
    }
    return next;
}

void AnimStateMachine::SampleBaseStatePose(const Skeleton& skeleton,
                                           AnimStateId state,
                                           float stateTime,
                                           float locoNormTime,
                                           const AnimParams& params,
                                           SkeletonPose& outPose) const {
    const float mf = (std::fabs(params.moveForward) > 0.001f || std::fabs(params.moveRight) > 0.001f)
        ? params.moveForward
        : 1.0f;
    const float mr = params.moveRight;

    if (state == AnimStateId::Walk && m_walkDirClips.HasAny()) {
        AnimationBlender::EvaluateDirectionalLocomotion(skeleton, m_walkDirClips, mf, mr, locoNormTime, outPose);
        return;
    }
    if (state == AnimStateId::Run && m_runDirClips.HasAny()) {
        AnimationBlender::EvaluateDirectionalLocomotion(skeleton, m_runDirClips, mf, mr, locoNormTime, outPose);
        return;
    }

    int clipIdx = m_states[static_cast<size_t>(state)].clipIndex;
    if (clipIdx < 0 || clipIdx >= static_cast<int>(skeleton.clips.size())) {
        // Fallback to Idle clip if state has no explicit clip
        clipIdx = m_states[static_cast<size_t>(AnimStateId::Idle)].clipIndex;
    }
    if (IsLocomotionState(state) && clipIdx >= 0 && clipIdx < static_cast<int>(skeleton.clips.size())) {
        const float dur = skeleton.clips[clipIdx].duration;
        float nt = locoNormTime - std::floor(locoNormTime);
        if (nt < 0.0f) nt += 1.0f;
        AnimationBlender::SampleClipPose(skeleton, clipIdx, nt * dur, outPose);
        return;
    }
    AnimationBlender::SampleClipPose(skeleton, clipIdx, stateTime, outPose);
}

void AnimStateMachine::Update(const Skeleton& skeleton, float dt, const AnimParams& params, SkeletonPose& outPose) {
    m_lastFrameEvents = AnimEvent_None;
    if (skeleton.bones.empty()) {
        return;
    }

    auto emitEvent = [&](uint32_t bit) {
        m_lastFrameEvents |= bit;
        m_pendingEvents |= bit;
    };

    // --- LAYER 0: Base Posture & Directional Locomotion ---
    const AnimStateId desired = EvaluateDesiredBaseState(skeleton, params);
    if (desired != m_currentState) {
        m_prevState = m_currentState;
        m_prevTime = m_currentTime;
        m_currentState = desired;
        m_currentTime = 0.0f;
        m_blendTimer = 0.0f;
        m_blendDuration = m_states[static_cast<size_t>(desired)].fadeDuration;
    }

    // Track crouch edge after transition evaluation
    if (m_currentState == AnimStateId::CrouchIdle || m_currentState == AnimStateId::CrouchWalk ||
        m_currentState == AnimStateId::IdleToCrouch) {
        m_wasCrouching = true;
    } else if (m_currentState != AnimStateId::CrouchToIdle) {
        m_wasCrouching = params.crouching;
    }

    const auto& curCfg = m_states[static_cast<size_t>(m_currentState)];
    if (IsLocomotionState(m_currentState)) {
        // Advance phase-locked normalized locomotion cycle & emit footstep notifies
        int refClip = curCfg.clipIndex;
        if (m_currentState == AnimStateId::Walk && m_walkDirClips.fwd >= 0) refClip = m_walkDirClips.fwd;
        if (m_currentState == AnimStateId::Run  && m_runDirClips.fwd >= 0)  refClip = m_runDirClips.fwd;
        const float dur = std::max(GetClipDuration(skeleton, refClip), 0.25f);
        const float prevNt = m_locoNormTime;
        // Scale playback rate slightly with speed so feet match ground movement
        const float speedScale = (m_currentState == AnimStateId::Sprint) ? 1.08f
                               : (m_currentState == AnimStateId::Run)    ? std::clamp(0.85f + params.speed * 0.30f, 0.85f, 1.25f)
                                                                         : std::clamp(0.75f + params.speed * 0.65f, 0.70f, 1.25f);
        const float stepNt = (dt * curCfg.speed * speedScale) / dur;
        m_locoNormTime = std::fmod(m_locoNormTime + stepNt, 1.0f);
        if (m_locoNormTime < 0.0f) m_locoNormTime += 1.0f;
        m_currentTime = m_locoNormTime * dur;

        if ((prevNt < 0.25f && m_locoNormTime >= 0.25f) ||
            (prevNt < 0.75f && m_locoNormTime >= 0.75f)) {
            emitEvent(AnimEvent_Footstep);
        }
    } else {
        m_currentTime = AdvanceClipTime(skeleton, curCfg.clipIndex, m_currentTime, dt, curCfg.speed, curCfg.loop);
    }

    // Check one-shot base state completions (Vault, Full-Body Melee, Death)
    if (m_meleeActive && !HasValidClip(skeleton, AnimStateId::Melee)) {
        // No melee clip configured: emit impact immediately so AI never stalls
        if (!m_meleeImpactSent) {
            m_meleeImpactSent = true;
            emitEvent(AnimEvent_MeleeImpact);
        }
        m_meleeActive = false;
    }

    if (m_currentState == AnimStateId::Vault) {
        const float dur = GetClipDuration(skeleton, curCfg.clipIndex);
        if (dur <= 0.01f || m_currentTime >= dur * 0.96f) {
            m_vaultActive = false;
            emitEvent(AnimEvent_VaultComplete);
        }
    } else if (m_currentState == AnimStateId::Melee) {
        const float dur = GetClipDuration(skeleton, curCfg.clipIndex);
        if (!m_meleeImpactSent && (dur <= 0.01f || m_currentTime >= dur * 0.45f)) {
            m_meleeImpactSent = true;
            emitEvent(AnimEvent_MeleeImpact);
        }
        if (dur <= 0.01f || m_currentTime >= dur * 0.94f) {
            m_meleeActive = false;
        }
    } else if (m_currentState == AnimStateId::Death || m_currentState == AnimStateId::DeathAlt) {
        const float dur = GetClipDuration(skeleton, curCfg.clipIndex);
        if (!m_deathEventSent && (dur <= 0.01f || m_currentTime >= dur * 0.96f)) {
            m_deathEventSent = true;
            emitEvent(AnimEvent_DeathComplete);
        }
    }

    SkeletonPose curPose;
    SampleBaseStatePose(skeleton, m_currentState, m_currentTime, m_locoNormTime, params, curPose);

    if (m_blendDuration > 0.0001f && m_blendTimer < m_blendDuration) {
        m_blendTimer = std::min(m_blendDuration, m_blendTimer + dt);
        const auto& prevCfg = m_states[static_cast<size_t>(m_prevState)];
        if (!IsLocomotionState(m_prevState)) {
            m_prevTime = AdvanceClipTime(skeleton, prevCfg.clipIndex, m_prevTime, dt, prevCfg.speed, prevCfg.loop);
        }

        SkeletonPose prevPose;
        SampleBaseStatePose(skeleton, m_prevState, m_prevTime, m_locoNormTime, params, prevPose);

        // Smoothstep easing for natural transitions
        const float t = std::clamp(m_blendTimer / m_blendDuration, 0.0f, 1.0f);
        const float alpha = t * t * (3.0f - 2.0f * t);
        AnimationBlender::BlendPoses(prevPose, curPose, alpha, outPose);
    } else {
        outPose = curPose;
    }

    // Clear upper layers immediately on death
    if (params.dead) {
        m_meleeActive = false;
        m_meleeImpactSent = false;
        m_upperWeight = 0.0f;
        m_upperOneShotActive = false;
        m_hitReactActive = false;
        m_hitReactWeight = 0.0f;
        return;
    }

    // --- LAYER 1: Upper-Body Masked Action Layer (Reload / Grenade / Fire) ---
    if (m_hasUpperMask && !m_vaultActive && !m_meleeActive) {
        // Also support bool `params.reloading` for backwards compatibility
        if (params.reloading && !m_upperOneShotActive) {
            TriggerReload();
        }

        if (m_upperOneShotActive) {
            const auto& uCfg = m_states[static_cast<size_t>(m_upperState)];
            const float dur = GetClipDuration(skeleton, uCfg.clipIndex);
            if (dur <= 0.01f) {
                // No clip configured: emit completion event immediately so AI never stalls
                if (m_upperState == AnimStateId::Reload)            emitEvent(AnimEvent_ReloadComplete);
                else if (m_upperState == AnimStateId::ThrowGrenade) emitEvent(AnimEvent_GrenadeRelease);
                else if (m_upperState == AnimStateId::Melee)        emitEvent(AnimEvent_MeleeImpact);
                m_upperOneShotActive = false;
            } else {
                m_upperTime = AdvanceClipTime(skeleton, uCfg.clipIndex, m_upperTime, dt, uCfg.speed, false);
                m_upperNormTime = std::clamp(m_upperTime / dur, 0.0f, 1.0f);

                // Mid-clip tactical notifies
                if (!m_upperMidEventSent) {
                    if (m_upperState == AnimStateId::ThrowGrenade && m_upperNormTime >= 0.55f) {
                        m_upperMidEventSent = true;
                        emitEvent(AnimEvent_GrenadeRelease);
                    } else if (m_upperState == AnimStateId::Melee && m_upperNormTime >= 0.45f) {
                        m_upperMidEventSent = true;
                        emitEvent(AnimEvent_MeleeImpact);
                    }
                }

                // Ramp weight in quickly, then blend smoothly out over final 12%
                if (m_upperNormTime >= 0.88f) {
                    const float outT = std::clamp((1.0f - m_upperNormTime) / 0.12f, 0.0f, 1.0f);
                    m_upperWeight = std::min(m_upperWeight, outT);
                } else {
                    m_upperWeight = std::min(1.0f, m_upperWeight + dt * 10.0f);
                }

                if (m_upperNormTime >= 0.96f) {
                    if (m_upperState == AnimStateId::Reload) {
                        emitEvent(AnimEvent_ReloadComplete);
                    }
                    m_upperOneShotActive = false;
                }
            }
        } else if (params.firing && HasValidClip(skeleton, AnimStateId::Fire)) {
            if (m_upperState != AnimStateId::Fire || m_upperWeight <= 0.01f) {
                m_upperState = AnimStateId::Fire;
                m_upperTime = 0.0f;
            }
            const auto& uCfg = m_states[static_cast<size_t>(AnimStateId::Fire)];
            m_upperTime = AdvanceClipTime(skeleton, uCfg.clipIndex, m_upperTime, dt, uCfg.speed, uCfg.loop);
            const float dur = std::max(GetClipDuration(skeleton, uCfg.clipIndex), 0.01f);
            m_upperNormTime = std::clamp(m_upperTime / dur, 0.0f, 1.0f);
            m_upperWeight = std::min(1.0f, m_upperWeight + dt * 10.0f);
        } else {
            m_upperWeight = std::max(0.0f, m_upperWeight - dt * 7.0f);
            if (m_upperWeight > 0.001f && HasValidClip(skeleton, m_upperState)) {
                const auto& uCfg = m_states[static_cast<size_t>(m_upperState)];
                m_upperTime = AdvanceClipTime(skeleton, uCfg.clipIndex, m_upperTime, dt, uCfg.speed, uCfg.loop);
            }
        }

        if (m_upperWeight > 0.001f && HasValidClip(skeleton, m_upperState)) {
            const auto& uCfg = m_states[static_cast<size_t>(m_upperState)];
            SkeletonPose upperPose;
            AnimationBlender::SampleClipPose(skeleton, uCfg.clipIndex, m_upperTime, upperPose);
            SkeletonPose blended;
            AnimationBlender::BlendPosesMasked(outPose, upperPose, m_upperWeight, m_upperMask, blended);
            outPose = blended;
        }
    }

    // --- LAYER 2: Hit-React / Flinch Impulse (Masked Upper-Body) ---
    if (m_hasUpperMask && m_hitReactActive) {
        AnimStateId hrState = m_hitReactState;
        if (!HasValidClip(skeleton, hrState)) hrState = AnimStateId::HitReactCenter;

        if (!HasValidClip(skeleton, hrState)) {
            m_hitReactActive = false;
            m_hitReactWeight = 0.0f;
        } else {
            const auto& hrCfg = m_states[static_cast<size_t>(hrState)];
            const float clipDur = std::max(GetClipDuration(skeleton, hrCfg.clipIndex), 0.15f);
            const float playDur = std::min(clipDur, 0.45f);
            m_hitReactTime += dt * hrCfg.speed;
            const float nt = std::clamp(m_hitReactTime / playDur, 0.0f, 1.0f);

            // Fast attack (0..15%), punchy hold, smooth decay (55..100%)
            if (nt < 0.15f) {
                m_hitReactWeight = (nt / 0.15f) * 0.72f;
            } else if (nt < 0.55f) {
                m_hitReactWeight = 0.72f;
            } else {
                m_hitReactWeight = ((1.0f - nt) / 0.45f) * 0.72f;
            }

            if (m_hitReactWeight > 0.001f) {
                SkeletonPose hrPose;
                AnimationBlender::SampleClipPose(skeleton, hrCfg.clipIndex,
                                                 std::min(m_hitReactTime, clipDur), hrPose);
                SkeletonPose blended;
                AnimationBlender::BlendPosesMasked(outPose, hrPose, m_hitReactWeight, m_upperMask, blended);
                outPose = blended;
            }

            if (nt >= 1.0f) {
                m_hitReactActive = false;
                m_hitReactWeight = 0.0f;
            }
        }
    }

    // --- LAYER 3: Procedural Aim Offset (Pitch / Yaw + Cover Peek Lean) ---
    if (!m_vaultActive && !m_meleeActive && !params.sprinting) {
        float effPitch = params.aimPitchRad;
        float effYaw = params.aimYawRad;

        // Subtle procedural lean out when peeking Left/Right without dedicated peek clips
        if (params.inCover && params.coverPeek == CoverPeekDir::Left &&
            !HasValidClip(skeleton, AnimStateId::CoverPeekLeft)) {
            effYaw += 0.24f;
        } else if (params.inCover && params.coverPeek == CoverPeekDir::Right &&
                   !HasValidClip(skeleton, AnimStateId::CoverPeekRight)) {
            effYaw -= 0.24f;
        }

        const float aimWeight = (1.0f - m_hitReactWeight * 0.6f) *
                                (m_upperOneShotActive && m_upperState != AnimStateId::Fire ? 0.35f : 1.0f);
        AnimationBlender::ApplyProceduralAimOffset(
            outPose, m_aimSpineBone, m_aimChestBone, m_aimHeadBone, effPitch, effYaw, aimWeight);
    }
}

float AnimStateMachine::GetBlendAlpha() const {
    if (m_blendDuration <= 0.0001f) return 1.0f;
    return std::clamp(m_blendTimer / m_blendDuration, 0.0f, 1.0f);
}

} // namespace fps::assets
