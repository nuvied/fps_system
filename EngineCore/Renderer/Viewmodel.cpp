#include "Renderer/Viewmodel.h"
#include "Renderer/ForwardRenderer.h"
#include "Renderer/MaterialManager.h"
#include "Renderer/Model.h"
#include "Scene/ModelManager.h"
#include "Shooting/WeaponStateMachine.h"

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace fps::renderer {

bool Viewmodel::Initialize() {
    Destroy();

    m_metalTex.CreateGrayboxGrid(128, 0x3A404AFF, 0x22262DFF, 0x2F353EFF);
    m_armTex.CreateGrayboxGrid(128, 0x5A6454FF, 0x3D4439FF, 0x4E5748FF);

    m_armMesh = Mesh::CreateBox({0.07f, 0.07f, 0.34f}, 0.5f);

    // Pistol parts
    m_pistolSlide = Mesh::CreateBox({0.036f, 0.042f, 0.22f}, 0.3f);
    m_pistolGrip  = Mesh::CreateBox({0.032f, 0.11f,  0.055f}, 0.3f);

    // Rifle parts
    m_rifleReceiver = Mesh::CreateBox({0.052f, 0.075f, 0.36f}, 0.4f);
    m_rifleBarrel   = Mesh::CreateBox({0.022f, 0.022f, 0.32f}, 0.4f);
    m_rifleMag      = Mesh::CreateBox({0.034f, 0.14f,  0.065f}, 0.4f);

    // Sniper parts
    m_sniperBody   = Mesh::CreateBox({0.056f, 0.072f, 0.48f}, 0.5f);
    m_sniperBarrel = Mesh::CreateBox({0.024f, 0.024f, 0.52f}, 0.5f);
    m_sniperScope  = Mesh::CreateBox({0.042f, 0.042f, 0.24f}, 0.4f);
    return true;
}

void Viewmodel::Destroy() {
    m_armMesh.Destroy();
    m_pistolSlide.Destroy();
    m_pistolGrip.Destroy();
    m_rifleReceiver.Destroy();
    m_rifleBarrel.Destroy();
    m_rifleMag.Destroy();
    m_sniperBody.Destroy();
    m_sniperBarrel.Destroy();
    m_sniperScope.Destroy();
    m_metalTex.Destroy();
    m_armTex.Destroy();
    m_boundModelKey.clear();
    m_lastSlot = -1;
    m_lastAmmoInMag = -1;
    m_oneShotTimer = 0.0f;
}

void Viewmodel::Update(float dt,
                       const shooting::WeaponStateMachine& weapons,
                       scene::ModelManager& models) {
    if (!weapons.HasActiveWeapon()) {
        return;
    }

    const auto& active = weapons.GetActiveWeapon();
    const auto& vm = active.config.viewmodel;
    const int slot = weapons.GetActiveSlot();
    const auto state = weapons.GetState();

    if (vm.modelPath.empty()) {
        m_lastSlot = slot;
        m_lastAmmoInMag = active.ammoInMag;
        m_lastState = state;
        return;
    }

    const Model* mdl = models.GetOrLoad(vm.modelPath, vm.textureDir);
    if (!mdl || !mdl->HasSkinning()) {
        m_lastSlot = slot;
        m_lastAmmoInMag = active.ammoInMag;
        m_lastState = state;
        return;
    }

    const std::string key = vm.modelPath + "|" + vm.textureDir;
    const auto& clips = mdl->GetSkeleton().clips;
    const int clipCount = static_cast<int>(clips.size());

    auto playClip = [&](int clipIdx, bool loop, bool oneShot) {
        if (clipIdx < 0 || clipIdx >= clipCount) return;
        m_animator.Play(clipIdx, loop);
        if (oneShot) {
            const float spd = std::max(vm.animSpeed, 0.1f);
            m_oneShotTimer = clips[clipIdx].duration / spd;
        } else {
            m_oneShotTimer = 0.0f;
        }
    };

    if (m_boundModelKey != key || m_lastSlot != slot) {
        m_boundModelKey = key;
        m_animator.SetSkeleton(&mdl->GetSkeleton());
        m_animator.SetSpeed(std::max(vm.animSpeed, 0.05f));
        if (vm.equipClipIndex >= 0 && vm.equipClipIndex < clipCount) {
            playClip(vm.equipClipIndex, false, true);
        } else if (vm.idleClipIndex >= 0 && vm.idleClipIndex < clipCount) {
            playClip(vm.idleClipIndex, true, false);
        }
        m_lastSlot = slot;
        m_lastAmmoInMag = active.ammoInMag;
        m_lastState = state;
    }

    m_animator.SetSpeed(std::max(vm.animSpeed, 0.05f));

    // Trigger Reload clip on entering Reloading
    if (state == shooting::WeaponState::Reloading && m_lastState != shooting::WeaponState::Reloading) {
        if (vm.reloadClipIndex >= 0 && vm.reloadClipIndex < clipCount) {
            playClip(vm.reloadClipIndex, false, true);
        }
    }
    // Trigger Equip clip on entering Equipping
    else if (state == shooting::WeaponState::Equipping && m_lastState != shooting::WeaponState::Equipping) {
        if (vm.equipClipIndex >= 0 && vm.equipClipIndex < clipCount) {
            playClip(vm.equipClipIndex, false, true);
        }
    }
    // Trigger Fire clip whenever a round is fired
    else if (slot == m_lastSlot && active.ammoInMag < m_lastAmmoInMag && m_lastAmmoInMag >= 0) {
        if (vm.fireClipIndex >= 0 && vm.fireClipIndex < clipCount) {
            playClip(vm.fireClipIndex, false, true);
        }
    }

    if (m_oneShotTimer > 0.0f) {
        m_oneShotTimer = std::max(0.0f, m_oneShotTimer - dt);
        if (m_oneShotTimer <= 0.0f && state != shooting::WeaponState::Reloading) {
            if (vm.idleClipIndex >= 0 && vm.idleClipIndex < clipCount) {
                m_animator.CrossFade(vm.idleClipIndex, 0.12f, true);
            }
        }
    } else if (state == shooting::WeaponState::Idle || state == shooting::WeaponState::ADS) {
        if (vm.idleClipIndex >= 0 && vm.idleClipIndex < clipCount && m_animator.GetActiveClipIndex() != vm.idleClipIndex) {
            m_animator.CrossFade(vm.idleClipIndex, 0.12f, true);
        }
    }

    m_animator.Update(dt);
    m_lastSlot = slot;
    m_lastAmmoInMag = active.ammoInMag;
    m_lastState = state;
}

void Viewmodel::SubmitDraws(ForwardRenderer& renderer,
                            const shooting::WeaponStateMachine& weapons,
                            scene::ModelManager* models,
                            MaterialManager* materials) const {
    if (!weapons.HasActiveWeapon()) {
        return;
    }

    const auto& active = weapons.GetActiveWeapon();
    const std::string& id = active.config.id;
    const auto& vmCfg = active.config.viewmodel;
    const float adsAlpha = weapons.GetAdsAlpha();

    // Hide sniper mesh when fully scoped in
    if (id == "sniper_m24" && adsAlpha > 0.78f) {
        return;
    }

    const glm::vec3 hipOffset = active.config.handling.viewmodelOffset;
    const glm::vec3 adsOffset = vmCfg.adsOffset;
    glm::vec3 offset = glm::mix(hipOffset, adsOffset, adsAlpha);

    // Recoil kickback
    const float kick = weapons.GetViewmodelKick();
    offset.z += kick * 0.055f;
    offset.y += kick * 0.012f;

    float pitchTilt = kick * 0.14f;
    float rollTilt = 0.0f;

    // Procedural fallback tilt when no custom animation clip is mapped for the active state
    const auto state = weapons.GetState();
    const float prog = weapons.GetStateProgress();
    const bool hasCustomReload = !vmCfg.modelPath.empty() && vmCfg.reloadClipIndex >= 0;
    const bool hasCustomEquip = !vmCfg.modelPath.empty() && vmCfg.equipClipIndex >= 0;

    if (state == shooting::WeaponState::Reloading && !hasCustomReload) {
        const float wave = std::sin(prog * 3.14159265f);
        offset.y -= wave * 0.16f;
        pitchTilt -= wave * 0.55f;
        rollTilt += wave * 0.35f;
    } else if (state == shooting::WeaponState::Unequipping && !hasCustomEquip) {
        offset.y -= prog * 0.28f;
        pitchTilt -= prog * 0.5f;
    } else if (state == shooting::WeaponState::Equipping && !hasCustomEquip) {
        const float inv = 1.0f - prog;
        offset.y -= inv * 0.28f;
        pitchTilt -= inv * 0.5f;
    }

    glm::mat4 base(1.0f);
    base = glm::translate(base, offset);
    base = glm::rotate(base, pitchTilt, glm::vec3{1.0f, 0.0f, 0.0f});
    base = glm::rotate(base, rollTilt, glm::vec3{0.0f, 0.0f, 1.0f});

    // 1. Custom FBX / glTF / GLB Rigged Weapon Viewmodel
    if (models && !vmCfg.modelPath.empty()) {
        if (const Model* mdl = models->GetOrLoad(vmCfg.modelPath, vmCfg.textureDir)) {
            glm::mat4 modelWorld = base;
            modelWorld = glm::rotate(modelWorld, glm::radians(vmCfg.rotationDeg.y), {0.0f, 1.0f, 0.0f});
            modelWorld = glm::rotate(modelWorld, glm::radians(vmCfg.rotationDeg.x), {1.0f, 0.0f, 0.0f});
            modelWorld = glm::rotate(modelWorld, glm::radians(vmCfg.rotationDeg.z), {0.0f, 0.0f, 1.0f});
            modelWorld = glm::scale(modelWorld, glm::vec3{std::max(vmCfg.scale, 0.001f)});

            const GpuMaterial* ovMat = (materials && !vmCfg.materialPath.empty())
                ? materials->GetOrLoad(vmCfg.materialPath) : nullptr;

            const glm::mat4* bonePtr = nullptr;
            int boneCount = 0;
            if (mdl->HasSkinning() && m_animator.GetBoneCount() > 0) {
                bonePtr = m_animator.GetFinalBoneMatrices().data();
                boneCount = m_animator.GetBoneCount();
            }

            const auto& nodes = mdl->GetNodes();
            const auto& subs = mdl->GetSubMeshes();
            if (nodes.empty()) {
                SkinnedDrawCommand cmd{};
                cmd.modelAsset = mdl;
                cmd.model = modelWorld;
                cmd.tint = {1.0f, 1.0f, 1.0f, 1.0f};
                cmd.boneMatrices = bonePtr;
                cmd.boneCount = boneCount;
                cmd.subMeshIndex = -1;
                cmd.materialOverride = ovMat;
                renderer.SubmitViewmodelSkinned(cmd);
            } else {
                std::vector<glm::mat4> nodeWorld(nodes.size(), glm::mat4(1.0f));
                for (size_t ni = 0; ni < nodes.size(); ++ni) {
                    const auto& nd = nodes[ni];
                    const glm::mat4 pMat = (nd.parentIndex >= 0 && nd.parentIndex < static_cast<int>(ni))
                        ? nodeWorld[nd.parentIndex] : modelWorld;
                    nodeWorld[ni] = pMat * nd.localMatrix;
                    if (nd.subMeshIndices.empty() || nd.isColliderNode) continue;

                    for (int subIdx : nd.subMeshIndices) {
                        if (subIdx < 0 || subIdx >= static_cast<int>(subs.size())) continue;
                        SkinnedDrawCommand cmd{};
                        cmd.modelAsset = mdl;
                        cmd.model = subs[subIdx].isSkinned ? modelWorld : nodeWorld[ni];
                        cmd.tint = {1.0f, 1.0f, 1.0f, 1.0f};
                        cmd.boneMatrices = bonePtr;
                        cmd.boneCount = boneCount;
                        cmd.subMeshIndex = subIdx;
                        cmd.materialOverride = ovMat;
                        renderer.SubmitViewmodelSkinned(cmd);
                    }
                }
            }
            return;
        }
    }

    // 2. Fallback: Procedural Graybox Viewmodel
    auto submitPart = [&](const Mesh& mesh, const Texture& tex, const glm::vec3& localPos, const glm::vec4& tint) {
        renderer.SubmitViewmodel({
            .mesh = &mesh,
            .texture = &tex,
            .model = glm::translate(base, localPos),
            .tint = tint
        });
    };

    // Right forearm
    submitPart(m_armMesh, m_armTex, {0.05f, -0.09f, 0.22f}, {0.9f, 0.92f, 0.88f, 1.0f});

    if (id == "pistol_m9") {
        submitPart(m_pistolSlide, m_metalTex, {0.0f, 0.01f, -0.02f}, {0.65f, 0.68f, 0.74f, 1.0f});
        submitPart(m_pistolGrip,  m_metalTex, {0.0f, -0.055f, 0.045f}, {0.32f, 0.34f, 0.38f, 1.0f});
    } else if (id == "sniper_m24") {
        submitPart(m_sniperBody,   m_metalTex, {0.0f, -0.01f, -0.05f}, {0.42f, 0.48f, 0.38f, 1.0f});
        submitPart(m_sniperBarrel, m_metalTex, {0.0f,  0.015f, -0.45f}, {0.26f, 0.28f, 0.32f, 1.0f});
        submitPart(m_sniperScope,  m_metalTex, {0.0f,  0.058f, -0.08f}, {0.18f, 0.20f, 0.24f, 1.0f});
        // Left support forearm
        submitPart(m_armMesh, m_armTex, {-0.10f, -0.09f, 0.02f}, {0.88f, 0.90f, 0.86f, 1.0f});
    } else {
        // Default: M4 Carbine rifle
        submitPart(m_rifleReceiver, m_metalTex, {0.0f, 0.0f, -0.04f}, {0.35f, 0.38f, 0.44f, 1.0f});
        submitPart(m_rifleBarrel,   m_metalTex, {0.0f, 0.012f, -0.34f}, {0.24f, 0.26f, 0.30f, 1.0f});
        submitPart(m_rifleMag,      m_metalTex, {0.0f, -0.095f, -0.06f}, {0.28f, 0.30f, 0.34f, 1.0f});
        submitPart(m_armMesh, m_armTex, {-0.09f, -0.085f, 0.04f}, {0.88f, 0.90f, 0.86f, 1.0f});
    }
}

} // namespace fps::renderer
