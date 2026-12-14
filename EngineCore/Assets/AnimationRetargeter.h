#pragma once

#include "Assets/Skeleton.h"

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

class AnimationRetargeter {
public:
    // Retargets `srcClipIndex` from `srcSkeleton` onto `dstSkeleton` using bind-pose delta rotation & hip-height scaling
    static bool RetargetClip(const Skeleton& srcSkeleton,
                             const HumanoidRigMap& srcMap,
                             const Skeleton& dstSkeleton,
                             const HumanoidRigMap& dstMap,
                             int srcClipIndex,
                             AnimationClip& outClip,
                             const std::string& customName = {});
};

} // namespace fps::assets
