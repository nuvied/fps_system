#include <Jolt/Jolt.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>

#include "Physics/CharacterController.h"
#include "Physics/PhysicsLayers.h"
#include "Physics/PhysicsWorld.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <algorithm>

namespace fps::physics {

struct CharacterController::Impl {
    JPH::Ref<JPH::CharacterVirtual> character;
    CharacterConfig config{};
    glm::vec3 prevPosition{0.0f};
    glm::vec3 currPosition{0.0f};
    glm::vec3 velocity{0.0f};
    glm::vec3 slideDir{0.0f, 0.0f, -1.0f};
    float currentEyeHeight = 1.62f;
    float slideTimer = 0.0f;
    float slideIFramesTimer = 0.0f;
    float slideIFramesCooldown = 0.0f;
    float footstepAccum = 0.0f;
    bool grounded = false;
    bool crouching = false;
    bool wasCrouching = false;
    bool footstepTriggered = false;
};

CharacterController::CharacterController() : m_impl(std::make_unique<Impl>()) {}

CharacterController::~CharacterController() {
    Shutdown();
}

bool CharacterController::Initialize(PhysicsWorld& world, const glm::vec3& spawnPosition, const CharacterConfig& config) {
    m_impl->config = config;

    JPH::RefConst<JPH::Shape> capsule = new JPH::CapsuleShape(config.capsuleHalfHeight, config.capsuleRadius);
    const float centerY = config.capsuleHalfHeight + config.capsuleRadius;
    JPH::RotatedTranslatedShapeSettings standingShapeSettings(
        JPH::Vec3(0.0f, centerY, 0.0f),
        JPH::Quat::sIdentity(),
        capsule);

    JPH::CharacterVirtualSettings settings;
    settings.mMaxSlopeAngle = JPH::DegreesToRadians(46.0f);
    settings.mMaxStrength = 100.0f;
    settings.mShape = standingShapeSettings.Create().Get();
    settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
    settings.mCharacterPadding = 0.02f;
    settings.mPenetrationRecoverySpeed = 1.0f;
    settings.mPredictiveContactDistance = 0.1f;
    settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -config.capsuleRadius);

    m_impl->character = new JPH::CharacterVirtual(
        &settings,
        JPH::RVec3(spawnPosition.x, spawnPosition.y, spawnPosition.z),
        JPH::Quat::sIdentity(),
        0,
        world.GetJoltSystem());

    m_impl->prevPosition = spawnPosition;
    m_impl->currPosition = spawnPosition;
    m_impl->velocity = glm::vec3{0.0f};
    m_impl->currentEyeHeight = config.eyeHeight;
    m_impl->slideTimer = 0.0f;
    m_impl->slideIFramesTimer = 0.0f;
    m_impl->slideIFramesCooldown = 0.0f;
    m_impl->footstepAccum = 0.0f;
    m_impl->grounded = false;
    m_impl->crouching = false;
    m_impl->wasCrouching = false;
    m_impl->footstepTriggered = false;
    return true;
}

void CharacterController::Shutdown() {
    if (m_impl) {
        m_impl->character = nullptr;
    }
}

void CharacterController::FixedUpdate(PhysicsWorld& world,
                                      float fixedDt,
                                      const glm::vec2& moveInput,
                                      const glm::vec3& forwardFlat,
                                      const glm::vec3& rightFlat,
                                      bool jumpPressed,
                                      bool sprintHeld,
                                      float speedMultiplier,
                                      bool crouchHeld) {
    if (!m_impl->character) {
        return;
    }

    m_impl->prevPosition = m_impl->currPosition;

    const auto groundState = m_impl->character->GetGroundState();
    m_impl->grounded = (groundState == JPH::CharacterVirtual::EGroundState::OnGround);

    m_impl->slideIFramesTimer = std::max(0.0f, m_impl->slideIFramesTimer - fixedDt);
    m_impl->slideIFramesCooldown = std::max(0.0f, m_impl->slideIFramesCooldown - fixedDt);

    // Tactical Slide trigger: pressing crouch while running/sprinting on ground
    const float horizSpeed = glm::length(glm::vec2{m_impl->velocity.x, m_impl->velocity.z});
    if (crouchHeld && !m_impl->wasCrouching && m_impl->grounded && sprintHeld && horizSpeed > 4.2f) {
        m_impl->slideTimer = 0.55f;
        m_impl->slideDir = glm::normalize(glm::vec3{m_impl->velocity.x, 0.0f, m_impl->velocity.z});
        if (m_impl->slideIFramesCooldown <= 0.0f) {
            m_impl->slideIFramesTimer = m_impl->config.slideIFramesDuration;
            m_impl->slideIFramesCooldown = 0.65f;
        }
    }
    m_impl->wasCrouching = crouchHeld;
    m_impl->crouching = crouchHeld || (m_impl->slideTimer > 0.0f);

    const float targetEye = m_impl->crouching ? m_impl->config.crouchEyeHeight : m_impl->config.eyeHeight;
    m_impl->currentEyeHeight = glm::mix(m_impl->currentEyeHeight, targetEye, std::min(1.0f, fixedDt * 12.0f));

    glm::vec3 targetHorizVel{0.0f};
    if (m_impl->slideTimer > 0.0f) {
        m_impl->slideTimer = std::max(0.0f, m_impl->slideTimer - fixedDt);
        const float slideFrac = m_impl->slideTimer / 0.55f;
        targetHorizVel = m_impl->slideDir * (m_impl->config.crouchSpeed + (m_impl->config.slideSpeed - m_impl->config.crouchSpeed) * slideFrac);
    } else {
        float baseSpeed = m_impl->config.walkSpeed;
        if (m_impl->crouching) baseSpeed = m_impl->config.crouchSpeed;
        else if (sprintHeld) baseSpeed = m_impl->config.sprintSpeed;

        const float targetSpeed = baseSpeed * speedMultiplier;
        glm::vec3 wishDir = rightFlat * moveInput.x + forwardFlat * moveInput.y;
        const float wishLen = glm::length(wishDir);
        if (wishLen > 1.0f) {
            wishDir /= wishLen;
        }
        targetHorizVel = wishDir * targetSpeed;
    }

    const float accel = m_impl->grounded ? m_impl->config.groundAccel : m_impl->config.airAccel;
    const float blend = std::clamp(accel * fixedDt, 0.0f, 1.0f);

    m_impl->velocity.x = glm::mix(m_impl->velocity.x, targetHorizVel.x, blend);
    m_impl->velocity.z = glm::mix(m_impl->velocity.z, targetHorizVel.z, blend);

    // Jump & Waist-High Cover Mantle/Vault
    if (jumpPressed) {
        if (m_impl->grounded) {
            m_impl->slideTimer = 0.0f;
            m_impl->slideIFramesTimer = 0.0f;
            m_impl->velocity.y = m_impl->config.jumpSpeed;
            m_impl->grounded = false;
        } else {
            // Check for waist-high ledge in front to mantle/vault over
            const glm::vec3 chestOrigin = m_impl->currPosition + glm::vec3{0.0f, 0.9f, 0.0f};
            const glm::vec3 headOrigin  = m_impl->currPosition + glm::vec3{0.0f, 1.55f, 0.0f};
            const auto chestHit = world.Raycast(chestOrigin, forwardFlat, 0.85f, false);
            const auto headHit  = world.Raycast(headOrigin,  forwardFlat, 0.85f, false);
            if (chestHit.hit && !headHit.hit && m_impl->velocity.y < 4.0f) {
                m_impl->velocity.y = 7.8f;
                m_impl->velocity.x = forwardFlat.x * 4.0f;
                m_impl->velocity.z = forwardFlat.z * 4.0f;
            }
        }
    } else if (m_impl->grounded && m_impl->velocity.y < 0.0f) {
        m_impl->velocity.y = 0.0f;
    } else if (!m_impl->grounded) {
        m_impl->velocity.y -= m_impl->config.gravity * fixedDt;
    }

    // Footstep cadence while walking/sprinting on ground
    if (m_impl->grounded && m_impl->slideTimer <= 0.0f && horizSpeed > 1.2f) {
        m_impl->footstepAccum += horizSpeed * fixedDt;
        const float stride = m_impl->crouching ? 1.8f : 2.35f;
        if (m_impl->footstepAccum >= stride) {
            m_impl->footstepAccum = 0.0f;
            m_impl->footstepTriggered = true;
        }
    }

    m_impl->character->SetLinearVelocity(JPH::Vec3(m_impl->velocity.x, m_impl->velocity.y, m_impl->velocity.z));

    JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
    updateSettings.mStickToFloorStepDown = JPH::Vec3(0.0f, -0.35f, 0.0f);
    updateSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, 0.35f, 0.0f);

    JPH::PhysicsSystem* jolt = world.GetJoltSystem();
    const auto bpFilter = jolt->GetDefaultBroadPhaseLayerFilter(ObjectLayers::kPlayer);
    const auto objFilter = jolt->GetDefaultLayerFilter(ObjectLayers::kPlayer);
    const JPH::BodyFilter bodyFilter;
    const JPH::ShapeFilter shapeFilter;

    m_impl->character->ExtendedUpdate(
        fixedDt,
        JPH::Vec3(0.0f, -m_impl->config.gravity, 0.0f),
        updateSettings,
        bpFilter,
        objFilter,
        bodyFilter,
        shapeFilter,
        *world.GetTempAllocator());

    const JPH::RVec3 pos = m_impl->character->GetPosition();
    m_impl->currPosition = glm::vec3(static_cast<float>(pos.GetX()),
                                     static_cast<float>(pos.GetY()),
                                     static_cast<float>(pos.GetZ()));

    const JPH::Vec3 actualVel = m_impl->character->GetLinearVelocity();
    m_impl->velocity.y = actualVel.GetY();
}

glm::vec3 CharacterController::GetInterpolatedPosition(float alpha) const {
    return glm::mix(m_impl->prevPosition, m_impl->currPosition, alpha);
}

glm::vec3 CharacterController::GetInterpolatedEyePosition(float alpha) const {
    return GetInterpolatedPosition(alpha) + glm::vec3{0.0f, m_impl->currentEyeHeight, 0.0f};
}

float CharacterController::GetHorizontalSpeed() const {
    return glm::length(glm::vec2{m_impl->velocity.x, m_impl->velocity.z});
}

bool CharacterController::IsGrounded() const {
    return m_impl->grounded;
}

bool CharacterController::IsCrouching() const {
    return m_impl->crouching;
}

bool CharacterController::IsSliding() const {
    return m_impl->slideTimer > 0.0f;
}

bool CharacterController::HasSlideIFrames() const {
    return m_impl->slideTimer > 0.0f && m_impl->slideIFramesTimer > 0.0f;
}

bool CharacterController::ConsumeFootstep() {
    const bool stepped = m_impl->footstepTriggered;
    m_impl->footstepTriggered = false;
    return stepped;
}

void CharacterController::ApplyImpulse(const glm::vec3& impulse) {
    if (!m_impl || !m_impl->character) {
        return;
    }
    m_impl->velocity += impulse;
    if (impulse.y > 0.5f) {
        m_impl->grounded = false;
    }
    m_impl->character->SetLinearVelocity(JPH::Vec3(m_impl->velocity.x, m_impl->velocity.y, m_impl->velocity.z));
}

} // namespace fps::physics
