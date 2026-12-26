#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <functional>

namespace fps::physics {
class PhysicsWorld;
}

namespace fps::platform {

struct AimAssistConfig {
    bool enabled = true;
    float slowdownFactor = 0.48f;     // Look sensitivity multiplier when crosshair is over a hitbox
    float magnetismStrength = 2.4f;   // Subtle rotational pull toward nearby hitbox (rad/s)
    float coneAngleDeg = 3.2f;        // Cone check radius for subtle magnetism
    float maxRange = 60.0f;
};

struct AimAssistResult {
    glm::vec2 adjustedLookDelta{0.0f, 0.0f};
    bool onTarget = false;
    bool autoFireTriggered = false;
};

class AimAssist {
public:
    AimAssistResult Evaluate(const physics::PhysicsWorld& physics,
                             const glm::vec3& eyePos,
                             const glm::vec3& forward,
                             const glm::vec3& right,
                             const glm::vec3& up,
                             const glm::vec2& rawLookDelta,
                             bool autoFireEnabled,
                             float fixedDt,
                             const std::function<bool(uint32_t)>& isValidHostile = {}) const;

    AimAssistConfig& GetConfig() { return m_config; }
    const AimAssistConfig& GetConfig() const { return m_config; }

private:
    AimAssistConfig m_config{};
};

} // namespace fps::platform
