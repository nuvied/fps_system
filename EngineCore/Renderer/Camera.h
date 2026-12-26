#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace fps::renderer {

class Camera {
public:
    void SetPosition(const glm::vec3& position) { m_position = position; }
    void SetYawPitch(float yawRadians, float pitchRadians);
    void AddLookDelta(float deltaYaw, float deltaPitch);
    void SetRecoilOffset(const glm::vec2& recoilYawPitchRad) { m_recoilOffset = recoilYawPitchRad; }
    void SetRollOffset(float rollRadians) { m_rollOffset = rollRadians; }

    void SetPerspective(float fovYDegrees, float aspect, float nearPlane, float farPlane);
    void SetFov(float fovYDegrees) { m_fovYDegrees = fovYDegrees; }

    [[nodiscard]] const glm::vec3& GetPosition() const { return m_position; }
    [[nodiscard]] float GetYaw() const { return m_yaw; }
    [[nodiscard]] float GetPitch() const { return m_pitch; }
    [[nodiscard]] float GetFov() const { return m_fovYDegrees; }
    [[nodiscard]] float GetAspect() const { return m_aspect; }

    [[nodiscard]] glm::vec3 GetForward() const;
    [[nodiscard]] glm::vec3 GetForwardFlat() const;
    [[nodiscard]] glm::vec3 GetRight() const;
    [[nodiscard]] glm::vec3 GetUp() const;

    [[nodiscard]] glm::mat4 GetViewMatrix() const;
    [[nodiscard]] glm::mat4 GetProjectionMatrix() const;

private:
    glm::vec3 m_position{0.0f, 1.65f, 0.0f};
    float m_yaw = 0.0f;    // radians, 0 looks along -Z
    float m_pitch = 0.0f;  // radians, clamped to +/-89 deg
    glm::vec2 m_recoilOffset{0.0f, 0.0f}; // x = yaw rad, y = pitch rad
    float m_rollOffset = 0.0f;            // radians, camera roll tilt (hit flinch / melee shake)

    float m_fovYDegrees = 75.0f;
    float m_aspect = 16.0f / 9.0f;
    float m_nearPlane = 0.08f;
    float m_farPlane = 250.0f;
};

} // namespace fps::renderer
