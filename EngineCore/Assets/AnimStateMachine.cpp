#include "Assets/AnimStateMachine.h"

#include <algorithm>
#include <cmath>

namespace fps::assets {

AnimStateMachine::AnimStateMachine() {
    m_upperMask.fill(0.0f);
    for (auto& s : m_states) {
        s = {0, true, 1.0f, 0.16f};
    }
    m_states[static_cast<size_t>(AnimStateId::Death)].loop = false;
    m_states[static_cast<size_t>(AnimStateId::Reload)].loop = false;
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

AnimStateId AnimStateMachine::EvaluateDesiredBaseState(const AnimParams& params) const {
    if (params.dead) return AnimStateId::Death;
    if (!params.grounded) return AnimStateId::Jump;
    if (params.speed >= 0.65f) return AnimStateId::Run;
    if (params.speed >= 0.12f) return AnimStateId::Walk;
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

void AnimStateMachine::Update(const Skeleton& skeleton, float dt, const AnimParams& params, SkeletonPose& outPose) {
    if (skeleton.bones.empty()) {
        return;
    }

    const AnimStateId desired = EvaluateDesiredBaseState(params);
    if (desired != m_currentState) {
        m_prevState = m_currentState;
        m_prevTime = m_currentTime;
        m_currentState = desired;
        m_currentTime = 0.0f;
        m_blendTimer = 0.0f;
        m_blendDuration = m_states[static_cast<size_t>(desired)].fadeDuration;
    }

    const auto& curCfg = m_states[static_cast<size_t>(m_currentState)];
    m_currentTime = AdvanceClipTime(skeleton, curCfg.clipIndex, m_currentTime, dt, curCfg.speed, curCfg.loop);

    SkeletonPose curPose;
    AnimationBlender::SampleClipPose(skeleton, curCfg.clipIndex, m_currentTime, curPose);

    if (m_blendDuration > 0.0001f && m_blendTimer < m_blendDuration) {
        m_blendTimer = std::min(m_blendDuration, m_blendTimer + dt);
        const auto& prevCfg = m_states[static_cast<size_t>(m_prevState)];
        m_prevTime = AdvanceClipTime(skeleton, prevCfg.clipIndex, m_prevTime, dt, prevCfg.speed, prevCfg.loop);

        SkeletonPose prevPose;
        AnimationBlender::SampleClipPose(skeleton, prevCfg.clipIndex, m_prevTime, prevPose);

        const float alpha = std::clamp(m_blendTimer / m_blendDuration, 0.0f, 1.0f);
        AnimationBlender::BlendPoses(prevPose, curPose, alpha, outPose);
    } else {
        outPose = curPose;
    }

    // Upper-body masked layer (Fire / Reload over locomotion)
    if (m_hasUpperMask && !params.dead) {
        const bool wantUpper = params.reloading || params.firing;
        if (wantUpper) {
            const AnimStateId targetUpper = params.reloading ? AnimStateId::Reload : AnimStateId::Fire;
            if (targetUpper != m_upperState || m_upperWeight <= 0.01f) {
                m_upperState = targetUpper;
                m_upperTime = 0.0f;
            }
            m_upperWeight = std::min(1.0f, m_upperWeight + dt * 8.0f);
        } else {
            m_upperWeight = std::max(0.0f, m_upperWeight - dt * 6.0f);
        }

        if (m_upperWeight > 0.001f) {
            const auto& uCfg = m_states[static_cast<size_t>(m_upperState)];
            m_upperTime = AdvanceClipTime(skeleton, uCfg.clipIndex, m_upperTime, dt, uCfg.speed, uCfg.loop);
            SkeletonPose upperPose;
            AnimationBlender::SampleClipPose(skeleton, uCfg.clipIndex, m_upperTime, upperPose);
            SkeletonPose blended;
            AnimationBlender::BlendPosesMasked(outPose, upperPose, m_upperWeight, m_upperMask, blended);
            outPose = blended;
        }
    }
}

float AnimStateMachine::GetBlendAlpha() const {
    if (m_blendDuration <= 0.0001f) return 1.0f;
    return std::clamp(m_blendTimer / m_blendDuration, 0.0f, 1.0f);
}

} // namespace fps::assets
