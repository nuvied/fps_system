#pragma once

#include "Assets/Animator.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"
#include "Shooting/WeaponStateMachine.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <string>

namespace fps::scene {
class ModelManager;
}

namespace fps::renderer {

class ForwardRenderer;
class MaterialManager;

struct ViewmodelMotionInput {
    glm::vec2 lookDelta{0.0f, 0.0f}; // Raw look delta this tick (mouse/stick)
    glm::vec2 moveInput{0.0f, 0.0f}; // Strafe X, Forward Y in [-1, 1]
    float horizontalSpeed = 0.0f;    // Player ground speed (m/s)
    bool grounded = true;
    bool sprinting = false;
    bool crouching = false;
    bool sliding = false;
};

class Viewmodel {
public:
    bool Initialize();
    void Destroy();

    // Advances custom FBX/glTF weapon skeleton animations + procedural FPS bob & weapon sway
    void Update(float dt,
                const shooting::WeaponStateMachine& weapons,
                scene::ModelManager& models,
                const ViewmodelMotionInput& motion = {});

    // Camera-local (right, up, forward) head-bob offset for the FPS camera
    [[nodiscard]] glm::vec3 GetCameraBobOffset() const { return m_cameraBobOffset; }

    // Active weapon viewmodel base matrix in camera-local space (includes hip/ADS blend, bob, sway, kick, reload tilt)
    [[nodiscard]] glm::mat4 ComputeBaseMatrix(const shooting::WeaponStateMachine& weapons) const;

    // Socket helpers for firing VFX (bullet/muzzle flash & shell casing ejection)
    [[nodiscard]] glm::vec3 GetMuzzleViewSpacePos(const shooting::WeaponStateMachine& weapons) const;
    [[nodiscard]] glm::vec3 GetMuzzleWorldPos(const shooting::WeaponStateMachine& weapons,
                                              const glm::vec3& camPos,
                                              const glm::vec3& camRight,
                                              const glm::vec3& camUp,
                                              const glm::vec3& camForward) const;
    [[nodiscard]] glm::vec3 GetShellEjectWorldPos(const shooting::WeaponStateMachine& weapons,
                                                  const glm::vec3& camPos,
                                                  const glm::vec3& camRight,
                                                  const glm::vec3& camUp,
                                                  const glm::vec3& camForward) const;
    [[nodiscard]] glm::vec3 GetShellEjectWorldDir(const shooting::WeaponStateMachine& weapons,
                                                  const glm::vec3& camRight,
                                                  const glm::vec3& camUp,
                                                  const glm::vec3& camForward) const;

    // Submits either the weapon's custom FBX/glTF rigged model (if configured) or procedural fallback cubes
    void SubmitDraws(ForwardRenderer& renderer,
                     const shooting::WeaponStateMachine& weapons,
                     scene::ModelManager* models = nullptr,
                     MaterialManager* materials = nullptr) const;

    // Submits a WeaponConfig (weapon + multi-material overrides + optional hands + child sockets)
    // at an arbitrary root matrix, either in Viewmodel pass (asViewmodel=true) or World/Preview pass (asViewmodel=false).
    void SubmitConfigDraws(ForwardRenderer& renderer,
                           const shooting::WeaponConfig& cfg,
                           const glm::mat4& baseMatrix,
                           scene::ModelManager* models,
                           MaterialManager* materials,
                           bool asViewmodel,
                           bool useLiveAnimator,
                           const glm::mat4* customWeaponBones = nullptr,
                           int customWeaponBoneCount = 0,
                           const glm::mat4* customHandsBones = nullptr,
                           int customHandsBoneCount = 0) const;

private:
    Texture m_metalTex;
    Texture m_armTex;

    Mesh m_armMesh;
    Mesh m_pistolSlide;
    Mesh m_pistolGrip;
    Mesh m_rifleReceiver;
    Mesh m_rifleBarrel;
    Mesh m_rifleMag;
    Mesh m_sniperBody;
    Mesh m_sniperBarrel;
    Mesh m_sniperScope;

    // Custom rigged FBX/glTF viewmodel animation state
    assets::Animator m_animator;
    std::string m_boundModelKey;
    assets::Animator m_handsAnimator;
    std::string m_boundHandsModelKey;
    int m_lastSlot = -1;
    int m_lastAmmoInMag = -1;
    shooting::WeaponState m_lastState = shooting::WeaponState::Idle;
    float m_oneShotTimer = 0.0f;
    bool m_inIdleAnim = false;
    bool m_pendingChargeAnim = false;

    // Procedural FPS head bob, weapon bob, landing dip, and look/strafe weapon sway
    float m_bobPhase = 0.0f;
    float m_idlePhase = 0.0f;
    float m_bobWeight = 0.0f;
    float m_sprintAlpha = 0.0f;
    float m_crouchAlpha = 0.0f;
    float m_landDip = 0.0f;
    bool m_wasGrounded = true;
    glm::vec3 m_cameraBobOffset{0.0f};
    glm::vec3 m_weaponBobOffset{0.0f};
    glm::vec3 m_weaponBobRot{0.0f};  // pitch, yaw, roll (radians)
    glm::vec2 m_swayOffset{0.0f};    // X, Y translation sway
    glm::vec3 m_swayRot{0.0f};       // pitch, yaw, roll (radians)
};

} // namespace fps::renderer
