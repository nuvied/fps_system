#pragma once

#include <algorithm>
#include <cstdint>

namespace fps::core {

class FixedTimestep {
public:
    explicit FixedTimestep(double fixedHz = 120.0, double maxFrameDt = 0.1, int maxSubsteps = 8)
        : m_fixedDt(1.0 / fixedHz)
        , m_maxFrameDt(maxFrameDt)
        , m_maxSubsteps(maxSubsteps) {}

    void AddFrameTime(double frameDt) {
        const double clamped = std::clamp(frameDt, 0.0, m_maxFrameDt);
        m_accumulator += clamped;
        m_substepsThisFrame = 0;
    }

    bool ShouldStep() {
        if (m_accumulator >= m_fixedDt && m_substepsThisFrame < m_maxSubsteps) {
            m_accumulator -= m_fixedDt;
            ++m_substepsThisFrame;
            return true;
        }
        if (m_substepsThisFrame >= m_maxSubsteps && m_accumulator > m_fixedDt) {
            // Prevent spiral of death by discarding excess backlog
            m_accumulator = m_fixedDt;
        }
        return false;
    }

    [[nodiscard]] float GetFixedDt() const { return static_cast<float>(m_fixedDt); }
    [[nodiscard]] float GetAlpha() const {
        return static_cast<float>(std::clamp(m_accumulator / m_fixedDt, 0.0, 1.0));
    }

private:
    double m_fixedDt = 1.0 / 120.0;
    double m_maxFrameDt = 0.1;
    double m_accumulator = 0.0;
    int m_maxSubsteps = 8;
    int m_substepsThisFrame = 0;
};

} // namespace fps::core
