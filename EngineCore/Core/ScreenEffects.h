#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <algorithm>
#include <cmath>
#include <functional>

namespace fps::core {

// Zero-allocation screen fade (fade-in / fade-out) & trauma-based camera shake controller
class ScreenEffects {
public:
    void StartFadeIn(float durationSec = 0.45f, const glm::vec3& color = {0.0f, 0.0f, 0.0f}) {
        m_fadeColor = color;
        m_fadeAlpha = 1.0f;
        m_fadeTarget = 0.0f;
        m_fadeSpeed = 1.0f / std::max(durationSec, 0.01f);
        m_onFadeComplete = nullptr;
    }

    void StartFadeOut(float durationSec = 0.45f,
                      const glm::vec3& color = {0.0f, 0.0f, 0.0f},
                      std::function<void()> onComplete = nullptr) {
        m_fadeColor = color;
        m_fadeTarget = 1.0f;
        m_fadeSpeed = 1.0f / std::max(durationSec, 0.01f);
        m_onFadeComplete = std::move(onComplete);
    }

    void AddShake(float trauma, float maxAngleRad = 0.045f) {
        m_shakeTrauma = std::clamp(m_shakeTrauma + trauma, 0.0f, 1.0f);
        m_maxShakeRad = std::max(m_maxShakeRad, maxAngleRad);
    }

    // Heavy directional impact punch (e.g. enemy melee hit, explosion blast):
    // instant yaw/pitch/roll camera whip + FOV kick + high-intensity trauma shake.
    void AddImpactPunch(float yawRad,
                        float pitchRad,
                        float rollRad,
                        float shakeTrauma = 0.92f,
                        float maxShakeRad = 0.075f,
                        float fovKickDeg = 5.5f) {
        m_punchYawPitch.x = std::clamp(m_punchYawPitch.x + yawRad, -0.28f, 0.28f);
        m_punchYawPitch.y = std::clamp(m_punchYawPitch.y + pitchRad, -0.24f, 0.24f);
        m_punchRoll = std::clamp(m_punchRoll + rollRad, -0.28f, 0.28f);
        m_fovKickDeg = std::clamp(m_fovKickDeg + fovKickDeg, -8.0f, 12.0f);
        AddShake(shakeTrauma, maxShakeRad);
    }

    void FixedUpdate(float fixedDt) {
        // Fade progression
        if (std::abs(m_fadeAlpha - m_fadeTarget) > 0.0001f) {
            if (m_fadeAlpha < m_fadeTarget) {
                m_fadeAlpha = std::min(m_fadeTarget, m_fadeAlpha + m_fadeSpeed * fixedDt);
            } else {
                m_fadeAlpha = std::max(m_fadeTarget, m_fadeAlpha - m_fadeSpeed * fixedDt);
            }
            if (std::abs(m_fadeAlpha - m_fadeTarget) <= 0.0001f && m_onFadeComplete) {
                auto cb = std::move(m_onFadeComplete);
                m_onFadeComplete = nullptr;
                cb();
            }
        }

        // Trauma camera shake decay (quadratic feel + multi-harmonic jolt)
        if (m_shakeTrauma > 0.0001f) {
            m_shakePhase += fixedDt * 56.0f;
            const float shake = m_shakeTrauma * m_shakeTrauma * m_maxShakeRad;
            m_shakeOffset.x = (std::sin(m_shakePhase * 1.13f) * 0.72f + std::sin(m_shakePhase * 2.71f) * 0.28f) * shake;
            m_shakeOffset.y = (std::cos(m_shakePhase * 1.47f) * 0.70f + std::sin(m_shakePhase * 3.19f) * 0.30f) * shake;
            m_shakeRoll     = (std::sin(m_shakePhase * 1.83f + 0.7f) * 0.65f + std::cos(m_shakePhase * 2.93f) * 0.35f) * shake * 1.45f;
            m_shakeTrauma = std::max(0.0f, m_shakeTrauma - fixedDt * 1.65f);
            if (m_shakeTrauma <= 0.0001f) {
                m_shakeOffset = {0.0f, 0.0f};
                m_shakeRoll = 0.0f;
                m_maxShakeRad = 0.045f;
            }
        } else {
            m_shakeOffset = {0.0f, 0.0f};
            m_shakeRoll = 0.0f;
        }

        // Exponential decay of directional impact punch & FOV kick
        const float punchDecay = std::exp(-fixedDt * 8.5f);
        const float rollDecay  = std::exp(-fixedDt * 6.5f);
        const float fovDecay   = std::exp(-fixedDt * 10.0f);
        m_punchYawPitch *= punchDecay;
        m_punchRoll     *= rollDecay;
        m_fovKickDeg    *= fovDecay;
        if (std::abs(m_punchYawPitch.x) < 1e-4f) m_punchYawPitch.x = 0.0f;
        if (std::abs(m_punchYawPitch.y) < 1e-4f) m_punchYawPitch.y = 0.0f;
        if (std::abs(m_punchRoll) < 1e-4f) m_punchRoll = 0.0f;
        if (std::abs(m_fovKickDeg) < 1e-3f) m_fovKickDeg = 0.0f;
    }

    [[nodiscard]] glm::vec4 GetFadeOverlayColor() const {
        return {m_fadeColor.r, m_fadeColor.g, m_fadeColor.b, m_fadeAlpha};
    }

    [[nodiscard]] glm::vec2 GetShakeYawPitchRad() const { return m_shakeOffset + m_punchYawPitch; }
    [[nodiscard]] float GetShakeRollRad() const { return m_shakeRoll + m_punchRoll; }
    [[nodiscard]] float GetFovKickDeg() const { return m_fovKickDeg; }
    [[nodiscard]] bool IsFading() const { return std::abs(m_fadeAlpha - m_fadeTarget) > 0.001f; }

private:
    glm::vec3 m_fadeColor{0.0f, 0.0f, 0.0f};
    float m_fadeAlpha = 0.0f;
    float m_fadeTarget = 0.0f;
    float m_fadeSpeed = 2.0f;
    std::function<void()> m_onFadeComplete;

    float m_shakeTrauma = 0.0f;
    float m_maxShakeRad = 0.045f;
    float m_shakePhase = 0.0f;
    glm::vec2 m_shakeOffset{0.0f, 0.0f};
    float m_shakeRoll = 0.0f;

    glm::vec2 m_punchYawPitch{0.0f, 0.0f};
    float m_punchRoll = 0.0f;
    float m_fovKickDeg = 0.0f;
};

} // namespace fps::core
