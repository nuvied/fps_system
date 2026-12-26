#pragma once

#include "Assets/AnimationBlender.h"

#include <array>
#include <cstdint>

namespace fps::assets {

enum class AnimStateId : uint8_t {
    Idle            = 0,
    Walk            = 1,
    Run             = 2,
    Jump            = 3,
    Fire            = 4,
    Reload          = 5,
    Death           = 6,
    IdleRelaxed     = 7,
    Sprint          = 8,
    CrouchIdle      = 9,
    CrouchWalk      = 10,
    IdleToCrouch    = 11,
    CrouchToIdle    = 12,
    CoverPeekLeft   = 13,
    CoverPeekRight  = 14,
    CoverPeekUp     = 15,
    Vault           = 16,
    ThrowGrenade    = 17,
    Melee           = 18,
    HitReactCenter  = 19,
    HitReactLeft    = 20,
    HitReactRight   = 21,
    DeathAlt        = 22,
    Count
};

inline const char* GetAnimStateName(AnimStateId id) {
    switch (id) {
        case AnimStateId::Idle:           return "Idle";
        case AnimStateId::Walk:           return "Walk";
        case AnimStateId::Run:            return "Run";
        case AnimStateId::Jump:           return "Jump";
        case AnimStateId::Fire:           return "Fire";
        case AnimStateId::Reload:         return "Reload";
        case AnimStateId::Death:          return "Death";
        case AnimStateId::IdleRelaxed:    return "IdleRelaxed";
        case AnimStateId::Sprint:         return "Sprint";
        case AnimStateId::CrouchIdle:     return "CrouchIdle";
        case AnimStateId::CrouchWalk:     return "CrouchWalk";
        case AnimStateId::IdleToCrouch:   return "IdleToCrouch";
        case AnimStateId::CrouchToIdle:   return "CrouchToIdle";
        case AnimStateId::CoverPeekLeft:  return "CoverPeekLeft";
        case AnimStateId::CoverPeekRight: return "CoverPeekRight";
        case AnimStateId::CoverPeekUp:    return "CoverPeekUp";
        case AnimStateId::Vault:          return "Vault";
        case AnimStateId::ThrowGrenade:   return "ThrowGrenade";
        case AnimStateId::Melee:          return "Melee";
        case AnimStateId::HitReactCenter: return "HitReactCenter";
        case AnimStateId::HitReactLeft:   return "HitReactLeft";
        case AnimStateId::HitReactRight:  return "HitReactRight";
        case AnimStateId::DeathAlt:       return "DeathAlt";
        default:                          return "Unknown";
    }
}

enum class CoverPeekDir : uint8_t {
    None  = 0,
    Left  = 1,
    Right = 2,
    Up    = 3
};

// Bitmask of animation events/notifies emitted during Update()
enum AnimEventBits : uint32_t {
    AnimEvent_None           = 0,
    AnimEvent_ReloadComplete = 1u << 0,
    AnimEvent_GrenadeRelease = 1u << 1,
    AnimEvent_MeleeImpact    = 1u << 2,
    AnimEvent_VaultComplete  = 1u << 3,
    AnimEvent_DeathComplete  = 1u << 4,
    AnimEvent_Footstep       = 1u << 5
};

struct AnimParams {
    float speed = 0.0f;          // Normalized [0..1] horizontal speed
    float moveForward = 0.0f;    // Local forward velocity [-1..1] relative to facing yaw
    float moveRight = 0.0f;      // Local right velocity [-1..1] relative to facing yaw
    float aimPitchRad = 0.0f;    // Target aim elevation in radians (+up, -down)
    float aimYawRad = 0.0f;      // Target aim yaw offset in radians
    bool grounded = true;
    bool alert = true;           // False -> IdleRelaxed (gun down) when stationary
    bool crouching = false;      // Cover / crouched stance
    bool sprinting = false;      // Cover-to-cover sprint
    bool inCover = false;        // Currently positioned at cover
    CoverPeekDir coverPeek = CoverPeekDir::None;
    bool firing = false;
    bool reloading = false;
    bool dead = false;
};

struct AnimStateConfig {
    int clipIndex = -1;
    bool loop = true;
    float speed = 1.0f;
    float fadeDuration = 0.16f;
};

class AnimStateMachine {
public:
    AnimStateMachine();

    void ConfigureState(AnimStateId state, int clipIndex, bool loop = true, float speed = 1.0f, float fadeDuration = 0.16f);

    // Optional 4-way directional locomotion clips for Walk & Run (fwd/bwd/left/right)
    void SetWalkDirectionalClips(const DirectionalClips& clips) { m_walkDirClips = clips; }
    void SetRunDirectionalClips(const DirectionalClips& clips)  { m_runDirClips = clips; }

    // Upper-body bone mask (Spine and descendants) for Fire / Reload / Grenade / Melee / HitReact
    void SetUpperBodyMask(const Skeleton& skeleton, int maskRootBoneIndex);
    void ClearUpperBodyMask();

    // Procedural aim-offset bones (spine, chest, head); pass -1 to omit any slot
    void SetAimOffsetBones(int spineBoneIdx, int chestBoneIdx, int headBoneIdx);

    // Explicit one-shot combat action triggers (safe to call from AI / CombatSystem)
    void TriggerReload();
    void TriggerGrenadeThrow();
    void TriggerMelee();
    void TriggerVault();
    void TriggerHitReact(int direction = 0); // -1 = Left, 0 = Center, +1 = Right
    void TriggerDeath(int variantIndex = 0); // 0 = Death, 1 = DeathAlt

    // Resets all layers, timers, and pending events back to Idle
    void Reset();

    // Evaluates all 4 layers (Base Posture/Locomotion, Upper-Body Action, Hit-React, Aim Offset)
    // Zero heap allocations.
    void Update(const Skeleton& skeleton, float dt, const AnimParams& params, SkeletonPose& outPose);

    // State & Layer inspection
    [[nodiscard]] AnimStateId GetCurrentState() const { return m_currentState; }
    [[nodiscard]] AnimStateId GetUpperActionState() const { return m_upperState; }
    [[nodiscard]] float GetUpperActionWeight() const { return m_upperWeight; }
    [[nodiscard]] float GetUpperActionNormalizedTime() const { return m_upperNormTime; }
    [[nodiscard]] AnimStateId GetHitReactState() const { return m_hitReactState; }
    [[nodiscard]] float GetHitReactWeight() const { return m_hitReactWeight; }
    [[nodiscard]] bool IsBlending() const { return m_blendDuration > 0.0f && m_blendTimer < m_blendDuration; }
    [[nodiscard]] float GetBlendAlpha() const;

    // Gameplay synchronization queries for Cover Combat AI
    [[nodiscard]] bool IsReloading() const { return m_upperOneShotActive && m_upperState == AnimStateId::Reload; }
    [[nodiscard]] bool IsUpperActionBusy() const { return m_upperOneShotActive; }
    [[nodiscard]] bool IsVaulting() const { return m_vaultActive; }
    [[nodiscard]] bool IsMeleeing() const { return m_meleeActive; }
    [[nodiscard]] bool IsTransitioningPosture() const {
        return m_currentState == AnimStateId::IdleToCrouch || m_currentState == AnimStateId::CrouchToIdle;
    }

    // Events emitted during the most recent Update() (or accumulated until consumed)
    [[nodiscard]] uint32_t GetLastFrameEvents() const { return m_lastFrameEvents; }
    [[nodiscard]] uint32_t ConsumeEvents() {
        const uint32_t ev = m_pendingEvents;
        m_pendingEvents = AnimEvent_None;
        return ev;
    }

private:
    bool HasValidClip(const Skeleton& skeleton, AnimStateId state) const;
    float GetClipDuration(const Skeleton& skeleton, int clipIndex) const;
    AnimStateId EvaluateDesiredBaseState(const Skeleton& skeleton, const AnimParams& params) const;
    void SampleBaseStatePose(const Skeleton& skeleton, AnimStateId state, float stateTime,
                             float locoNormTime, const AnimParams& params, SkeletonPose& outPose) const;
    static float AdvanceClipTime(const Skeleton& skeleton, int clipIndex, float time, float dt, float speed, bool loop);

    std::array<AnimStateConfig, static_cast<size_t>(AnimStateId::Count)> m_states{};
    DirectionalClips m_walkDirClips{};
    DirectionalClips m_runDirClips{};

    // Layer 0: Base posture & directional locomotion
    AnimStateId m_currentState = AnimStateId::Idle;
    AnimStateId m_prevState = AnimStateId::Idle;
    float m_currentTime = 0.0f;
    float m_prevTime = 0.0f;
    float m_blendTimer = 0.0f;
    float m_blendDuration = 0.0f;
    float m_locoNormTime = 0.0f;
    bool m_wasCrouching = false;
    bool m_vaultActive = false;
    bool m_meleeActive = false;
    bool m_meleeImpactSent = false;
    bool m_deathEventSent = false;
    int m_deathVariant = 0;

    // Layer 1: Upper-body masked action overlay (Fire / Reload / ThrowGrenade / Melee)
    bool m_hasUpperMask = false;
    std::array<float, kMaxBones> m_upperMask{};
    float m_upperWeight = 0.0f;
    float m_upperTime = 0.0f;
    float m_upperNormTime = 0.0f;
    AnimStateId m_upperState = AnimStateId::Fire;
    bool m_upperOneShotActive = false;
    bool m_upperMidEventSent = false;

    // Layer 2: Hit-react / flinch impulse (masked upper-body)
    bool m_hitReactActive = false;
    AnimStateId m_hitReactState = AnimStateId::HitReactCenter;
    float m_hitReactTime = 0.0f;
    float m_hitReactWeight = 0.0f;

    // Layer 3: Procedural aim offset bones
    int m_aimSpineBone = -1;
    int m_aimChestBone = -1;
    int m_aimHeadBone = -1;

    // Events
    uint32_t m_lastFrameEvents = AnimEvent_None;
    uint32_t m_pendingEvents = AnimEvent_None;
};

} // namespace fps::assets
