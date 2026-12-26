#pragma once

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::ui {

enum class UIElementType : uint8_t {
    Panel         = 0,
    Image         = 1,
    Text          = 2,
    ProgressBar   = 3,
    Button        = 4,
    TouchJoystick = 5
};

enum class UIAnchorPreset : uint8_t {
    TopLeft = 0,
    TopCenter,
    TopRight,
    MiddleLeft,
    Center,
    MiddleRight,
    BottomLeft,
    BottomCenter,
    BottomRight,
    StretchAll
};

enum class UIBinding : uint8_t {
    None = 0,
    PlayerHealthBar,
    PlayerHealthText,
    AmmoBar,
    AmmoText,
    WeaponNameText,
    ScoreText,
    TouchFire,
    TouchAds,
    TouchReload,
    TouchJump,
    TouchSwitch,
    TouchAutoFire,
    TouchJoystick,
    MenuPlay,
    MenuQuit,
    TouchInteract,
    HudShieldBar,
    HudGrenadeBadge,
    HudMissionObjective,
    HudRadar,
    HudCompass,
    HudInteractPrompt,
    HudGameModeBanner,
    HudAlertBanner,
    HudRadioComms,
    HudKillFeed,
    TouchCrouch,
    MenuMultiplayer
};

inline const char* GetUIElementTypeName(UIElementType t) {
    switch (t) {
        case UIElementType::Panel:         return "Panel";
        case UIElementType::Image:         return "Image";
        case UIElementType::Text:          return "Text";
        case UIElementType::ProgressBar:   return "ProgressBar";
        case UIElementType::Button:        return "Button";
        case UIElementType::TouchJoystick: return "TouchJoystick";
    }
    return "Panel";
}

inline const char* GetUIBindingName(UIBinding b) {
    switch (b) {
        case UIBinding::None:             return "None";
        case UIBinding::PlayerHealthBar:  return "PlayerHealthBar";
        case UIBinding::PlayerHealthText: return "PlayerHealthText";
        case UIBinding::AmmoBar:          return "AmmoBar";
        case UIBinding::AmmoText:         return "AmmoText";
        case UIBinding::WeaponNameText:   return "WeaponNameText";
        case UIBinding::ScoreText:        return "ScoreText";
        case UIBinding::TouchFire:        return "TouchFire";
        case UIBinding::TouchAds:         return "TouchAds";
        case UIBinding::TouchReload:      return "TouchReload";
        case UIBinding::TouchJump:        return "TouchJump";
        case UIBinding::TouchSwitch:      return "TouchSwitch";
        case UIBinding::TouchAutoFire:    return "TouchAutoFire";
        case UIBinding::TouchJoystick:    return "TouchJoystick";
        case UIBinding::MenuPlay:            return "MenuPlay";
        case UIBinding::MenuQuit:            return "MenuQuit";
        case UIBinding::TouchInteract:       return "TouchInteract";
        case UIBinding::HudShieldBar:        return "HudShieldBar";
        case UIBinding::HudGrenadeBadge:     return "HudGrenadeBadge";
        case UIBinding::HudMissionObjective: return "HudMissionObjective";
        case UIBinding::HudRadar:            return "HudRadar";
        case UIBinding::HudCompass:          return "HudCompass";
        case UIBinding::HudInteractPrompt:   return "HudInteractPrompt";
        case UIBinding::HudGameModeBanner:   return "HudGameModeBanner";
        case UIBinding::HudAlertBanner:      return "HudAlertBanner";
        case UIBinding::HudRadioComms:       return "HudRadioComms";
        case UIBinding::HudKillFeed:         return "HudKillFeed";
        case UIBinding::TouchCrouch:         return "TouchCrouch";
        case UIBinding::MenuMultiplayer:     return "MenuMultiplayer";
    }
    return "None";
}

enum class UIFillMode : uint8_t {
    None = 0,
    HorizontalLeftToRight = 1,
    HorizontalRightToLeft = 2,
    VerticalBottomToTop   = 3,
    VerticalTopToBottom   = 4
};

inline const char* GetUIFillModeName(UIFillMode m) {
    switch (m) {
        case UIFillMode::None:                  return "None";
        case UIFillMode::HorizontalLeftToRight: return "Horizontal (Left -> Right)";
        case UIFillMode::HorizontalRightToLeft: return "Horizontal (Right -> Left)";
        case UIFillMode::VerticalBottomToTop:   return "Vertical (Bottom -> Top)";
        case UIFillMode::VerticalTopToBottom:   return "Vertical (Top -> Bottom)";
    }
    return "None";
}

struct SafeAreaInsets {
    float left = 0.0f;   // normalized [0..0.2]
    float right = 0.0f;
    float top = 0.0f;
    float bottom = 0.0f;
};

struct UIRect {
    float x = 0.0f; // top-left X in pixels
    float y = 0.0f; // top-left Y in pixels
    float w = 0.0f;
    float h = 0.0f;
};

struct UIElement {
    uint32_t id = 0;
    std::string name = "Widget";
    UIElementType type = UIElementType::Panel;
    UIBinding binding = UIBinding::None;

    bool visible = true;
    bool mobileOnly = false;

    // Normalized anchor inside Safe Area [0..1] (0,0 = top-left, 1,1 = bottom-right)
    glm::vec2 anchorMin{0.0f, 0.0f};
    glm::vec2 anchorMax{0.0f, 0.0f};
    glm::vec2 pivot{0.5f, 0.5f};

    // Offset and size in reference 720p virtual pixels (scaled uniformly by screenH / 720)
    glm::vec2 anchoredPos{0.0f, 0.0f};
    glm::vec2 size{160.0f, 40.0f};

    glm::vec4 bgColor{0.08f, 0.10f, 0.14f, 0.72f};
    glm::vec4 fgColor{0.30f, 0.85f, 0.55f, 0.95f};
    std::string text;
    float fontScale = 2.0f;

    // Optional UI image / sprite atlas selection
    std::string imagePath;
    std::string spriteAtlasPath;
    std::string spriteName;
    glm::vec2 uvMin{0.0f, 0.0f};
    glm::vec2 uvMax{1.0f, 1.0f};
    glm::vec2 nativeSize{0.0f, 0.0f}; // Native pixel dimensions of sprite/image in texture page

    // Optional 9-slice (9-patch) borders in source sprite pixels: (left, right, top, bottom)
    bool useNineSlice = false;
    glm::vec4 sliceBorders{12.0f, 12.0f, 12.0f, 12.0f};

    // Optional fill bar mode (e.g. textured health/ammo bar)
    UIFillMode fillMode = UIFillMode::None;
    float fillAmount = 1.0f; // [0..1] preview or manual fill fraction (overridden by Health/Ammo bindings)

    void ApplyAnchorPreset(UIAnchorPreset preset);
};

struct UISubQuad {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    glm::vec2 uvMin{0.0f, 0.0f};
    glm::vec2 uvMax{1.0f, 1.0f};
};

struct UILayout {
    std::string name = "Default FPS HUD";
    SafeAreaInsets safeArea{};
    std::vector<UIElement> elements;

    [[nodiscard]] uint32_t AllocateElementId() const;
};

// Computes final pixel rect for a UIElement at any resolution/aspect ratio respecting safe area
UIRect ComputeElementRect(const UIElement& elem, float screenW, float screenH, const SafeAreaInsets& safeArea);

// Zero-alloc 9-slice quad builder (writes up to 9 sub-quads into outQuads[9], returns count)
int ComputeNineSliceQuads(const UIRect& dst,
                          float uiScale,
                          const glm::vec2& uvMin,
                          const glm::vec2& uvMax,
                          const glm::vec2& srcPixelSize,
                          const glm::vec4& sliceBorders,
                          UISubQuad outQuads[9]);

// Computes a fill-cropped rect & proportional UV sub-rect for textured fill bars
UISubQuad ComputeFilledQuad(const UIRect& dst,
                            const glm::vec2& uvMin,
                            const glm::vec2& uvMax,
                            UIFillMode mode,
                            float fillFraction);

// Clips a sub-quad (rect + UVs) against a clip rect (allows combining 9-slice + fill bar cleanly)
bool ClipSubQuadToRect(UISubQuad& quad, const UIRect& clipRect);

UILayout CreateDefaultHudLayout();
UILayout CreateDefaultMainMenuLayout();
const UIElement* FindElementByBinding(const UILayout& layout, UIBinding binding);
int EnsureDefaultHudWidgets(UILayout& layout);
UIBinding HitTestLayout(const UILayout& layout, float clickX, float clickY, float screenW, float screenH);

bool SaveUILayoutJson(const std::string& path, const UILayout& layout);
bool LoadUILayoutJson(const std::string& path, UILayout& outLayout);

} // namespace fps::ui
