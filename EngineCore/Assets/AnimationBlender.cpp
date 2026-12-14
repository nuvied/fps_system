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
                             std::array<glm::mat4, kMaxBones>& outFinal) {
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
        outFinal[i] = resolveBone(resolveBone, i, 0) * skeleton.bones[i].inverseBindMatrix;
    }
}

} // namespace AnimationBlender

} // namespace fps::assets
