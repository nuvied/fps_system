#include "Assets/AnimationRetargeter.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace fps::assets {

namespace {

std::string ToLower(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool ContainsAny(const std::string& haystack, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (haystack.find(n) != std::string::npos) return true;
    }
    return false;
}

bool IsLeftSide(const std::string& lower) {
    return ContainsAny(lower, {"left", "_l", ".l", "-l", "l_", "l."});
}

bool IsRightSide(const std::string& lower) {
    return ContainsAny(lower, {"right", "_r", ".r", "-r", "r_", "r."});
}

float EstimateSkeletonHipHeight(const Skeleton& skel, const HumanoidRigMap& map) {
    const int hipsIdx = map.boneIndices[static_cast<size_t>(HumanoidBone::Hips)];
    if (hipsIdx >= 0 && hipsIdx < static_cast<int>(skel.bones.size())) {
        const float y = std::abs(skel.bones[hipsIdx].bindTranslation.y);
        if (y > 0.05f) return y;
        // Fallback: inverse of inverseBindMatrix translation Y
        const glm::mat4 bindWorld = glm::inverse(skel.bones[hipsIdx].inverseBindMatrix);
        if (std::abs(bindWorld[3].y) > 0.05f) return std::abs(bindWorld[3].y);
    }
    // Generic fallback: max bone Y from inverseBindMatrix
    float maxY = 1.0f;
    for (const auto& b : skel.bones) {
        const glm::mat4 bw = glm::inverse(b.inverseBindMatrix);
        maxY = std::max(maxY, std::abs(bw[3].y));
    }
    return std::max(maxY, 0.25f);
}

} // namespace

const char* GetHumanoidBoneName(HumanoidBone slot) {
    switch (slot) {
        case HumanoidBone::Root:          return "Root";
        case HumanoidBone::Hips:          return "Hips";
        case HumanoidBone::Spine:         return "Spine";
        case HumanoidBone::Chest:         return "Chest";
        case HumanoidBone::Neck:          return "Neck";
        case HumanoidBone::Head:          return "Head";
        case HumanoidBone::LeftShoulder:  return "LeftShoulder";
        case HumanoidBone::LeftUpperArm:  return "LeftUpperArm";
        case HumanoidBone::LeftLowerArm:  return "LeftLowerArm";
        case HumanoidBone::LeftHand:      return "LeftHand";
        case HumanoidBone::RightShoulder: return "RightShoulder";
        case HumanoidBone::RightUpperArm: return "RightUpperArm";
        case HumanoidBone::RightLowerArm: return "RightLowerArm";
        case HumanoidBone::RightHand:     return "RightHand";
        case HumanoidBone::LeftUpperLeg:  return "LeftUpperLeg";
        case HumanoidBone::LeftLowerLeg:  return "LeftLowerLeg";
        case HumanoidBone::LeftFoot:      return "LeftFoot";
        case HumanoidBone::RightUpperLeg: return "RightUpperLeg";
        case HumanoidBone::RightLowerLeg: return "RightLowerLeg";
        case HumanoidBone::RightFoot:     return "RightFoot";
        default:                          return "Unknown";
    }
}

void HumanoidRigMap::AutoMap(const Skeleton& skeleton) {
    Clear();

    auto assignIfUnset = [&](HumanoidBone slot, int idx) {
        auto& ref = boneIndices[static_cast<size_t>(slot)];
        if (ref < 0) ref = idx;
    };

    for (int i = 0; i < static_cast<int>(skeleton.bones.size()); ++i) {
        const std::string n = ToLower(skeleton.bones[i].name);

        if (ContainsAny(n, {"hips", "pelvis"})) {
            assignIfUnset(HumanoidBone::Hips, i);
        } else if (ContainsAny(n, {"root"})) {
            assignIfUnset(HumanoidBone::Root, i);
        } else if (ContainsAny(n, {"chest", "spine2", "spine_02", "upperchest", "turret"})) {
            assignIfUnset(HumanoidBone::Chest, i);
        } else if (ContainsAny(n, {"spine"})) {
            assignIfUnset(HumanoidBone::Spine, i);
        } else if (ContainsAny(n, {"neck"})) {
            assignIfUnset(HumanoidBone::Neck, i);
        } else if (ContainsAny(n, {"head"})) {
            assignIfUnset(HumanoidBone::Head, i);
        } else if (ContainsAny(n, {"shoulder", "clavicle"})) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftShoulder, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightShoulder, i);
        } else if (ContainsAny(n, {"upperarm", "upper_arm", "arm_u", "bicep"}) || (n.find("arm") != std::string::npos && !ContainsAny(n, {"fore", "lower"}))) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftUpperArm, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightUpperArm, i);
        } else if (ContainsAny(n, {"forearm", "lowerarm", "lower_arm"})) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftLowerArm, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightLowerArm, i);
        } else if (ContainsAny(n, {"hand", "wrist"})) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftHand, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightHand, i);
        } else if (ContainsAny(n, {"thigh", "upleg", "upperleg", "upper_leg"})) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftUpperLeg, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightUpperLeg, i);
        } else if (ContainsAny(n, {"calf", "shin", "lowerleg", "lower_leg"}) || (n.find("leg") != std::string::npos && !ContainsAny(n, {"up", "thigh"}))) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftLowerLeg, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightLowerLeg, i);
        } else if (ContainsAny(n, {"foot", "ankle"})) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftFoot, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightFoot, i);
        }
    }

    // Fallback for small non-humanoid/prop rigs: map first two bones to Root & Chest if nothing matched
    if (CountMapped() == 0 && !skeleton.bones.empty()) {
        assignIfUnset(HumanoidBone::Root, 0);
        if (skeleton.bones.size() >= 2) {
            assignIfUnset(HumanoidBone::Chest, 1);
        }
    }
}

int HumanoidRigMap::CountMapped() const {
    int count = 0;
    for (int idx : boneIndices) {
        if (idx >= 0) ++count;
    }
    return count;
}

bool SaveRigMapJson(const std::string& path, const HumanoidRigMap& rigMap, const Skeleton& skeleton) {
    namespace fs = std::filesystem;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path());
    }

    nlohmann::json j = nlohmann::json::object();
    for (size_t i = 0; i < kHumanoidBoneCount; ++i) {
        const int idx = rigMap.boneIndices[i];
        if (idx >= 0 && idx < static_cast<int>(skeleton.bones.size())) {
            j[GetHumanoidBoneName(static_cast<HumanoidBone>(i))] = skeleton.bones[idx].name;
        }
    }

    std::ofstream os(path);
    if (!os.is_open()) return false;
    os << j.dump(2);
    FPS_LOG_INFO("Saved rig map to %s", path.c_str());
    return true;
}

bool LoadRigMapJson(const std::string& path, HumanoidRigMap& outRigMap, const Skeleton& skeleton) {
    std::ifstream is(path);
    if (!is.is_open()) return false;

    nlohmann::json j;
    try {
        is >> j;
    } catch (...) {
        return false;
    }

    outRigMap.Clear();
    for (size_t i = 0; i < kHumanoidBoneCount; ++i) {
        const char* slotName = GetHumanoidBoneName(static_cast<HumanoidBone>(i));
        if (!j.contains(slotName) || !j[slotName].is_string()) continue;
        const std::string boneName = j[slotName].get<std::string>();
        for (int bi = 0; bi < static_cast<int>(skeleton.bones.size()); ++bi) {
            if (skeleton.bones[bi].name == boneName) {
                outRigMap.boneIndices[i] = bi;
                break;
            }
        }
    }
    return true;
}

bool AnimationRetargeter::RetargetClip(const Skeleton& srcSkeleton,
                                       const HumanoidRigMap& srcMap,
                                       const Skeleton& dstSkeleton,
                                       const HumanoidRigMap& dstMap,
                                       int srcClipIndex,
                                       AnimationClip& outClip,
                                       const std::string& customName) {
    if (srcClipIndex < 0 || srcClipIndex >= static_cast<int>(srcSkeleton.clips.size())) {
        FPS_LOG_ERROR("RetargetClip: invalid source clip index %d", srcClipIndex);
        return false;
    }

    const AnimationClip& srcClip = srcSkeleton.clips[srcClipIndex];
    const float srcHeight = EstimateSkeletonHipHeight(srcSkeleton, srcMap);
    const float dstHeight = EstimateSkeletonHipHeight(dstSkeleton, dstMap);
    const float heightRatio = std::clamp(dstHeight / srcHeight, 0.2f, 5.0f);

    AnimationClip result;
    result.name = customName.empty() ? (srcClip.name + " (Retargeted)") : customName;
    result.duration = srcClip.duration;

    // Build reverse lookup: srcBoneIndex -> HumanoidBone slot
    std::array<int, kMaxBones> srcBoneToDstBone;
    std::array<bool, kMaxBones> isRootOrHips;
    srcBoneToDstBone.fill(-1);
    isRootOrHips.fill(false);

    for (size_t s = 0; s < kHumanoidBoneCount; ++s) {
        const int srcIdx = srcMap.boneIndices[s];
        const int dstIdx = dstMap.boneIndices[s];
        if (srcIdx >= 0 && srcIdx < kMaxBones &&
            dstIdx >= 0 && dstIdx < static_cast<int>(dstSkeleton.bones.size())) {
            srcBoneToDstBone[srcIdx] = dstIdx;
            const auto slot = static_cast<HumanoidBone>(s);
            if (slot == HumanoidBone::Root || slot == HumanoidBone::Hips) {
                isRootOrHips[srcIdx] = true;
            }
        }
    }

    for (const BoneAnimationTrack& srcTrack : srcClip.tracks) {
        if (srcTrack.boneIndex < 0 || srcTrack.boneIndex >= kMaxBones) continue;
        const int dstBoneIdx = srcBoneToDstBone[srcTrack.boneIndex];
        if (dstBoneIdx < 0) continue;

        const Bone& srcBone = srcSkeleton.bones[srcTrack.boneIndex];
        const Bone& dstBone = dstSkeleton.bones[dstBoneIdx];

        BoneAnimationTrack dstTrack;
        dstTrack.boneIndex = dstBoneIdx;

        // Retarget rotation via bind-pose delta: dstRot = dstBind * (inv(srcBind) * srcAnimRot)
        const glm::quat invSrcBind = glm::inverse(srcBone.bindRotation);
        dstTrack.rotations.reserve(srcTrack.rotations.size());
        for (const KeyframeQuat& k : srcTrack.rotations) {
            const glm::quat delta = invSrcBind * k.value;
            dstTrack.rotations.push_back({k.time, glm::normalize(dstBone.bindRotation * delta)});
        }

        // Retarget translation for Root / Hips (scaled by skeleton height ratio)
        if (isRootOrHips[srcTrack.boneIndex] && !srcTrack.positions.empty()) {
            dstTrack.positions.reserve(srcTrack.positions.size());
            for (const KeyframeVec3& k : srcTrack.positions) {
                const glm::vec3 deltaPos = (k.value - srcBone.bindTranslation) * heightRatio;
                dstTrack.positions.push_back({k.time, dstBone.bindTranslation + deltaPos});
            }
        }

        // Preserve relative scale delta
        if (!srcTrack.scales.empty()) {
            dstTrack.scales.reserve(srcTrack.scales.size());
            for (const KeyframeVec3& k : srcTrack.scales) {
                const glm::vec3 safeSrcBind{
                    std::abs(srcBone.bindScale.x) > 0.0001f ? srcBone.bindScale.x : 1.0f,
                    std::abs(srcBone.bindScale.y) > 0.0001f ? srcBone.bindScale.y : 1.0f,
                    std::abs(srcBone.bindScale.z) > 0.0001f ? srcBone.bindScale.z : 1.0f
                };
                dstTrack.scales.push_back({k.time, dstBone.bindScale * (k.value / safeSrcBind)});
            }
        }

        result.tracks.push_back(std::move(dstTrack));
    }

    if (result.tracks.empty()) {
        FPS_LOG_WARN("RetargetClip: 0 matching mapped bones between source and target skeletons.");
        return false;
    }

    FPS_LOG_INFO("Retargeted clip '%s' -> '%s' (%zu tracks, height scale %.2fx)",
                 srcClip.name.c_str(), result.name.c_str(), result.tracks.size(), heightRatio);
    outClip = std::move(result);
    return true;
}

} // namespace fps::assets
