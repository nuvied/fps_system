#include "Assets/Animator.h"

#include <algorithm>
#include <cmath>

namespace fps::assets {

Animator::Animator() {
    m_finalMatrices.fill(glm::mat4(1.0f));
}

void Animator::SetSkeleton(const Skeleton* skeleton) {
    m_skeleton = skeleton;
    m_boneCount = skeleton ? std::min(static_cast<int>(skeleton->bones.size()), kMaxBones) : 0;
    m_clipIndex = 0;
    m_prevClipIndex = -1;
    m_currentTime = 0.0f;
    m_prevTime = 0.0f;
    m_fadeTimer = 0.0f;
    m_fadeDuration = 0.0f;
    m_finalMatrices.fill(glm::mat4(1.0f));

    if (skeleton && !skeleton->clips.empty()) {
        const int numClips = static_cast<int>(skeleton->clips.size());
        m_stateMachine.ConfigureState(AnimStateId::Idle, 0, true, 1.0f, 0.2f);
        m_stateMachine.ConfigureState(AnimStateId::Walk, std::min(1, numClips - 1), true, 1.0f, 0.2f);
        m_stateMachine.ConfigureState(AnimStateId::Run,  std::min(1, numClips - 1), true, 1.4f, 0.18f);
        m_stateMachine.ConfigureState(AnimStateId::Fire, std::min(1, numClips - 1), true, 1.5f, 0.10f);
    }

    Update(0.0f);
}

void Animator::Play(int clipIndex, bool loop) {
    if (!m_skeleton || m_skeleton->clips.empty()) {
        m_clipIndex = 0;
        return;
    }
    m_clipIndex = std::clamp(clipIndex, 0, static_cast<int>(m_skeleton->clips.size()) - 1);
    m_prevClipIndex = -1;
    m_fadeDuration = 0.0f;
    m_fadeTimer = 0.0f;
    m_loop = loop;
    m_currentTime = 0.0f;
    m_playing = true;
    Update(0.0f);
}

void Animator::CrossFade(int clipIndex, float fadeDurationSec, bool loop) {
    if (!m_skeleton || m_skeleton->clips.empty()) {
        return;
    }
    const int clamped = std::clamp(clipIndex, 0, static_cast<int>(m_skeleton->clips.size()) - 1);
    if (clamped == m_clipIndex && m_fadeDuration <= 0.0f) {
        return;
    }
    if (fadeDurationSec <= 0.001f) {
        Play(clamped, loop);
        return;
    }

    m_prevClipIndex = m_clipIndex;
    m_prevTime = m_currentTime;
    m_clipIndex = clamped;
    m_currentTime = 0.0f;
    m_fadeDuration = fadeDurationSec;
    m_fadeTimer = 0.0f;
    m_loop = loop;
    m_playing = true;
}

void Animator::SetTime(float timeSec) {
    m_currentTime = std::max(0.0f, timeSec);
    Update(0.0f);
}

void Animator::Update(float dt) {
    if (!m_skeleton || m_boneCount <= 0) {
        return;
    }

    if (m_useStateMachine) {
        m_stateMachine.Update(*m_skeleton, m_playing ? dt * m_speed : 0.0f, m_animParams, m_finalPose);
        AnimationBlender::ComputeSkinningMatrices(*m_skeleton, m_finalPose, m_finalMatrices);
        return;
    }

    auto advanceTime = [&](int clipIdx, float curT) -> float {
        if (clipIdx < 0 || clipIdx >= static_cast<int>(m_skeleton->clips.size())) return 0.0f;
        const float dur = m_skeleton->clips[clipIdx].duration;
        if (!m_playing || dur <= 0.0001f) return curT;
        float next = curT + dt * m_speed;
        if (m_loop) {
            next = std::fmod(next, dur);
            if (next < 0.0f) next += dur;
        } else {
            next = std::clamp(next, 0.0f, dur);
        }
        return next;
    };

    m_currentTime = advanceTime(m_clipIndex, m_currentTime);
    AnimationBlender::SampleClipPose(*m_skeleton, m_clipIndex, m_currentTime, m_poseB);

    if (m_prevClipIndex >= 0 && m_fadeDuration > 0.0001f && m_fadeTimer < m_fadeDuration) {
        m_fadeTimer = std::min(m_fadeDuration, m_fadeTimer + dt);
        m_prevTime = advanceTime(m_prevClipIndex, m_prevTime);
        AnimationBlender::SampleClipPose(*m_skeleton, m_prevClipIndex, m_prevTime, m_poseA);
        const float alpha = std::clamp(m_fadeTimer / m_fadeDuration, 0.0f, 1.0f);
        AnimationBlender::BlendPoses(m_poseA, m_poseB, alpha, m_finalPose);
        if (m_fadeTimer >= m_fadeDuration) {
            m_prevClipIndex = -1;
            m_fadeDuration = 0.0f;
        }
    } else {
        m_finalPose = m_poseB;
    }

    AnimationBlender::ComputeSkinningMatrices(*m_skeleton, m_finalPose, m_finalMatrices);
}

} // namespace fps::assets
