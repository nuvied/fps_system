#include "Assets/AnimationBlender.h"

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace fps::assets {

void SkeletonPose::SetBindPose(const Skeleton& skeleton) {
    boneCount = std::min(static_cast<int>(skeleton.bones.size()), kMaxBones);
    for (int i = 0; i < boneCount; ++i) {
        const Bone& b = skeleton.bones[i];
        local[i].position = b.bindTranslation;
        local[i].rotation = b.bindRotation;
        local[i].scale = b.bindScale;
    }
}

void BlendSpace1D::AddSample(float threshold, int clipIndex) {
    samples.push_back({threshold, clipIndex});
    std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) {
        return a.threshold < b.threshold;
    });
}

void BlendSpace1D::Evaluate(const Skeleton& skeleton, float param, float normalizedTime, SkeletonPose& outPose) const {
    if (samples.empty() || skeleton.clips.empty()) {
        outPose.SetBindPose(skeleton);
        return;
    }

    auto sampleAt = [&](int clipIdx, SkeletonPose& dst) {
        if (clipIdx < 0 || clipIdx >= static_cast<int>(skeleton.clips.size())) {
            dst.SetBindPose(skeleton);
            return;
        }
        const float dur = skeleton.clips[clipIdx].duration;
        const float t = (dur > 0.0001f) ? std::fmod(normalizedTime * dur, dur) : 0.0f;
        AnimationBlender::SampleClipPose(skeleton, clipIdx, t, dst);
    };

    if (samples.size() == 1 || param <= samples.front().threshold) {
        sampleAt(samples.front().clipIndex, outPose);
        return;
    }
    if (param >= samples.back().threshold) {
        sampleAt(samples.back().clipIndex, outPose);
        return;
    }

    for (size_t i = 0; i + 1 < samples.size(); ++i) {
        if (param <= samples[i + 1].threshold) {
            const float span = samples[i + 1].threshold - samples[i].threshold;
            const float w = (span > 0.0001f) ? std::clamp((param - samples[i].threshold) / span, 0.0f, 1.0f) : 0.0f;
            SkeletonPose poseA, poseB;
            sampleAt(samples[i].clipIndex, poseA);
            sampleAt(samples[i + 1].clipIndex, poseB);
            AnimationBlender::BlendPoses(poseA, poseB, w, outPose);
            return;
        }
    }
}

namespace AnimationBlender {

glm::vec3 SampleVec3(const std::vector<KeyframeVec3>& keys, float time, const glm::vec3& fallback) {
    if (keys.empty()) return fallback;
    if (keys.size() == 1 || time <= keys.front().time) return keys.front().value;
    if (time >= keys.back().time) return keys.back().value;

    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        if (time <= keys[i + 1].time) {
            const float span = keys[i + 1].time - keys[i].time;
            const float t = (span > 0.00001f) ? ((time - keys[i].time) / span) : 0.0f;
            return glm::mix(keys[i].value, keys[i + 1].value, t);
        }
    }
    return keys.back().value;
}

glm::quat SampleQuat(const std::vector<KeyframeQuat>& keys, float time, const glm::quat& fallback) {
    if (keys.empty()) return fallback;
    if (keys.size() == 1 || time <= keys.front().time) return keys.front().value;
    if (time >= keys.back().time) return keys.back().value;

    for (size_t i = 0; i + 1 < keys.size(); ++i) {
        if (time <= keys[i + 1].time) {
            const float span = keys[i + 1].time - keys[i].time;
            const float t = (span > 0.00001f) ? ((time - keys[i].time) / span) : 0.0f;
            return glm::normalize(glm::slerp(keys[i].value, keys[i + 1].value, t));
        }
    }
    return keys.back().value;
}

void SampleClipPose(const Skeleton& skeleton, int clipIndex, float time, SkeletonPose& outPose) {
    outPose.SetBindPose(skeleton);
    if (clipIndex < 0 || clipIndex >= static_cast<int>(skeleton.clips.size())) {
        return;
    }

    const AnimationClip& clip = skeleton.clips[clipIndex];
    for (const BoneAnimationTrack& track : clip.tracks) {
        if (track.boneIndex < 0 || track.boneIndex >= outPose.boneCount) {
            continue;
        }
        const Bone& b = skeleton.bones[track.boneIndex];
        outPose.local[track.boneIndex].position = SampleVec3(track.positions, time, b.bindTranslation);
        outPose.local[track.boneIndex].rotation = SampleQuat(track.rotations, time, b.bindRotation);
        outPose.local[track.boneIndex].scale    = SampleVec3(track.scales,    time, b.bindScale);
    }
}

void EvaluateDirectionalLocomotion(const Skeleton& skeleton,
                                   const DirectionalClips& clips,
                                   float moveForward,
                                   float moveRight,
                                   float normalizedTime,
                                   SkeletonPose& outPose) {
    const int numClips = static_cast<int>(skeleton.clips.size());
    auto validClip = [&](int idx) -> int {
        return (idx >= 0 && idx < numClips) ? idx : -1;
    };

    const int fallback = (validClip(clips.fwd) >= 0) ? clips.fwd
                       : (validClip(clips.bwd) >= 0) ? clips.bwd
                       : (validClip(clips.left) >= 0) ? clips.left
                       : validClip(clips.right);
    if (fallback < 0) {
        outPose.SetBindPose(skeleton);
        return;
    }

    auto sampleNorm = [&](int clipIdx, SkeletonPose& dst) {
        const int idx = (validClip(clipIdx) >= 0) ? clipIdx : fallback;
        const float dur = skeleton.clips[idx].duration;
        float nt = normalizedTime - std::floor(normalizedTime);
        if (nt < 0.0f) nt += 1.0f;
        const float t = (dur > 0.0001f) ? (nt * dur) : 0.0f;
        SampleClipPose(skeleton, idx, t, dst);
    };

    const float af = std::fabs(moveForward);
    const float ar = std::fabs(moveRight);
    const float sum = af + ar;
    if (sum < 0.001f) {
        sampleNorm(clips.fwd, outPose);
        return;
    }

    const int longClip = (moveForward >= 0.0f) ? validClip(clips.fwd) : validClip(clips.bwd);
    const int latClip  = (moveRight >= 0.0f)   ? validClip(clips.right) : validClip(clips.left);
    const int effLong  = (longClip >= 0) ? longClip : fallback;
    const int effLat   = (latClip >= 0)  ? latClip  : fallback;

    const float latWeight = std::clamp(ar / sum, 0.0f, 1.0f);
    if (latWeight <= 0.02f || effLong == effLat) {
        sampleNorm(effLong, outPose);
        return;
    }
    if (latWeight >= 0.98f) {
        sampleNorm(effLat, outPose);
        return;
    }

    SkeletonPose longPose;
    SkeletonPose latPose;
    sampleNorm(effLong, longPose);
    sampleNorm(effLat, latPose);
    BlendPoses(longPose, latPose, latWeight, outPose);
}

void BlendPoses(const SkeletonPose& a, const SkeletonPose& b, float weight, SkeletonPose& outPose) {
    const float w = std::clamp(weight, 0.0f, 1.0f);
    outPose.boneCount = std::min(a.boneCount, b.boneCount);
    for (int i = 0; i < outPose.boneCount; ++i) {
        outPose.local[i].position = glm::mix(a.local[i].position, b.local[i].position, w);
        outPose.local[i].rotation = glm::normalize(glm::slerp(a.local[i].rotation, b.local[i].rotation, w));
        outPose.local[i].scale    = glm::mix(a.local[i].scale,    b.local[i].scale,    w);
    }
}

void BlendPosesMasked(const SkeletonPose& base,
                      const SkeletonPose& overlay,
                      float weight,
                      const std::array<float, kMaxBones>& boneMask,
                      SkeletonPose& outPose) {
    const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
    outPose.boneCount = std::min(base.boneCount, overlay.boneCount);
    for (int i = 0; i < outPose.boneCount; ++i) {
        const float w = clampedWeight * std::clamp(boneMask[i], 0.0f, 1.0f);
        if (w <= 0.0001f) {
            outPose.local[i] = base.local[i];
        } else if (w >= 0.9999f) {
            outPose.local[i] = overlay.local[i];
        } else {
            outPose.local[i].position = glm::mix(base.local[i].position, overlay.local[i].position, w);
            outPose.local[i].rotation = glm::normalize(glm::slerp(base.local[i].rotation, overlay.local[i].rotation, w));
            outPose.local[i].scale    = glm::mix(base.local[i].scale,    overlay.local[i].scale,    w);
        }
    }
}

void ApplyProceduralAimOffset(SkeletonPose& ioPose,
                              int spineBoneIdx,
                              int chestBoneIdx,
                              int headBoneIdx,
                              float aimPitchRad,
                              float aimYawRad,
                              float weight) {
    const float w = std::clamp(weight, 0.0f, 1.0f);
    if (w <= 0.001f) return;

    const float pitch = std::clamp(aimPitchRad, -0.65f, 0.65f) * w;
    const float yaw   = std::clamp(aimYawRad,   -0.85f, 0.85f) * w;
    if (std::fabs(pitch) < 0.0005f && std::fabs(yaw) < 0.0005f) return;

    struct Slot { int idx; float frac; };
    Slot slots[3] = {
        {spineBoneIdx, 0.35f},
        {chestBoneIdx, 0.45f},
        {headBoneIdx,  0.20f}
    };

    float activeSum = 0.0f;
    for (const Slot& s : slots) {
        if (s.idx >= 0 && s.idx < ioPose.boneCount) activeSum += s.frac;
    }
    if (activeSum <= 0.0001f) return;

    for (const Slot& s : slots) {
        if (s.idx < 0 || s.idx >= ioPose.boneCount) continue;
        const float f = s.frac / activeSum;
        const glm::quat qYaw   = glm::angleAxis(yaw * f,   glm::vec3{0.0f, 1.0f, 0.0f});
        const glm::quat qPitch = glm::angleAxis(pitch * f, glm::vec3{1.0f, 0.0f, 0.0f});
        ioPose.local[s.idx].rotation = glm::normalize(qYaw * qPitch * ioPose.local[s.idx].rotation);
    }
}

void BuildSubtreeMask(const Skeleton& skeleton, int rootBoneIndex, std::array<float, kMaxBones>& outMask) {
    outMask.fill(0.0f);
    const int count = std::min(static_cast<int>(skeleton.bones.size()), kMaxBones);
    if (rootBoneIndex < 0 || rootBoneIndex >= count) {
        return;
    }

    outMask[rootBoneIndex] = 1.0f;
    // Propagate downward (handles arbitrary bone ordering with a quick fixed-point pass)
    bool changed = true;
    for (int iter = 0; iter < count && changed; ++iter) {
        changed = false;
        for (int i = 0; i < count; ++i) {
            const int parent = skeleton.bones[i].parentIndex;
            if (parent >= 0 && parent < count && outMask[parent] > 0.5f && outMask[i] < 0.5f) {
                outMask[i] = 1.0f;
                changed = true;
            }
        }
    }
}

void ComputeSkinningMatrices(const Skeleton& skeleton,
                             const SkeletonPose& pose,
                             std::array<glm::mat4, kMaxBones>& outFinal,
                             std::array<glm::mat4, kMaxBones>* outGlobalMats) {
    std::array<glm::mat4, kMaxBones> localMats{};
    std::array<glm::mat4, kMaxBones> globalMats{};
    std::array<uint8_t, kMaxBones> resolved{};

    const int count = std::min(pose.boneCount, static_cast<int>(skeleton.bones.size()));
    for (int i = 0; i < count; ++i) {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), pose.local[i].position);
        m *= glm::mat4_cast(pose.local[i].rotation);
        m = glm::scale(m, pose.local[i].scale);
        localMats[i] = m;
    }

    // Resolve hierarchy even if parent indices are not strictly topological
    auto resolveBone = [&](auto& self, int idx, int depth) -> const glm::mat4& {
        if (resolved[idx]) return globalMats[idx];
        const int parent = skeleton.bones[idx].parentIndex;
        if (parent >= 0 && parent < count && parent != idx && depth < count) {
            globalMats[idx] = self(self, parent, depth + 1) * localMats[idx];
        } else {
            globalMats[idx] = skeleton.bones[idx].rootParentTransform * localMats[idx];
        }
        resolved[idx] = 1;
        return globalMats[idx];
    };

    for (int i = 0; i < count; ++i) {
        const glm::mat4& g = resolveBone(resolveBone, i, 0);
        outFinal[i] = g * skeleton.bones[i].inverseBindMatrix;
        if (outGlobalMats) {
            (*outGlobalMats)[i] = g;
        }
    }
}

} // namespace AnimationBlender

} // namespace fps::assets
