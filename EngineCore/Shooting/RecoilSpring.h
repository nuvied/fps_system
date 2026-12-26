#pragma once

#include "Shooting/WeaponConfig.h"

#include <glm/vec2.hpp>
#include <cstdint>

namespace fps::shooting {

// Fixed-timestep spring-damper recoil + dynamic spread/bloom calculator
class RecoilSpring {
public:
    void Reset();
    void ApplyShotKick(const RecoilConfig& cfg, float adsAlpha = 0.0f);
    void FixedUpdate(float fixedDt, const RecoilConfig& cfg);

    // Returns current pitch/yaw offset in radians (x = yaw, y = pitch)
    [[nodiscard]] glm::vec2 GetRecoilRadians() const;
    // Returns visual kickback scalar [0..1] for viewmodel Z-kick
    [[nodiscard]] float GetViewmodelKick() const { return m_viewmodelKick; }

    [[nodiscard]] float ComputeSpreadDegrees(const RecoilConfig& cfg,
                                             float adsAlpha,
                                             float horizontalSpeed,
                                             bool isGrounded) const;

    // Deterministic lightweight PRNG for yaw kick & spread cone
    float NextRandomFloat(float minVal, float maxVal);

private:
    glm::vec2 m_currentDeg{0.0f, 0.0f}; // x = yaw deg, y = pitch deg
    glm::vec2 m_targetDeg{0.0f, 0.0f};
    float m_bloomDeg = 0.0f;
    float m_viewmodelKick = 0.0f;
    uint32_t m_rngState = 0x13579BDFu;
};

} // namespace fps::shooting
