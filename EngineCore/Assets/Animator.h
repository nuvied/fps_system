#pragma once

#include "Assets/AnimStateMachine.h"
#include "Assets/AnimationBlender.h"
#include "Assets/Skeleton.h"

#include <glm/mat4x4.hpp>
#include <array>

namespace fps::assets {

class Animator {
public:
    Animator();

    void SetSkeleton(const Skeleton* skeleton);
    void Play(int clipIndex, bool loop = true);
    void PlayRange(int clipIndex, float startSec, float endSec, bool loop = true);
    void CrossFade(int clipIndex, float fadeDurationSec, bool loop = true);
    void CrossFadeRange(int clipIndex, float startSec, float endSec, float fadeDurationSec, bool loop = true);

    void SetPlaying(bool playing) { m_playing = playing; }
    void SetSpeed(float speed) { m_speed = speed; }
    void SetTime(float timeSec);

    // Optional state-machine driven mode (Idle/Walk/Run/Jump/Fire/Reload/Death + upper-body mask)
    void SetUseStateMachine(bool enabled) { m_useStateMachine = enabled; }
    [[nodiscard]] bool IsUsingStateMachine() const { return m_useStateMachine; }
    AnimStateMachine& GetStateMachine() { return m_stateMachine; }
    const AnimStateMachine& GetStateMachine() const { return m_stateMachine; }
    void SetAnimParams(const AnimParams& params) { m_animParams = params; }
    [[nodiscard]] const AnimParams& GetAnimParams() const { return m_animParams; }

    // Zero-allocation per-frame skeletal evaluation
    void Update(float dt);

    [[nodiscard]] const std::array<glm::mat4, kMaxBones>& GetFinalBoneMatrices() const { return m_finalMatrices; }
    [[nodiscard]] int GetBoneCount() const { return m_boneCount; }
    [[nodiscard]] int GetActiveClipIndex() const { return m_clipIndex; }
    [[nodiscard]] bool IsPlaying() const { return m_playing; }
    [[nodiscard]] bool IsCrossFading() const { return m_fadeDuration > 0.0f && m_fadeTimer < m_fadeDuration; }
    [[nodiscard]] float GetCurrentTime() const { return m_currentTime; }
    [[nodiscard]] float GetSpeed() const { return m_speed; }

private:
    const Skeleton* m_skeleton = nullptr;
    int m_clipIndex = 0;
    int m_prevClipIndex = -1;
    int m_boneCount = 0;
    float m_currentTime = 0.0f;
    float m_prevTime = 0.0f;
    float m_rangeStart = 0.0f;
    float m_rangeEnd = 0.0f;
    float m_prevRangeStart = 0.0f;
    float m_prevRangeEnd = 0.0f;
    float m_fadeTimer = 0.0f;
    float m_fadeDuration = 0.0f;
    float m_speed = 1.0f;
    bool m_loop = true;
    bool m_playing = true;

    bool m_useStateMachine = false;
    AnimStateMachine m_stateMachine;
    AnimParams m_animParams{};

    SkeletonPose m_poseA{};
    SkeletonPose m_poseB{};
    SkeletonPose m_finalPose{};
    std::array<glm::mat4, kMaxBones> m_finalMatrices{};
};

} // namespace fps::assets
