#pragma once

#include "Assets/AnimationBlender.h"
#include "Assets/Skeleton.h"

#include <glm/vec3.hpp>
#include <array>
#include <cstdint>
#include <string>

namespace fps::assets {

enum class HumanoidBone : uint8_t {
    Root = 0,
    Hips,
    Spine,
    Chest,
    Neck,
    Head,
    LeftShoulder,
    LeftUpperArm,
    LeftLowerArm,
    LeftHand,
    RightShoulder,
    RightUpperArm,
    RightLowerArm,
    RightHand,
    LeftUpperLeg,
    LeftLowerLeg,
    LeftFoot,
    RightUpperLeg,
    RightLowerLeg,
    RightFoot,
    Count
};

constexpr size_t kHumanoidBoneCount = static_cast<size_t>(HumanoidBone::Count);

const char* GetHumanoidBoneName(HumanoidBone slot);

struct HumanoidRigMap {
    std::array<int, kHumanoidBoneCount> boneIndices;

    HumanoidRigMap() { boneIndices.fill(-1); }

    void Clear() { boneIndices.fill(-1); }
    void AutoMap(const Skeleton& skeleton);
    [[nodiscard]] int CountMapped() const;
};

bool SaveRigMapJson(const std::string& path, const HumanoidRigMap& rigMap, const Skeleton& skeleton);
bool LoadRigMapJson(const std::string& path, HumanoidRigMap& outRigMap, const Skeleton& skeleton);

struct RetargetOptions {
    bool lockRootXZ = false;             // Strip horizontal root motion (X/Z) from Hips/Root while keeping vertical (Y)
    float sourceYawOffsetDeg = 0.0f;     // Character-space facing alignment between source & target bind poses (e.g., 180)
    float armRestAngleDeg = 0.0f;        // Legacy A-pose <-> T-pose upper-arm elevation (added to upperArmRestRotDeg.z)
    glm::vec3 upperArmRestRotDeg{0.0f};  // Symmetric UpperArm bind-pose adjustment (X=Twist, Y=Forward/Back, Z=Up/Down)
    glm::vec3 lowerArmRestRotDeg{0.0f};  // Symmetric LowerArm (Forearm) bind-pose adjustment (X=Twist, Y=Forward/Back, Z=Up/Down)
    glm::vec3 handRestRotDeg{0.0f};      // Symmetric Hand / Wrist bind-pose adjustment (X=Twist, Y=Forward/Back, Z=Up/Down)
};

class AnimationRetargeter {
public:
    // Builds target skeleton's bind pose with upper/lower arm rest-pose adjustments applied (for WYSIWYG preview & retargeting).
    static void BuildAdjustedBindPose(const Skeleton& dstSkeleton,
                                      const HumanoidRigMap& dstMap,
                                      const RetargetOptions& options,
                                      SkeletonPose& outPose);

    // Retargets `srcClipIndex` from `srcSkeleton` onto `dstSkeleton` using character-space bind-pose delta rotation & hip-height scaling.
    static bool RetargetClip(const Skeleton& srcSkeleton,
                             const HumanoidRigMap& srcMap,
                             const Skeleton& dstSkeleton,
                             const HumanoidRigMap& dstMap,
                             int srcClipIndex,
                             AnimationClip& outClip,
                             const std::string& customName,
                             const RetargetOptions& options);

    static bool RetargetClip(const Skeleton& srcSkeleton,
                             const HumanoidRigMap& srcMap,
                             const Skeleton& dstSkeleton,
                             const HumanoidRigMap& dstMap,
                             int srcClipIndex,
                             AnimationClip& outClip,
                             const std::string& customName = {},
                             bool lockRootXZ = false) {
        RetargetOptions opts{};
        opts.lockRootXZ = lockRootXZ;
        return RetargetClip(srcSkeleton, srcMap, dstSkeleton, dstMap, srcClipIndex, outClip, customName, opts);
    }
};

} // namespace fps::assets
