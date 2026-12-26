#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <memory>

namespace fps::physics {

class PhysicsWorld;

struct CharacterConfig {
    float capsuleRadius = 0.35f;
    float capsuleHalfHeight = 0.55f; // Total height = 2 * (0.55 + 0.35) = 1.80 m
    float eyeHeight = 1.62f;
    float crouchEyeHeight = 1.02f;
    float walkSpeed = 5.5f;
    float sprintSpeed = 8.0f;
    float crouchSpeed = 3.2f;
    float slideSpeed = 10.5f;
    float slideIFramesDuration = 0.24f; // Brief invincibility frames at the start of a tactical slide
    float groundAccel = 45.0f;
    float airAccel = 12.0f;
    float jumpSpeed = 7.2f;
    float gravity = 20.0f;
};

class CharacterController {
public:
    CharacterController();
    ~CharacterController();

    CharacterController(const CharacterController&) = delete;
    CharacterController& operator=(const CharacterController&) = delete;

    bool Initialize(PhysicsWorld& world, const glm::vec3& spawnPosition, const CharacterConfig& config = {});
    void Shutdown();

    void FixedUpdate(PhysicsWorld& world,
                     float fixedDt,
                     const glm::vec2& moveInput,
                     const glm::vec3& forwardFlat,
                     const glm::vec3& rightFlat,
                     bool jumpPressed,
                     bool sprintHeld,
                     float speedMultiplier = 1.0f,
                     bool crouchHeld = false);

    [[nodiscard]] glm::vec3 GetInterpolatedPosition(float alpha) const;
    [[nodiscard]] glm::vec3 GetInterpolatedEyePosition(float alpha) const;
    [[nodiscard]] float GetHorizontalSpeed() const;
    [[nodiscard]] bool IsGrounded() const;
    [[nodiscard]] bool IsCrouching() const;
    [[nodiscard]] bool IsSliding() const;
    [[nodiscard]] bool HasSlideIFrames() const;
    [[nodiscard]] bool ConsumeFootstep();
    void ApplyImpulse(const glm::vec3& impulse);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace fps::physics
