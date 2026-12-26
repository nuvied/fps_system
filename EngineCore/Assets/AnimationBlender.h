#pragma once

#include "Assets/Skeleton.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <array>
#include <vector>

namespace fps::assets {

struct BoneTransform {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

// Fixed-capacity local pose (zero heap allocations during gameplay)
struct SkeletonPose {
    std::array<BoneTransform, kMaxBones> local{};
    int boneCount = 0;

    void SetBindPose(const Skeleton& skeleton);
};

struct BlendSpace1DSample {
    float threshold = 0.0f;
    int clipIndex = 0;
};

struct BlendSpace1D {
    std::vector<BlendSpace1DSample> samples; // Kept sorted by threshold

    void AddSample(float threshold, int clipIndex);
    void Evaluate(const Skeleton& skeleton, float param, float normalizedTime, SkeletonPose& outPose) const;
};

// 4-way cardinal directional clip set for combat strafing / backing up
struct DirectionalClips {
    int fwd   = -1;
    int bwd   = -1;
    int left  = -1;
    int right = -1;

    [[nodiscard]] bool HasAny() const {
        return fwd >= 0 || bwd >= 0 || left >= 0 || right >= 0;
    }
};

namespace AnimationBlender {

glm::vec3 SampleVec3(const std::vector<KeyframeVec3>& keys, float time, const glm::vec3& fallback);
glm::quat SampleQuat(const std::vector<KeyframeQuat>& keys, float time, const glm::quat& fallback);

// Samples an AnimationClip at `time` into `outPose`
void SampleClipPose(const Skeleton& skeleton, int clipIndex, float time, SkeletonPose& outPose);

// Samples a phase-synchronized 4-way directional locomotion blend (moveForward, moveRight in [-1..1])
// `normalizedTime` is in [0..1] so feet stay synchronized across cardinal directions.
void EvaluateDirectionalLocomotion(const Skeleton& skeleton,
                                   const DirectionalClips& clips,
                                   float moveForward,
                                   float moveRight,
                                   float normalizedTime,
                                   SkeletonPose& outPose);

// Full-body linear/slerp blend between pose A and pose B (weight in [0..1])
void BlendPoses(const SkeletonPose& a, const SkeletonPose& b, float weight, SkeletonPose& outPose);

// Per-bone masked blend (e.g., upper-body aiming/reloading over lower-body locomotion)
void BlendPosesMasked(const SkeletonPose& base,
                      const SkeletonPose& overlay,
                      float weight,
                      const std::array<float, kMaxBones>& boneMask,
                      SkeletonPose& outPose);

// Applies procedural aim pitch/yaw across up to 3 upper-body bones (spine, chest, head)
void ApplyProceduralAimOffset(SkeletonPose& ioPose,
                              int spineBoneIdx,
                              int chestBoneIdx,
                              int headBoneIdx,
                              float aimPitchRad,
                              float aimYawRad,
                              float weight = 1.0f);

// Builds a [0..1] bone mask marking `rootBoneIndex` and all its descendants as 1.0
void BuildSubtreeMask(const Skeleton& skeleton, int rootBoneIndex, std::array<float, kMaxBones>& outMask);

// Evaluates hierarchical world transforms and multiplies by inverseBindMatrix
void ComputeSkinningMatrices(const Skeleton& skeleton,
                             const SkeletonPose& pose,
                             std::array<glm::mat4, kMaxBones>& outFinal,
                             std::array<glm::mat4, kMaxBones>* outGlobalMats = nullptr);

} // namespace AnimationBlender

} // namespace fps::assets
