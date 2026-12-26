#pragma once

#include <glm/vec2.hpp>
#include <string>

namespace fps::platform {

struct TouchButtonRect {
    float cx = 0.0f; // normalized screen [0..1]
    float cy = 0.0f;
    float w  = 0.1f;
    float h  = 0.1f;

    [[nodiscard]] bool Contains(float nx, float ny) const {
        return nx >= (cx - w * 0.5f) && nx <= (cx + w * 0.5f) &&
               ny >= (cy - h * 0.5f) && ny <= (cy + h * 0.5f);
    }
};

struct TouchHudState {
    bool visible = false;
    bool joystickActive = false;
    glm::vec2 joystickOrigin{0.18f, 0.72f};
    glm::vec2 joystickCurrent{0.18f, 0.72f};
    float joystickRadius = 0.14f;

    TouchButtonRect fireBtn  {0.86f, 0.72f, 0.14f, 0.18f};
    TouchButtonRect adsBtn   {0.73f, 0.78f, 0.10f, 0.14f};
    TouchButtonRect reloadBtn{0.73f, 0.58f, 0.10f, 0.12f};
    TouchButtonRect jumpBtn    {0.86f, 0.48f, 0.10f, 0.12f};
    TouchButtonRect switchBtn  {0.50f, 0.90f, 0.14f, 0.10f};
    TouchButtonRect autoBtn    {0.90f, 0.14f, 0.12f, 0.09f};
    TouchButtonRect interactBtn{0.50f, 0.65f, 0.24f, 0.09f};
    TouchButtonRect crouchBtn  {0.73f, 0.44f, 0.10f, 0.11f};

    bool fireDown = false;
    bool adsDown = false;
    bool crouchDown = false;
    bool autoFireEnabled = false;
    bool interactAvailable = false;
};

struct InputState {
    glm::vec2 moveVec2{0.0f, 0.0f};   // x: strafe (-1..1), y: forward (-1..1)
    glm::vec2 lookDelta{0.0f, 0.0f};  // x: yaw delta, y: pitch delta (normalized units)

    bool fireHeld = false;
    bool firePressed = false;
    bool adsHeld = false;
    bool reloadPressed = false;
    int weaponSwitch = -1;            // -1 = none, 0..N = slot index

    bool jumpPressed = false;
    bool sprintHeld = false;
    bool crouchHeld = false;
    bool grenadePressed = false;
    bool meleePressed = false;
    bool interactPressed = false;
    bool menuConfirmPressed = false;
    bool pausePressed = false;
    bool hotReloadPressed = false;
    bool toggleShadowsPressed = false;
    bool cycleRenderScalePressed = false;
    bool autoFireEnabled = false;
    bool uiClickPressed = false;
    glm::vec2 uiClickPos{0.0f, 0.0f}; // Drawable pixel coordinates of left-click / tap when cursor is free
    std::string textInputChars;       // Printable ASCII typed via SDL_EVENT_TEXT_INPUT (PC + Android on-screen keyboard)
    bool textBackspacePressed = false;
    bool textPastePressed = false;
};

} // namespace fps::platform
