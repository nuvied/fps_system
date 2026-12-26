#include "Shooting/RecoilSpring.h"

#include <glm/common.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cmath>

namespace fps::shooting {

void RecoilSpring::Reset() {
    m_currentDeg = {0.0f, 0.0f};
    m_targetDeg = {0.0f, 0.0f};
    m_bloomDeg = 0.0f;
    m_viewmodelKick = 0.0f;
}

float RecoilSpring::NextRandomFloat(float minVal, float maxVal) {
    // xorshift32
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    const float unit = static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    return minVal + (maxVal - minVal) * unit;
}

void RecoilSpring::ApplyShotKick(const RecoilConfig& cfg, float adsAlpha) {
    const float recoilScale = glm::mix(1.0f, std::clamp(cfg.adsRecoilMultiplier, 0.0f, 2.0f), std::clamp(adsAlpha, 0.0f, 1.0f));
    const float yawKick = NextRandomFloat(cfg.yawKickRange.x, cfg.yawKickRange.y) * recoilScale;
    m_targetDeg.x += yawKick;
    m_targetDeg.y = std::min(m_targetDeg.y + cfg.pitchKick * recoilScale, 18.0f);
    m_bloomDeg = std::min(m_bloomDeg + cfg.bloomPerShot * recoilScale, 6.0f);
    m_viewmodelKick = std::min(m_viewmodelKick + 0.65f * recoilScale, 1.0f);
}

void RecoilSpring::FixedUpdate(float fixedDt, const RecoilConfig& cfg) {
    const float recover = std::max(cfg.recoverySpeed, 1.0f);
    // Exponential spring-damper recovery toward zero
    const float targetDecay = std::exp(-recover * fixedDt);
    m_targetDeg *= targetDecay;

    const float snap = std::min(1.0f, 28.0f * fixedDt);
    m_currentDeg = glm::mix(m_currentDeg, m_targetDeg, snap);

    m_bloomDeg = std::max(0.0f, m_bloomDeg - (recover * 0.45f) * fixedDt);
    m_viewmodelKick = std::max(0.0f, m_viewmodelKick - 6.5f * fixedDt);
}

glm::vec2 RecoilSpring::GetRecoilRadians() const {
    return {glm::radians(m_currentDeg.x), glm::radians(m_currentDeg.y)};
}

float RecoilSpring::ComputeSpreadDegrees(const RecoilConfig& cfg,
                                         float adsAlpha,
                                         float horizontalSpeed,
                                         bool isGrounded) const {
    const float base = glm::mix(cfg.hipSpreadDeg, cfg.adsSpreadDeg, std::clamp(adsAlpha, 0.0f, 1.0f));
    const float movePenalty = (horizontalSpeed * 0.22f) * glm::mix(1.0f, 0.25f, adsAlpha);
    const float airPenalty = isGrounded ? 0.0f : 2.2f;
    const float bloom = m_bloomDeg * glm::mix(1.0f, 0.35f, adsAlpha);
    return base + movePenalty + airPenalty + bloom;
}

} // namespace fps::shooting
