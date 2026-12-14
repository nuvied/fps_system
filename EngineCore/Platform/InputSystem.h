#pragma once

#include "Platform/InputState.h"

#include <SDL3/SDL_events.h>
#include <cstdint>

struct SDL_Sensor;

namespace fps::ui {
struct UILayout;
}

namespace fps::platform {

class Window;

class InputSystem {
public:
    InputSystem();
    ~InputSystem();

    void InitializeSensors();
    void ShutdownSensors();

    void BeginFrame();
    void ProcessEvent(const SDL_Event& event, const Window& window);
    void EndFramePoll();

    // Clears edge-triggered actions and accumulated look delta once consumed by a fixed step
    void ConsumeFixedStepActions();

    [[nodiscard]] const InputState& GetState() const { return m_state; }
    [[nodiscard]] const TouchHudState& GetTouchHud() const { return m_touchHud; }

    void SetMouseSensitivity(float sensitivity) { m_mouseSensitivity = sensitivity; }
    void SetTouchLookSensitivity(float sensitivity) { m_touchLookSensitivity = sensitivity; }
    void SetGyroSensitivity(float sensitivity) { m_gyroSensitivity = sensitivity; }
    void SetGyroEnabled(bool enabled) { m_touchHud.gyroEnabled = enabled; }
    void SetTouchHudVisible(bool visible) { m_touchHud.visible = visible; }
    void SetProfilerVisible(bool visible) { m_profilerVisible = visible; }
    [[nodiscard]] bool IsProfilerVisible() const { return m_profilerVisible; }
    void SyncTouchButtonsFromLayout(const ui::UILayout& layout, int viewportW, int viewportH);
    void SetAutoFireEnabled(bool enabled) {
        m_touchHud.autoFireEnabled = enabled;
        m_state.autoFireEnabled = enabled;
    }

private:
    InputState m_state{};
    TouchHudState m_touchHud{};

    // PC keyboard movement latches
    bool m_keyW = false;
    bool m_keyS = false;
    bool m_keyA = false;
    bool m_keyD = false;

    // Mobile dual-zone touch state + dedicated button fingers
    bool m_moveTouchActive = false;
    SDL_FingerID m_moveFingerId = 0;

    bool m_lookTouchActive = false;
    SDL_FingerID m_lookFingerId = 0;

    bool m_fireTouchActive = false;
    SDL_FingerID m_fireFingerId = 0;

    bool m_adsTouchActive = false;
    SDL_FingerID m_adsFingerId = 0;

    int m_nextTouchWeaponSlot = 0;

    // Optional gyroscope sensor (mobile fine-aiming)
    SDL_Sensor* m_gyroSensor = nullptr;
    uint32_t m_gyroInstanceId = 0;

    float m_mouseSensitivity = 0.0022f;
    float m_touchLookSensitivity = 3.2f;
    float m_gyroSensitivity = 0.0085f;
    bool m_profilerVisible = false;
};

} // namespace fps::platform
