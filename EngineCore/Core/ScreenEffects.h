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

        // Trauma camera shake decay (quadratic feel)
        if (m_shakeTrauma > 0.0001f) {
            m_shakePhase += fixedDt * 48.0f;
            const float shake = m_shakeTrauma * m_shakeTrauma * m_maxShakeRad;
            m_shakeOffset.x = std::sin(m_shakePhase * 1.13f) * shake;
            m_shakeOffset.y = std::cos(m_shakePhase * 1.47f) * shake;
            m_shakeTrauma = std::max(0.0f, m_shakeTrauma - fixedDt * 1.85f);
            if (m_shakeTrauma <= 0.0001f) {
                m_shakeOffset = {0.0f, 0.0f};
                m_maxShakeRad = 0.045f;
            }
        } else {
            m_shakeOffset = {0.0f, 0.0f};
        }
    }

    [[nodiscard]] glm::vec4 GetFadeOverlayColor() const {
        return {m_fadeColor.r, m_fadeColor.g, m_fadeColor.b, m_fadeAlpha};
    }

    [[nodiscard]] glm::vec2 GetShakeYawPitchRad() const { return m_shakeOffset; }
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
};

} // namespace fps::core
