#include "Renderer/Camera.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace fps::renderer {

namespace {
constexpr float kMaxPitchRad = 1.553343f; // ~89 degrees
}

void Camera::SetYawPitch(float yawRadians, float pitchRadians) {
    m_yaw = yawRadians;
    m_pitch = std::clamp(pitchRadians, -kMaxPitchRad, kMaxPitchRad);
}

void Camera::AddLookDelta(float deltaYaw, float deltaPitch) {
    m_yaw += deltaYaw;
    m_pitch = std::clamp(m_pitch - deltaPitch, -kMaxPitchRad, kMaxPitchRad);
}

void Camera::SetPerspective(float fovYDegrees, float aspect, float nearPlane, float farPlane) {
    m_fovYDegrees = fovYDegrees;
    m_aspect = (aspect > 0.0001f) ? aspect : 1.0f;
    m_nearPlane = nearPlane;
    m_farPlane = farPlane;
}

glm::vec3 Camera::GetForward() const {
    const float effYaw = m_yaw + m_recoilOffset.x;
    const float effPitch = std::clamp(m_pitch + m_recoilOffset.y, -kMaxPitchRad, kMaxPitchRad);
    const float cosPitch = std::cos(effPitch);
    return glm::normalize(glm::vec3{
        std::sin(effYaw) * cosPitch,
        std::sin(effPitch),
        -std::cos(effYaw) * cosPitch
    });
}

glm::vec3 Camera::GetForwardFlat() const {
    return glm::normalize(glm::vec3{
        std::sin(m_yaw),
        0.0f,
        -std::cos(m_yaw)
    });
}

glm::vec3 Camera::GetRight() const {
    const float effYaw = m_yaw + m_recoilOffset.x;
    return glm::normalize(glm::vec3{
        std::cos(effYaw),
        0.0f,
        std::sin(effYaw)
    });
}

glm::vec3 Camera::GetUp() const {
    return glm::normalize(glm::cross(GetRight(), GetForward()));
}

glm::mat4 Camera::GetViewMatrix() const {
    const glm::vec3 forward = GetForward();
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    if (std::abs(m_rollOffset) > 1e-5f) {
        const glm::vec3 right = GetRight();
        const glm::vec3 camUp = glm::normalize(glm::cross(right, forward));
        up = camUp * std::cos(m_rollOffset) + right * std::sin(m_rollOffset);
    }
    return glm::lookAt(m_position, m_position + forward, up);
}

glm::mat4 Camera::GetProjectionMatrix() const {
    return glm::perspective(glm::radians(m_fovYDegrees), m_aspect, m_nearPlane, m_farPlane);
}

} // namespace fps::renderer
