#include "Platform/AimAssist.h"
#include "Physics/PhysicsWorld.h"

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cmath>

namespace fps::platform {

AimAssistResult AimAssist::Evaluate(const physics::PhysicsWorld& physics,
                                    const glm::vec3& eyePos,
                                    const glm::vec3& forward,
                                    const glm::vec3& right,
                                    const glm::vec3& up,
                                    const glm::vec2& rawLookDelta,
                                    bool autoFireEnabled,
                                    float fixedDt,
                                    const std::function<bool(uint32_t)>& isValidHostile) const {
    AimAssistResult out{};
    out.adjustedLookDelta = rawLookDelta;

    if (!m_config.enabled) {
        return out;
    }

    auto isTargetValid = [&](const physics::RaycastHit& h) -> bool {
        if (!h.hit || !h.isHitbox) return false;
        if (isValidHostile && !isValidHostile(h.entityId)) return false;
        return true;
    };

    // Center raycast for exact crosshair lock + slowdown + auto-fire (alive Hostiles only)
    const physics::RaycastHit centerHit = physics.Raycast(eyePos, forward, m_config.maxRange, true);
    if (isTargetValid(centerHit)) {
        out.onTarget = true;
        out.adjustedLookDelta = rawLookDelta * m_config.slowdownFactor;
        out.autoFireTriggered = autoFireEnabled;
        return out;
    }

    // Subtle cone magnetism only when player is actively aiming/moving crosshair
    const float inputMag = glm::length(rawLookDelta);
    if (inputMag > 0.0001f) {
        const float coneTan = std::tan(glm::radians(m_config.coneAngleDeg));
        const glm::vec2 offsets[4] = {
            { coneTan, 0.0f},
            {-coneTan, 0.0f},
            {0.0f,  coneTan},
            {0.0f, -coneTan}
        };

        for (const glm::vec2& off : offsets) {
            const glm::vec3 probeDir = glm::normalize(forward + right * off.x + up * off.y);
            const physics::RaycastHit probeHit = physics.Raycast(eyePos, probeDir, m_config.maxRange, true);
            if (isTargetValid(probeHit)) {
                const glm::vec3 toTarget = glm::normalize(probeHit.point - eyePos);
                const float yawErr = glm::dot(toTarget, right);
                const float pitchErr = glm::dot(toTarget, up);
                const float pull = std::min(1.0f, m_config.magnetismStrength * fixedDt);
                out.adjustedLookDelta.x += yawErr * pull;
                out.adjustedLookDelta.y -= pitchErr * pull;
                break;
            }
        }
    }

    return out;
}

} // namespace fps::platform
