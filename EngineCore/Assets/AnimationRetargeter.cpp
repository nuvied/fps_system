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
        // Use true character-space bind Y from inverseBindMatrix (immune to Armature 0.01/100 local scale)
        const glm::mat4 bindWorld = glm::inverse(skel.bones[hipsIdx].inverseBindMatrix);
        if (std::abs(bindWorld[3].y) > 0.05f) return std::abs(bindWorld[3].y);
        const float y = std::abs(skel.bones[hipsIdx].bindTranslation.y);
        if (y > 0.05f) return y;
    }
    // Generic fallback: max bone Y from inverseBindMatrix
    float maxY = 1.0f;
    for (const auto& b : skel.bones) {
        const glm::mat4 bw = glm::inverse(b.inverseBindMatrix);
        maxY = std::max(maxY, std::abs(bw[3].y));
    }
    return std::max(maxY, 0.25f);
}

float ComputeParentWorldScale(const Skeleton& skel, int boneIdx) {
    float scale = 1.0f;
    int cur = boneIdx;
    int guard = 0;
    while (cur >= 0 && cur < static_cast<int>(skel.bones.size()) && guard++ < kMaxBones) {
        const Bone& b = skel.bones[cur];
        if (b.parentIndex >= 0 && b.parentIndex < static_cast<int>(skel.bones.size()) && b.parentIndex != cur) {
            const Bone& pb = skel.bones[b.parentIndex];
            const float ps = (std::abs(pb.bindScale.x) + std::abs(pb.bindScale.y) + std::abs(pb.bindScale.z)) / 3.0f;
            if (ps > 1e-5f) scale *= ps;
            cur = b.parentIndex;
        } else {
            const float rs = glm::length(glm::vec3(b.rootParentTransform[0]));
            if (rs > 1e-5f) scale *= rs;
            break;
        }
    }
    return std::max(scale, 1e-5f);
}

glm::quat MakeSymmetricArmWorldQuat(bool isLeft, const glm::vec3& rotDeg) {
    const float sign = isLeft ? 1.0f : -1.0f;
    // Character space: +X=Left, -X=Right, +Y=Up, +Z=Forward
    // Exact YZ-plane mirror (x -> -x) of an axial rotation vector (wx, wy, wz) is (+wx, -wy, -wz):
    //   Z (Up/Down / wrist abduct): opposite sign (+Z Left, -Z Right)
    //   Y (Fwd/Back / wrist yaw):   opposite sign (-Y Left, +Y Right)
    //   X (Twist / wrist roll):     SAME sign (+X Left, +X Right)
    const glm::quat qZ = glm::angleAxis(glm::radians(sign * rotDeg.z), glm::vec3{0.0f, 0.0f, 1.0f});
    const glm::quat qY = glm::angleAxis(glm::radians(-sign * rotDeg.y), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::quat qX = glm::angleAxis(glm::radians(rotDeg.x), glm::vec3{1.0f, 0.0f, 0.0f});
    return glm::normalize(qZ * qY * qX);
}

void ComputeGlobalRotsFromLocals(const Skeleton& skel,
                                 const std::vector<glm::quat>& localRots,
                                 std::vector<glm::quat>& outGlobal,
                                 std::vector<glm::quat>& outParentGlobal) {
    const size_t n = skel.bones.size();
    outGlobal.assign(n, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    outParentGlobal.assign(n, glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
    std::vector<uint8_t> done(n, 0);

    auto extractRot = [](const glm::mat4& m) -> glm::quat {
        glm::mat3 r(m);
        for (int c = 0; c < 3; ++c) {
            const float len = glm::length(r[c]);
            if (len > 1e-6f) r[c] /= len;
        }
        return glm::normalize(glm::quat_cast(r));
    };

    auto eval = [&](auto& self, size_t idx) -> glm::quat {
        if (done[idx]) return outGlobal[idx];
        const Bone& b = skel.bones[idx];
        glm::quat pRot{1.0f, 0.0f, 0.0f, 0.0f};
        if (b.parentIndex >= 0 && b.parentIndex < static_cast<int>(n) && b.parentIndex != static_cast<int>(idx)) {
            pRot = self(self, static_cast<size_t>(b.parentIndex));
        } else {
            pRot = extractRot(b.rootParentTransform);
        }
        outParentGlobal[idx] = pRot;
        outGlobal[idx] = glm::normalize(pRot * localRots[idx]);
        done[idx] = 1;
        return outGlobal[idx];
    };

    for (size_t i = 0; i < n; ++i) {
        eval(eval, i);
    }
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

        // Skip twist, finger, and toe helper bones so they never steal main limb/hand slots
        if (ContainsAny(n, {"twist", "thumb", "index", "middle", "ring", "pinky", "finger", "toe"})) {
            continue;
        }

        if (ContainsAny(n, {"hips", "pelvis"}) || n == "root.x") {
            assignIfUnset(HumanoidBone::Hips, i);
        } else if (ContainsAny(n, {"root"})) {
            assignIfUnset(HumanoidBone::Root, i);
        } else if (ContainsAny(n, {"chest", "spine2", "spine_02", "spine_03", "upperchest", "turret"}) || n == "spine1") {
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
        } else if (ContainsAny(n, {"forearm", "lowerarm", "lower_arm"})) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftLowerArm, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightLowerArm, i);
        } else if (ContainsAny(n, {"upperarm", "upper_arm", "arm_u", "bicep"}) || (n.find("arm") != std::string::npos && !ContainsAny(n, {"fore", "lower"}))) {
            if (IsLeftSide(n)) assignIfUnset(HumanoidBone::LeftUpperArm, i);
            else if (IsRightSide(n)) assignIfUnset(HumanoidBone::RightUpperArm, i);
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

void AnimationRetargeter::BuildAdjustedBindPose(const Skeleton& dstSkeleton,
                                                const HumanoidRigMap& dstMap,
                                                const RetargetOptions& options,
                                                SkeletonPose& outPose) {
    outPose.SetBindPose(dstSkeleton);
    const size_t n = dstSkeleton.bones.size();
    if (n == 0) return;

    std::vector<glm::quat> locals(n);
    for (size_t i = 0; i < n; ++i) {
        locals[i] = dstSkeleton.bones[i].bindRotation;
    }

    const glm::vec3 upperRot = options.upperArmRestRotDeg + glm::vec3{0.0f, 0.0f, options.armRestAngleDeg};
    const glm::vec3 lowerRot = options.lowerArmRestRotDeg;
    const glm::vec3 handRot  = options.handRestRotDeg;

    auto applyWorldDeltaToBone = [&](int boneIdx, const glm::quat& worldDelta) {
        if (boneIdx < 0 || boneIdx >= static_cast<int>(n)) return;
        std::vector<glm::quat> glob, pGlob;
        ComputeGlobalRotsFromLocals(dstSkeleton, locals, glob, pGlob);
        const glm::quat pG = pGlob[boneIdx];
        locals[boneIdx] = glm::normalize(glm::inverse(pG) * worldDelta * pG * locals[boneIdx]);
    };

    if (glm::length(upperRot) > 0.001f) {
        applyWorldDeltaToBone(dstMap.boneIndices[static_cast<size_t>(HumanoidBone::LeftUpperArm)],
                              MakeSymmetricArmWorldQuat(true, upperRot));
        applyWorldDeltaToBone(dstMap.boneIndices[static_cast<size_t>(HumanoidBone::RightUpperArm)],
                              MakeSymmetricArmWorldQuat(false, upperRot));
    }
    if (glm::length(lowerRot) > 0.001f) {
        applyWorldDeltaToBone(dstMap.boneIndices[static_cast<size_t>(HumanoidBone::LeftLowerArm)],
                              MakeSymmetricArmWorldQuat(true, lowerRot));
        applyWorldDeltaToBone(dstMap.boneIndices[static_cast<size_t>(HumanoidBone::RightLowerArm)],
                              MakeSymmetricArmWorldQuat(false, lowerRot));
    }
    if (glm::length(handRot) > 0.001f) {
        applyWorldDeltaToBone(dstMap.boneIndices[static_cast<size_t>(HumanoidBone::LeftHand)],
                              MakeSymmetricArmWorldQuat(true, handRot));
        applyWorldDeltaToBone(dstMap.boneIndices[static_cast<size_t>(HumanoidBone::RightHand)],
                              MakeSymmetricArmWorldQuat(false, handRot));
    }

    const int count = std::min(outPose.boneCount, static_cast<int>(n));
    for (int i = 0; i < count; ++i) {
        outPose.local[i].rotation = locals[i];
    }
}

bool AnimationRetargeter::RetargetClip(const Skeleton& srcSkeleton,
                                       const HumanoidRigMap& srcMap,
                                       const Skeleton& dstSkeleton,
                                       const HumanoidRigMap& dstMap,
                                       int srcClipIndex,
                                       AnimationClip& outClip,
                                       const std::string& customName,
                                       const RetargetOptions& options) {
    if (srcClipIndex < 0 || srcClipIndex >= static_cast<int>(srcSkeleton.clips.size())) {
        FPS_LOG_ERROR("RetargetClip: invalid source clip index %d", srcClipIndex);
        return false;
    }

    const AnimationClip& srcClip = srcSkeleton.clips[srcClipIndex];
    const float srcHeight = EstimateSkeletonHipHeight(srcSkeleton, srcMap);
    const float dstHeight = EstimateSkeletonHipHeight(dstSkeleton, dstMap);
    const float heightRatio = std::clamp(dstHeight / srcHeight, 0.05f, 25.0f);
    const glm::quat alignQ = (std::abs(options.sourceYawOffsetDeg) > 0.001f)
        ? glm::angleAxis(glm::radians(options.sourceYawOffsetDeg), glm::vec3{0.0f, 1.0f, 0.0f})
        : glm::quat{1.0f, 0.0f, 0.0f, 0.0f};

    // Build source bind rotations and target adjusted bind rotations (including upper/lower arm rest-pose fixes)
    std::vector<glm::quat> srcLocalBinds(srcSkeleton.bones.size());
    for (size_t i = 0; i < srcSkeleton.bones.size(); ++i) {
        srcLocalBinds[i] = srcSkeleton.bones[i].bindRotation;
    }

    SkeletonPose dstAdjPose;
    BuildAdjustedBindPose(dstSkeleton, dstMap, options, dstAdjPose);
    std::vector<glm::quat> dstLocalBinds(dstSkeleton.bones.size());
    for (size_t i = 0; i < dstSkeleton.bones.size(); ++i) {
        dstLocalBinds[i] = (static_cast<int>(i) < dstAdjPose.boneCount)
            ? dstAdjPose.local[i].rotation
            : dstSkeleton.bones[i].bindRotation;
    }

    std::vector<glm::quat> srcGlobalBind, srcParentGlobalBind;
    std::vector<glm::quat> dstGlobalBind, dstParentGlobalBind;
    ComputeGlobalRotsFromLocals(srcSkeleton, srcLocalBinds, srcGlobalBind, srcParentGlobalBind);
    ComputeGlobalRotsFromLocals(dstSkeleton, dstLocalBinds, dstGlobalBind, dstParentGlobalBind);

    AnimationClip result;
    result.name = customName.empty() ? (srcClip.name + " (Retargeted)") : customName;
    result.duration = srcClip.duration;

    // Build reverse lookup: srcBoneIndex -> HumanoidBone slot
    std::array<int, kMaxBones> srcBoneToDstBone;
    std::array<HumanoidBone, kMaxBones> srcBoneToSlot;
    std::array<bool, kMaxBones> isRootOrHips;
    srcBoneToDstBone.fill(-1);
    srcBoneToSlot.fill(HumanoidBone::Count);
    isRootOrHips.fill(false);

    for (size_t s = 0; s < kHumanoidBoneCount; ++s) {
        const int srcIdx = srcMap.boneIndices[s];
        const int dstIdx = dstMap.boneIndices[s];
        if (srcIdx >= 0 && srcIdx < kMaxBones &&
            dstIdx >= 0 && dstIdx < static_cast<int>(dstSkeleton.bones.size())) {
            srcBoneToDstBone[srcIdx] = dstIdx;
            const auto slot = static_cast<HumanoidBone>(s);
            srcBoneToSlot[srcIdx] = slot;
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
        const glm::quat srcParentG = glm::normalize(alignQ * srcParentGlobalBind[srcTrack.boneIndex]);
        const glm::quat invSrcParentG = glm::inverse(srcParentG);
        const glm::quat dstParentG = dstParentGlobalBind[dstBoneIdx];
        const glm::quat invDstParentG = glm::inverse(dstParentG);

        BoneAnimationTrack dstTrack;
        dstTrack.boneIndex = dstBoneIdx;

        // Character-space bind-pose delta retargeting using target's adjusted bind pose:
        //   deltaWorld   = srcParentG * (srcAnimLocal * inv(srcBindLocal)) * inv(srcParentG)
        //   dstAnimLocal = inv(dstParentG) * deltaWorld * dstParentG * dstAdjBindLocal
        const glm::quat invSrcBind = glm::inverse(srcBone.bindRotation);
        const glm::quat preQ = invDstParentG * srcParentG;
        const glm::quat postQ = invSrcBind * invSrcParentG * dstParentG * dstLocalBinds[dstBoneIdx];
        dstTrack.rotations.reserve(srcTrack.rotations.size());
        for (const KeyframeQuat& k : srcTrack.rotations) {
            dstTrack.rotations.push_back({k.time, glm::normalize(preQ * k.value * postQ)});
        }

        // Retarget translation for Root / Hips in character space (accounting for parent/Armature scales)
        if (isRootOrHips[srcTrack.boneIndex] && !srcTrack.positions.empty()) {
            const float srcParentScale = ComputeParentWorldScale(srcSkeleton, srcTrack.boneIndex);
            const float dstParentScale = ComputeParentWorldScale(dstSkeleton, dstBoneIdx);
            const float posScale = (srcParentScale * heightRatio) / dstParentScale;
            dstTrack.positions.reserve(srcTrack.positions.size());
            for (const KeyframeVec3& k : srcTrack.positions) {
                glm::vec3 deltaWorld = srcParentG * ((k.value - srcBone.bindTranslation) * posScale);
                if (options.lockRootXZ) {
                    // Strip horizontal root motion (X/Z) while preserving vertical (Y) bob/crouch/death
                    deltaWorld.x = 0.0f;
                    deltaWorld.z = 0.0f;
                }
                const glm::vec3 dstLocalDelta = invDstParentG * deltaWorld;
                dstTrack.positions.push_back({k.time, dstBone.bindTranslation + dstLocalDelta});
            }
        }

        // Keep target bone's bindScale intact (avoids 0.01/100x FBX unit-scale mismatch collapsing root bones)
        // Only copy scale keyframes if the target track explicitly needs bindScale preservation.
        // Leaving dstTrack.scales empty causes SampleClipPose to use dstBone.bindScale automatically.

        result.tracks.push_back(std::move(dstTrack));
    }

    if (result.tracks.empty()) {
        FPS_LOG_WARN("RetargetClip: 0 matching mapped bones between source and target skeletons.");
        return false;
    }

    FPS_LOG_INFO("Retargeted clip '%s' -> '%s' (%zu tracks, height scale %.2fx%s)",
                 srcClip.name.c_str(), result.name.c_str(), result.tracks.size(), heightRatio,
                 options.lockRootXZ ? ", rootXZ locked" : "");
    outClip = std::move(result);
    return true;
}

} // namespace fps::assets
