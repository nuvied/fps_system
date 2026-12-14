#pragma once

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <string>
#include <vector>

namespace fps::assets {

static constexpr int kMaxBones = 128;

struct Bone {
    std::string name;
    int parentIndex = -1;
    glm::mat4 inverseBindMatrix{1.0f};
    glm::mat4 rootParentTransform{1.0f}; // Non-bone ancestor world transform for root bones (e.g. Armature 0.01 scale / -90X)
    glm::vec3 bindTranslation{0.0f};
    glm::quat bindRotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 bindScale{1.0f};
};

struct KeyframeVec3 {
    float time = 0.0f;
    glm::vec3 value{0.0f};
};

struct KeyframeQuat {
    float time = 0.0f;
    glm::quat value{1.0f, 0.0f, 0.0f, 0.0f};
};

struct BoneAnimationTrack {
    int boneIndex = -1;
    std::vector<KeyframeVec3> positions;
    std::vector<KeyframeQuat> rotations;
    std::vector<KeyframeVec3> scales;
};

struct AnimationClip {
    std::string name = "Default";
    float duration = 0.0f;
    std::vector<BoneAnimationTrack> tracks;
};

struct Skeleton {
    std::vector<Bone> bones;
    std::vector<AnimationClip> clips;

    [[nodiscard]] bool HasBones() const { return !bones.empty(); }
    [[nodiscard]] bool HasAnimations() const { return !clips.empty(); }
};

} // namespace fps::assets
