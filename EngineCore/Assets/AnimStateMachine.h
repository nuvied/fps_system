#pragma once

#include "Assets/AnimationBlender.h"

#include <cstdint>

namespace fps::assets {

enum class AnimStateId : uint8_t {
    Idle   = 0,
    Walk   = 1,
    Run    = 2,
    Jump   = 3,
    Fire   = 4,
    Reload = 5,
    Death  = 6,
    Count
};

inline const char* GetAnimStateName(AnimStateId id) {
    switch (id) {
        case AnimStateId::Idle:   return "Idle";
        case AnimStateId::Walk:   return "Walk";
        case AnimStateId::Run:    return "Run";
        case AnimStateId::Jump:   return "Jump";
        case AnimStateId::Fire:   return "Fire";
        case AnimStateId::Reload: return "Reload";
        case AnimStateId::Death:  return "Death";
        default:                  return "Unknown";
    }
}

struct AnimParams {
    float speed = 0.0f;    // Normalized [0..1]
    bool grounded = true;
    bool firing = false;
    bool reloading = false;
    bool dead = false;
};

struct AnimStateConfig {
    int clipIndex = 0;
    bool loop = true;
    float speed = 1.0f;
    float fadeDuration = 0.16f;
};

class AnimStateMachine {
public:
    AnimStateMachine();

    void ConfigureState(AnimStateId state, int clipIndex, bool loop = true, float speed = 1.0f, float fadeDuration = 0.16f);
    void SetUpperBodyMask(const Skeleton& skeleton, int maskRootBoneIndex);
    void ClearUpperBodyMask();

    // Evaluates state transitions, cross-fades, and upper-body masked overlay into `outPose` (zero allocations)
    void Update(const Skeleton& skeleton, float dt, const AnimParams& params, SkeletonPose& outPose);

    [[nodiscard]] AnimStateId GetCurrentState() const { return m_currentState; }
    [[nodiscard]] bool IsBlending() const { return m_blendDuration > 0.0f && m_blendTimer < m_blendDuration; }
    [[nodiscard]] float GetBlendAlpha() const;

private:
    AnimStateId EvaluateDesiredBaseState(const AnimParams& params) const;
    static float AdvanceClipTime(const Skeleton& skeleton, int clipIndex, float time, float dt, float speed, bool loop);

    std::array<AnimStateConfig, static_cast<size_t>(AnimStateId::Count)> m_states{};

    AnimStateId m_currentState = AnimStateId::Idle;
    AnimStateId m_prevState = AnimStateId::Idle;
    float m_currentTime = 0.0f;
    float m_prevTime = 0.0f;
    float m_blendTimer = 0.0f;
    float m_blendDuration = 0.0f;

    // Optional upper-body masked layer (Fire / Reload over locomotion)
    bool m_hasUpperMask = false;
    std::array<float, kMaxBones> m_upperMask{};
    float m_upperWeight = 0.0f;
    float m_upperTime = 0.0f;
    AnimStateId m_upperState = AnimStateId::Fire;
};

} // namespace fps::assets
