#include "Platform/InputSystem.h"
#include "Platform/Window.h"
#include "Core/Log.h"
#include "UI/UILayout.h"

#include <SDL3/SDL_sensor.h>
#include <glm/geometric.hpp>
#include <algorithm>

namespace fps::platform {

InputSystem::InputSystem() {
#if defined(FPS_PLATFORM_ANDROID) || defined(FPS_PLATFORM_IOS)
    m_touchHud.visible = true;
    m_touchHud.autoFireEnabled = true;
    m_state.autoFireEnabled = true;
#else
    m_touchHud.visible = false;
    m_touchHud.autoFireEnabled = false;
    m_state.autoFireEnabled = false;
#endif
}

InputSystem::~InputSystem() {
    ShutdownSensors();
}

void InputSystem::InitializeSensors() {
    ShutdownSensors();

    int count = 0;
    SDL_SensorID* sensors = SDL_GetSensors(&count);
    if (!sensors) {
        return;
    }

    for (int i = 0; i < count; ++i) {
        if (SDL_GetSensorTypeForID(sensors[i]) == SDL_SENSOR_GYRO) {
            m_gyroSensor = SDL_OpenSensor(sensors[i]);
            if (m_gyroSensor) {
                m_gyroInstanceId = sensors[i];
                FPS_LOG_INFO("Gyroscope sensor initialized for fine-aiming: %s", SDL_GetSensorName(m_gyroSensor));
                break;
            }
        }
    }
    SDL_free(sensors);
}

void InputSystem::ShutdownSensors() {
    if (m_gyroSensor) {
        SDL_CloseSensor(m_gyroSensor);
        m_gyroSensor = nullptr;
        m_gyroInstanceId = 0;
    }
}

void InputSystem::BeginFrame() {
    m_state.pausePressed = false;
}

void InputSystem::ProcessEvent(const SDL_Event& event, const Window& window) {
    switch (event.type) {
        case SDL_EVENT_KEY_DOWN: {
            if (event.key.repeat) {
                break;
            }
            switch (event.key.scancode) {
                case SDL_SCANCODE_W: m_keyW = true; break;
                case SDL_SCANCODE_S: m_keyS = true; break;
                case SDL_SCANCODE_A: m_keyA = true; break;
                case SDL_SCANCODE_D: m_keyD = true; break;
                case SDL_SCANCODE_SPACE: m_state.jumpPressed = true; break;
                case SDL_SCANCODE_LSHIFT: m_state.sprintHeld = true; break;
                case SDL_SCANCODE_LCTRL:
                case SDL_SCANCODE_C: m_state.crouchHeld = true; break;
                case SDL_SCANCODE_G: m_state.grenadePressed = true; break;
                case SDL_SCANCODE_V: m_state.meleePressed = true; break;
                case SDL_SCANCODE_RETURN: m_state.menuConfirmPressed = true; break;
                case SDL_SCANCODE_R: m_state.reloadPressed = true; break;
                case SDL_SCANCODE_1: m_state.weaponSwitch = 0; break;
                case SDL_SCANCODE_2: m_state.weaponSwitch = 1; break;
                case SDL_SCANCODE_3: m_state.weaponSwitch = 2; break;
                case SDL_SCANCODE_4: m_state.weaponSwitch = 3; break;
                case SDL_SCANCODE_5: m_state.weaponSwitch = 4; break;
                case SDL_SCANCODE_ESCAPE: m_state.pausePressed = true; break;
                case SDL_SCANCODE_F1:
                    m_touchHud.visible = !m_touchHud.visible;
                    FPS_LOG_INFO("Touch HUD overlay %s", m_touchHud.visible ? "ON" : "OFF");
                    break;
                case SDL_SCANCODE_F2:
                    SetAutoFireEnabled(!m_touchHud.autoFireEnabled);
                    FPS_LOG_INFO("Auto-Fire %s", m_touchHud.autoFireEnabled ? "ON" : "OFF");
                    break;
                case SDL_SCANCODE_F3:
                    m_profilerVisible = !m_profilerVisible;
                    FPS_LOG_INFO("Profiler overlay %s", m_profilerVisible ? "ON" : "OFF");
                    break;
                default: break;
            }
            break;
        }
        case SDL_EVENT_KEY_UP: {
            switch (event.key.scancode) {
                case SDL_SCANCODE_W: m_keyW = false; break;
                case SDL_SCANCODE_S: m_keyS = false; break;
                case SDL_SCANCODE_A: m_keyA = false; break;
                case SDL_SCANCODE_D: m_keyD = false; break;
                case SDL_SCANCODE_LSHIFT: m_state.sprintHeld = false; break;
                case SDL_SCANCODE_LCTRL:
                case SDL_SCANCODE_C: m_state.crouchHeld = false; break;
                default: break;
            }
            break;
        }
        case SDL_EVENT_MOUSE_MOTION: {
            if (window.IsRelativeMouseMode()) {
                m_state.lookDelta.x += event.motion.xrel * m_mouseSensitivity;
                m_state.lookDelta.y += event.motion.yrel * m_mouseSensitivity;
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if (!window.IsRelativeMouseMode()) {
                break;
            }
            if (event.button.button == SDL_BUTTON_LEFT) {
                m_state.fireHeld = true;
                m_state.firePressed = true;
            } else if (event.button.button == SDL_BUTTON_RIGHT) {
                m_state.adsHeld = true;
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            if (event.button.button == SDL_BUTTON_LEFT) {
                m_state.fireHeld = false;
            } else if (event.button.button == SDL_BUTTON_RIGHT) {
                m_state.adsHeld = false;
            }
            break;
        }
        case SDL_EVENT_SENSOR_UPDATE: {
            if (m_touchHud.gyroEnabled && m_gyroSensor && event.sensor.which == m_gyroInstanceId) {
                // Landscape gyro mapping: data[1] = yaw rate, data[0] = pitch rate (rad/s)
                const float yawRate = event.sensor.data[1];
                const float pitchRate = event.sensor.data[0];
                m_state.lookDelta.x -= yawRate * m_gyroSensitivity;
                m_state.lookDelta.y -= pitchRate * m_gyroSensitivity;
            }
            break;
        }
        case SDL_EVENT_FINGER_DOWN: {
            m_touchHud.visible = true;
            const float nx = event.tfinger.x;
            const float ny = event.tfinger.y;

            if (m_touchHud.fireBtn.Contains(nx, ny)) {
                m_fireTouchActive = true;
                m_fireFingerId = event.tfinger.fingerID;
                m_touchHud.fireDown = true;
                m_state.fireHeld = true;
                m_state.firePressed = true;
            } else if (m_touchHud.adsBtn.Contains(nx, ny)) {
                m_adsTouchActive = true;
                m_adsFingerId = event.tfinger.fingerID;
                m_touchHud.adsDown = true;
                m_state.adsHeld = true;
            } else if (m_touchHud.reloadBtn.Contains(nx, ny)) {
                m_state.reloadPressed = true;
            } else if (m_touchHud.jumpBtn.Contains(nx, ny)) {
                m_state.jumpPressed = true;
            } else if (m_touchHud.switchBtn.Contains(nx, ny)) {
                m_nextTouchWeaponSlot = (m_nextTouchWeaponSlot + 1) % 3;
                m_state.weaponSwitch = m_nextTouchWeaponSlot;
            } else if (m_touchHud.autoBtn.Contains(nx, ny)) {
                SetAutoFireEnabled(!m_touchHud.autoFireEnabled);
            } else if (nx < 0.5f && !m_moveTouchActive) {
                m_moveTouchActive = true;
                m_moveFingerId = event.tfinger.fingerID;
                m_touchHud.joystickActive = true;
                m_touchHud.joystickOrigin = {nx, ny};
                m_touchHud.joystickCurrent = {nx, ny};
            } else if (nx >= 0.5f && !m_lookTouchActive) {
                m_lookTouchActive = true;
                m_lookFingerId = event.tfinger.fingerID;
            }
            break;
        }
        case SDL_EVENT_FINGER_MOTION: {
            if (m_moveTouchActive && event.tfinger.fingerID == m_moveFingerId) {
                m_touchHud.joystickCurrent = {event.tfinger.x, event.tfinger.y};
            } else if (m_lookTouchActive && event.tfinger.fingerID == m_lookFingerId) {
                m_state.lookDelta.x += event.tfinger.dx * m_touchLookSensitivity;
                m_state.lookDelta.y += event.tfinger.dy * m_touchLookSensitivity;
            }
            break;
        }
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            if (m_fireTouchActive && event.tfinger.fingerID == m_fireFingerId) {
                m_fireTouchActive = false;
                m_touchHud.fireDown = false;
                m_state.fireHeld = false;
            } else if (m_adsTouchActive && event.tfinger.fingerID == m_adsFingerId) {
                m_adsTouchActive = false;
                m_touchHud.adsDown = false;
                m_state.adsHeld = false;
            } else if (m_moveTouchActive && event.tfinger.fingerID == m_moveFingerId) {
                m_moveTouchActive = false;
                m_touchHud.joystickActive = false;
                m_touchHud.joystickOrigin = {0.18f, 0.72f};
                m_touchHud.joystickCurrent = m_touchHud.joystickOrigin;
            } else if (m_lookTouchActive && event.tfinger.fingerID == m_lookFingerId) {
                m_lookTouchActive = false;
            }
            break;
        }
        default:
            break;
    }
}

void InputSystem::EndFramePoll() {
    glm::vec2 move{0.0f, 0.0f};

    if (m_keyD) move.x += 1.0f;
    if (m_keyA) move.x -= 1.0f;
    if (m_keyW) move.y += 1.0f;
    if (m_keyS) move.y -= 1.0f;

    if (m_moveTouchActive) {
        const glm::vec2 delta = m_touchHud.joystickCurrent - m_touchHud.joystickOrigin;
        glm::vec2 joy{delta.x / m_touchHud.joystickRadius, -delta.y / m_touchHud.joystickRadius};
        const float len = glm::length(joy);
        if (len > 1.0f) {
            joy /= len;
        }
        move += joy;
    }

    const float mag = glm::length(move);
    if (mag > 1.0f) {
        move /= mag;
    }
    m_state.moveVec2 = move;
    m_state.autoFireEnabled = m_touchHud.autoFireEnabled;
}

void InputSystem::ConsumeFixedStepActions() {
    m_state.lookDelta = {0.0f, 0.0f};
    m_state.firePressed = false;
    m_state.reloadPressed = false;
    m_state.jumpPressed = false;
    m_state.grenadePressed = false;
    m_state.meleePressed = false;
    m_state.menuConfirmPressed = false;
    m_state.weaponSwitch = -1;
}

void InputSystem::SyncTouchButtonsFromLayout(const ui::UILayout& layout, int viewportW, int viewportH) {
    if (viewportW <= 0 || viewportH <= 0) return;
    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);

    for (const auto& e : layout.elements) {
        if (!e.visible) continue;
        const ui::UIRect r = ui::ComputeElementRect(e, sw, sh, layout.safeArea);
        const TouchButtonRect norm{(r.x + r.w * 0.5f) / sw, (r.y + r.h * 0.5f) / sh, r.w / sw, r.h / sh};
        switch (e.binding) {
            case ui::UIBinding::TouchFire:     m_touchHud.fireBtn = norm; break;
            case ui::UIBinding::TouchAds:      m_touchHud.adsBtn = norm; break;
            case ui::UIBinding::TouchReload:   m_touchHud.reloadBtn = norm; break;
            case ui::UIBinding::TouchJump:     m_touchHud.jumpBtn = norm; break;
            case ui::UIBinding::TouchSwitch:   m_touchHud.switchBtn = norm; break;
            case ui::UIBinding::TouchAutoFire: m_touchHud.autoBtn = norm; break;
            default: break;
        }
    }
}

} // namespace fps::platform
