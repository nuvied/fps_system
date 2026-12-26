#include "UI/UILayout.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fps::ui {

void UIElement::ApplyAnchorPreset(UIAnchorPreset preset) {
    switch (preset) {
        case UIAnchorPreset::TopLeft:      anchorMin = anchorMax = {0.0f, 0.0f}; pivot = {0.0f, 0.0f}; break;
        case UIAnchorPreset::TopCenter:    anchorMin = anchorMax = {0.5f, 0.0f}; pivot = {0.5f, 0.0f}; break;
        case UIAnchorPreset::TopRight:     anchorMin = anchorMax = {1.0f, 0.0f}; pivot = {1.0f, 0.0f}; break;
        case UIAnchorPreset::MiddleLeft:   anchorMin = anchorMax = {0.0f, 0.5f}; pivot = {0.0f, 0.5f}; break;
        case UIAnchorPreset::Center:       anchorMin = anchorMax = {0.5f, 0.5f}; pivot = {0.5f, 0.5f}; break;
        case UIAnchorPreset::MiddleRight:  anchorMin = anchorMax = {1.0f, 0.5f}; pivot = {1.0f, 0.5f}; break;
        case UIAnchorPreset::BottomLeft:   anchorMin = anchorMax = {0.0f, 1.0f}; pivot = {0.0f, 1.0f}; break;
        case UIAnchorPreset::BottomCenter: anchorMin = anchorMax = {0.5f, 1.0f}; pivot = {0.5f, 1.0f}; break;
        case UIAnchorPreset::BottomRight:  anchorMin = anchorMax = {1.0f, 1.0f}; pivot = {1.0f, 1.0f}; break;
        case UIAnchorPreset::StretchAll:   anchorMin = {0.0f, 0.0f}; anchorMax = {1.0f, 1.0f}; pivot = {0.5f, 0.5f}; break;
    }
}

uint32_t UILayout::AllocateElementId() const {
    uint32_t maxId = 0;
    for (const auto& e : elements) {
        maxId = std::max(maxId, e.id);
    }
    return maxId + 1;
}

UIRect ComputeElementRect(const UIElement& elem, float screenW, float screenH, const SafeAreaInsets& safeArea) {
    const float safeX = screenW * safeArea.left;
    const float safeY = screenH * safeArea.top;
    const float safeW = std::max(1.0f, screenW * (1.0f - safeArea.left - safeArea.right));
    const float safeH = std::max(1.0f, screenH * (1.0f - safeArea.top - safeArea.bottom));

    // Uniform scale relative to 720p reference height
    const float scale = safeH / 720.0f;

    const float aMinX = safeX + elem.anchorMin.x * safeW;
    const float aMinY = safeY + elem.anchorMin.y * safeH;
    const float aMaxX = safeX + elem.anchorMax.x * safeW;
    const float aMaxY = safeY + elem.anchorMax.y * safeH;

    UIRect out{};
    if (std::abs(aMaxX - aMinX) > 0.5f || std::abs(aMaxY - aMinY) > 0.5f) {
        out.x = aMinX + elem.anchoredPos.x * scale;
        out.y = aMinY + elem.anchoredPos.y * scale;
        out.w = std::max(4.0f, (aMaxX - aMinX) - elem.size.x * scale);
        out.h = std::max(4.0f, (aMaxY - aMinY) - elem.size.y * scale);
    } else {
        float touchBoost = 1.0f;
        float posBoost = 1.0f;
#if defined(__ANDROID__)
        if (elem.mobileOnly) {
            touchBoost = 1.60f;
            posBoost = 1.55f;
        }
#endif
        out.w = elem.size.x * scale * touchBoost;
        out.h = elem.size.y * scale * touchBoost;
        out.x = aMinX + elem.anchoredPos.x * scale * posBoost - elem.pivot.x * out.w;
        out.y = aMinY + elem.anchoredPos.y * scale * posBoost - elem.pivot.y * out.h;
#if defined(__ANDROID__)
        if (elem.mobileOnly) {
            const float padX = std::max(14.0f * scale, screenW * 0.025f);
            const float padY = 12.0f * scale;
            out.x = std::clamp(out.x, padX, std::max(padX, screenW - out.w - padX));
            out.y = std::clamp(out.y, padY, std::max(padY, screenH - out.h - padY));
        }
#endif
    }
    return out;
}

int ComputeNineSliceQuads(const UIRect& dst,
                          float uiScale,
                          const glm::vec2& uvMin,
                          const glm::vec2& uvMax,
                          const glm::vec2& srcPixelSize,
                          const glm::vec4& sliceBorders,
                          UISubQuad outQuads[9]) {
    if (dst.w <= 0.5f || dst.h <= 0.5f) return 0;

    const float srcW = std::max(1.0f, srcPixelSize.x);
    const float srcH = std::max(1.0f, srcPixelSize.y);

    float bL = std::max(0.0f, sliceBorders.x);
    float bR = std::max(0.0f, sliceBorders.y);
    float bT = std::max(0.0f, sliceBorders.z);
    float bB = std::max(0.0f, sliceBorders.w);

    // Clamp source pixel borders so they don't exceed the source sprite dimensions
    if (bL + bR > srcW) {
        const float k = srcW / (bL + bR);
        bL *= k;
        bR *= k;
    }
    if (bT + bB > srcH) {
        const float k = srcH / (bT + bB);
        bT *= k;
        bB *= k;
    }

    // Destination border pixel sizes (scaled by uiScale, clamped if widget is smaller than borders)
    float sL = bL * uiScale;
    float sR = bR * uiScale;
    float sT = bT * uiScale;
    float sB = bB * uiScale;
    if (sL + sR > dst.w) {
        const float k = dst.w / std::max(0.001f, sL + sR);
        sL *= k;
        sR *= k;
    }
    if (sT + sB > dst.h) {
        const float k = dst.h / std::max(0.001f, sT + sB);
        sT *= k;
        sB *= k;
    }

    const float uvW = uvMax.x - uvMin.x;
    const float uvH = uvMax.y - uvMin.y;
    const float uL = uvMin.x + (bL / srcW) * uvW;
    const float uR = uvMax.x - (bR / srcW) * uvW;
    const float vT = uvMin.y + (bT / srcH) * uvH;
    const float vB = uvMax.y - (bB / srcH) * uvH;

    const float xs[4] = {dst.x, dst.x + sL, dst.x + dst.w - sR, dst.x + dst.w};
    const float ys[4] = {dst.y, dst.y + sT, dst.y + dst.h - sB, dst.y + dst.h};
    const float us[4] = {uvMin.x, uL, uR, uvMax.x};
    const float vs[4] = {uvMin.y, vT, vB, uvMax.y};

    int count = 0;
    for (int row = 0; row < 3; ++row) {
        const float qh = ys[row + 1] - ys[row];
        if (qh <= 0.25f) continue;
        for (int col = 0; col < 3; ++col) {
            const float qw = xs[col + 1] - xs[col];
            if (qw <= 0.25f) continue;
            UISubQuad& q = outQuads[count++];
            q.x = xs[col];
            q.y = ys[row];
            q.w = qw;
            q.h = qh;
            q.uvMin = {us[col], vs[row]};
            q.uvMax = {us[col + 1], vs[row + 1]};
        }
    }
    return count;
}

UISubQuad ComputeFilledQuad(const UIRect& dst,
                            const glm::vec2& uvMin,
                            const glm::vec2& uvMax,
                            UIFillMode mode,
                            float fillFraction) {
    const float f = std::clamp(fillFraction, 0.0f, 1.0f);
    UISubQuad q{dst.x, dst.y, dst.w, dst.h, uvMin, uvMax};

    switch (mode) {
        case UIFillMode::HorizontalLeftToRight:
            q.w = dst.w * f;
            q.uvMax.x = uvMin.x + (uvMax.x - uvMin.x) * f;
            break;
        case UIFillMode::HorizontalRightToLeft:
            q.x = dst.x + dst.w * (1.0f - f);
            q.w = dst.w * f;
            q.uvMin.x = uvMax.x - (uvMax.x - uvMin.x) * f;
            break;
        case UIFillMode::VerticalBottomToTop:
            q.y = dst.y + dst.h * (1.0f - f);
            q.h = dst.h * f;
            q.uvMin.y = uvMax.y - (uvMax.y - uvMin.y) * f;
            break;
        case UIFillMode::VerticalTopToBottom:
            q.h = dst.h * f;
            q.uvMax.y = uvMin.y + (uvMax.y - uvMin.y) * f;
            break;
        case UIFillMode::None:
        default:
            break;
    }
    return q;
}

bool ClipSubQuadToRect(UISubQuad& quad, const UIRect& clipRect) {
    const float qx0 = quad.x;
    const float qy0 = quad.y;
    const float qx1 = quad.x + quad.w;
    const float qy1 = quad.y + quad.h;

    const float cx0 = clipRect.x;
    const float cy0 = clipRect.y;
    const float cx1 = clipRect.x + clipRect.w;
    const float cy1 = clipRect.y + clipRect.h;

    const float nx0 = std::max(qx0, cx0);
    const float ny0 = std::max(qy0, cy0);
    const float nx1 = std::min(qx1, cx1);
    const float ny1 = std::min(qy1, cy1);

    if (nx1 - nx0 <= 0.25f || ny1 - ny0 <= 0.25f || quad.w <= 0.001f || quad.h <= 0.001f) {
        return false;
    }

    const float tx0 = (nx0 - qx0) / quad.w;
    const float tx1 = (nx1 - qx0) / quad.w;
    const float ty0 = (ny0 - qy0) / quad.h;
    const float ty1 = (ny1 - qy0) / quad.h;

    const float u0 = quad.uvMin.x;
    const float u1 = quad.uvMax.x;
    const float v0 = quad.uvMin.y;
    const float v1 = quad.uvMax.y;

    quad.x = nx0;
    quad.y = ny0;
    quad.w = nx1 - nx0;
    quad.h = ny1 - ny0;
    quad.uvMin = {u0 + (u1 - u0) * tx0, v0 + (v1 - v0) * ty0};
    quad.uvMax = {u0 + (u1 - u0) * tx1, v0 + (v1 - v0) * ty1};
    return true;
}

UILayout CreateDefaultHudLayout() {
    UILayout layout;
    layout.name = "Default FPS HUD";
    layout.safeArea = {0.0f, 0.0f, 0.0f, 0.0f};

    uint32_t id = 1;
    auto add = [&](const char* name, UIElementType type, UIBinding binding, UIAnchorPreset preset,
                   glm::vec2 pos, glm::vec2 size, glm::vec4 bg, glm::vec4 fg, const char* text,
                   float fontScale, bool mobileOnly) {
        UIElement e;
        e.id = id++;
        e.name = name;
        e.type = type;
        e.binding = binding;
        e.ApplyAnchorPreset(preset);
        e.anchoredPos = pos;
        e.size = size;
        e.bgColor = bg;
        e.fgColor = fg;
        e.text = text;
        e.fontScale = fontScale;
        e.mobileOnly = mobileOnly;
        layout.elements.push_back(std::move(e));
    };

    // Bottom-Left: Health Panel + Bar + Text
    add("HealthBar", UIElementType::ProgressBar, UIBinding::PlayerHealthBar, UIAnchorPreset::BottomLeft,
        {24.0f, -24.0f}, {220.0f, 22.0f}, {0.06f, 0.08f, 0.12f, 0.78f}, {0.25f, 0.86f, 0.46f, 0.95f}, "", 2.0f, false);
    add("HealthText", UIElementType::Text, UIBinding::PlayerHealthText, UIAnchorPreset::BottomLeft,
        {24.0f, -52.0f}, {160.0f, 22.0f}, {0, 0, 0, 0}, {0.95f, 0.98f, 1.0f, 0.95f}, "HP 100", 2.0f, false);

    // Bottom-Right: Weapon Name + Ammo Text + Ammo Bar
    add("AmmoBar", UIElementType::ProgressBar, UIBinding::AmmoBar, UIAnchorPreset::BottomRight,
        {-24.0f, -24.0f}, {220.0f, 22.0f}, {0.06f, 0.08f, 0.12f, 0.78f}, {0.30f, 0.85f, 0.55f, 0.95f}, "", 2.0f, false);
    add("AmmoText", UIElementType::Text, UIBinding::AmmoText, UIAnchorPreset::BottomRight,
        {-24.0f, -52.0f}, {180.0f, 22.0f}, {0, 0, 0, 0}, {0.95f, 0.98f, 1.0f, 0.95f}, "30 / 30", 2.0f, false);
    add("WeaponName", UIElementType::Text, UIBinding::WeaponNameText, UIAnchorPreset::BottomRight,
        {-24.0f, -76.0f}, {220.0f, 20.0f}, {0, 0, 0, 0}, {0.72f, 0.82f, 0.96f, 0.92f}, "M4 CARBINE", 1.75f, false);

    // Top-Left: Score / Kills counter
    add("ScoreText", UIElementType::Text, UIBinding::ScoreText, UIAnchorPreset::TopLeft,
        {24.0f, 20.0f}, {180.0f, 24.0f}, {0.06f, 0.08f, 0.12f, 0.55f}, {0.98f, 0.88f, 0.35f, 0.95f}, "KILLS: 0", 2.0f, false);

    // Mobile-Only Touch HUD widgets (anchored cleanly to edges)
    add("TouchJoystick", UIElementType::TouchJoystick, UIBinding::TouchJoystick, UIAnchorPreset::BottomLeft,
        {42.0f, -96.0f}, {150.0f, 150.0f}, {0.85f, 0.90f, 1.0f, 0.18f}, {0.95f, 0.98f, 1.0f, 0.50f}, "", 1.5f, true);
    add("BtnFire", UIElementType::Button, UIBinding::TouchFire, UIAnchorPreset::BottomRight,
        {-36.0f, -110.0f}, {116.0f, 116.0f}, {0.95f, 0.32f, 0.25f, 0.36f}, {1, 1, 1, 0.92f}, "FIRE", 2.0f, true);
    add("BtnADS", UIElementType::Button, UIBinding::TouchAds, UIAnchorPreset::BottomRight,
        {-166.0f, -104.0f}, {88.0f, 88.0f}, {0.28f, 0.72f, 0.95f, 0.32f}, {1, 1, 1, 0.92f}, "ADS", 1.8f, true);
    add("BtnReload", UIElementType::Button, UIBinding::TouchReload, UIAnchorPreset::BottomRight,
        {-166.0f, -206.0f}, {84.0f, 64.0f}, {0.95f, 0.78f, 0.24f, 0.30f}, {1, 1, 1, 0.92f}, "RLD", 1.6f, true);
    add("BtnJump", UIElementType::Button, UIBinding::TouchJump, UIAnchorPreset::BottomRight,
        {-42.0f, -242.0f}, {84.0f, 68.0f}, {0.35f, 0.88f, 0.50f, 0.30f}, {1, 1, 1, 0.92f}, "JMP", 1.6f, true);
    add("BtnSwitch", UIElementType::Button, UIBinding::TouchSwitch, UIAnchorPreset::BottomCenter,
        {0.0f, -22.0f}, {120.0f, 52.0f}, {0.65f, 0.72f, 0.82f, 0.28f}, {1, 1, 1, 0.92f}, "SWAP", 1.6f, true);
    add("BtnAutoFire", UIElementType::Button, UIBinding::TouchAutoFire, UIAnchorPreset::TopRight,
        {-24.0f, 20.0f}, {108.0f, 44.0f}, {0.35f, 0.42f, 0.50f, 0.35f}, {1, 1, 1, 0.92f}, "AUTO", 1.6f, true);
    add("BtnInteract", UIElementType::Button, UIBinding::TouchInteract, UIAnchorPreset::BottomCenter,
        {0.0f, -180.0f}, {220.0f, 54.0f}, {0.10f, 0.44f, 0.62f, 0.86f}, {0.96f, 0.99f, 1.0f, 1.0f}, "INTERACT", 1.8f, true);
    add("BtnCrouch", UIElementType::Button, UIBinding::TouchCrouch, UIAnchorPreset::BottomRight,
        {-166.0f, -282.0f}, {84.0f, 64.0f}, {0.42f, 0.56f, 0.78f, 0.34f}, {1.0f, 1.0f, 1.0f, 0.94f}, "CRCH", 1.55f, true);

    // Editable Tactical HUD Widgets (previously hardcoded in UIRenderer)
    add("ShieldBar", UIElementType::ProgressBar, UIBinding::HudShieldBar, UIAnchorPreset::BottomLeft,
        {18.0f, -112.0f}, {248.0f, 38.0f}, {0.04f, 0.08f, 0.13f, 0.80f}, {0.26f, 0.84f, 1.0f, 0.96f}, "SHIELD", 1.25f, false);
    add("GrenadeBadge", UIElementType::Panel, UIBinding::HudGrenadeBadge, UIAnchorPreset::BottomRight,
        {-22.0f, -108.0f}, {128.0f, 26.0f}, {0.04f, 0.08f, 0.13f, 0.80f}, {0.96f, 0.76f, 0.26f, 0.95f}, "FRAG x3 [G]", 1.35f, false);
    add("CompassBar", UIElementType::Panel, UIBinding::HudCompass, UIAnchorPreset::TopCenter,
        {0.0f, 10.0f}, {360.0f, 22.0f}, {0.04f, 0.06f, 0.09f, 0.58f}, {0.92f, 0.96f, 1.0f, 0.92f}, "N  NE  E", 1.45f, false);
    add("CurrentObjective", UIElementType::Panel, UIBinding::HudMissionObjective, UIAnchorPreset::TopCenter,
        {0.0f, 38.0f}, {280.0f, 46.0f}, {0.04f, 0.08f, 0.13f, 0.76f}, {0.34f, 0.86f, 0.98f, 0.96f}, "CURRENT OBJECTIVE", 1.5f, false);
    add("TacticalRadar", UIElementType::Panel, UIBinding::HudRadar, UIAnchorPreset::TopLeft,
        {18.0f, 54.0f}, {120.0f, 120.0f}, {0.03f, 0.07f, 0.11f, 0.82f}, {0.26f, 0.78f, 0.96f, 0.95f}, "RADAR", 1.2f, false);
    add("InteractPrompt", UIElementType::Panel, UIBinding::HudInteractPrompt, UIAnchorPreset::Center,
        {0.0f, 100.0f}, {260.0f, 42.0f}, {0.05f, 0.08f, 0.12f, 0.84f}, {0.28f, 0.84f, 1.0f, 0.95f}, "[E] INTERACT", 1.9f, false);
    add("GameModeBanner", UIElementType::Panel, UIBinding::HudGameModeBanner, UIAnchorPreset::TopCenter,
        {0.0f, 92.0f}, {260.0f, 26.0f}, {0.06f, 0.08f, 0.12f, 0.78f}, {0.26f, 0.74f, 0.98f, 0.92f}, "CAMPAIGN", 1.8f, false);
    add("AlertBanner", UIElementType::Panel, UIBinding::HudAlertBanner, UIAnchorPreset::TopCenter,
        {0.0f, 126.0f}, {320.0f, 34.0f}, {0.22f, 0.04f, 0.04f, 0.90f}, {1.0f, 0.28f, 0.22f, 1.0f}, "ALERT", 2.2f, false);
    add("RadioComms", UIElementType::Panel, UIBinding::HudRadioComms, UIAnchorPreset::BottomCenter,
        {0.0f, -120.0f}, {380.0f, 62.0f}, {0.04f, 0.08f, 0.11f, 0.84f}, {0.20f, 0.88f, 0.72f, 0.96f}, "[RADIO // OVERWATCH]", 1.8f, false);
    add("KillFeed", UIElementType::Panel, UIBinding::HudKillFeed, UIAnchorPreset::TopRight,
        {-16.0f, 72.0f}, {240.0f, 108.0f}, {0.06f, 0.07f, 0.10f, 0.74f}, {0.94f, 0.96f, 0.98f, 0.95f}, "KILL FEED", 1.8f, false);

    return layout;
}

const UIElement* FindElementByBinding(const UILayout& layout, UIBinding binding) {
    if (binding == UIBinding::None) return nullptr;
    for (const auto& e : layout.elements) {
        if (e.binding == binding) return &e;
    }
    return nullptr;
}

int EnsureDefaultHudWidgets(UILayout& layout) {
    const UILayout defaults = CreateDefaultHudLayout();
    int added = 0;
    for (const auto& defElem : defaults.elements) {
        if (defElem.binding == UIBinding::None) continue;
        if (!FindElementByBinding(layout, defElem.binding)) {
            UIElement copy = defElem;
            copy.id = layout.AllocateElementId();
            layout.elements.push_back(std::move(copy));
            ++added;
        }
    }
    return added;
}

UILayout CreateDefaultMainMenuLayout() {
    UILayout layout;
    layout.name = "Main Menu";
    uint32_t id = 1;

    auto add = [&](const char* name, UIElementType type, UIBinding binding, UIAnchorPreset preset,
                   glm::vec2 pos, glm::vec2 size, glm::vec4 bg, glm::vec4 fg, const char* text,
                   float fontScale) {
        UIElement e;
        e.id = id++;
        e.name = name;
        e.type = type;
        e.binding = binding;
        e.ApplyAnchorPreset(preset);
        e.anchoredPos = pos;
        e.size = size;
        e.bgColor = bg;
        e.fgColor = fg;
        e.text = text;
        e.fontScale = fontScale;
        e.mobileOnly = false;
        layout.elements.push_back(std::move(e));
    };

    // Full-screen backdrop
    add("Backdrop", UIElementType::Panel, UIBinding::None, UIAnchorPreset::StretchAll,
        {0.0f, 0.0f}, {0.0f, 0.0f}, {0.04f, 0.06f, 0.10f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, "", 2.0f);

    // Centered menu card
    add("MenuCard", UIElementType::Panel, UIBinding::None, UIAnchorPreset::Center,
        {0.0f, 0.0f}, {520.0f, 340.0f}, {0.08f, 0.11f, 0.17f, 0.94f}, {1.0f, 1.0f, 1.0f, 1.0f}, "", 2.0f);

    // Top accent bar
    add("AccentBar", UIElementType::Panel, UIBinding::None, UIAnchorPreset::Center,
        {0.0f, -168.0f}, {520.0f, 5.0f}, {0.26f, 0.84f, 0.56f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}, "", 2.0f);

    // Title & Subtitle
    add("TitleText", UIElementType::Text, UIBinding::None, UIAnchorPreset::Center,
        {0.0f, -106.0f}, {440.0f, 54.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.96f, 0.98f, 1.0f, 1.0f}, "FPS ENGINE", 3.6f);
    add("SubtitleText", UIElementType::Text, UIBinding::None, UIAnchorPreset::Center,
        {0.0f, -54.0f}, {420.0f, 28.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.68f, 0.78f, 0.90f, 0.95f}, "CITY BLOCKS SKIRMISH", 1.8f);

    // Play, Multiplayer & Quit buttons
    add("BtnPlay", UIElementType::Button, UIBinding::MenuPlay, UIAnchorPreset::Center,
        {0.0f, 12.0f}, {260.0f, 52.0f}, {0.20f, 0.74f, 0.46f, 0.95f}, {1.0f, 1.0f, 1.0f, 1.0f}, "PLAY CAMPAIGN", 2.1f);
    add("BtnMultiplayer", UIElementType::Button, UIBinding::MenuMultiplayer, UIAnchorPreset::Center,
        {0.0f, 74.0f}, {260.0f, 48.0f}, {0.14f, 0.46f, 0.72f, 0.95f}, {0.94f, 0.98f, 1.0f, 1.0f}, "MULTIPLAYER", 2.0f);
    add("BtnQuit", UIElementType::Button, UIBinding::MenuQuit, UIAnchorPreset::Center,
        {0.0f, 132.0f}, {260.0f, 44.0f}, {0.22f, 0.25f, 0.34f, 0.90f}, {0.90f, 0.93f, 0.98f, 1.0f}, "QUIT", 1.9f);

    return layout;
}

UIBinding HitTestLayout(const UILayout& layout, float clickX, float clickY, float screenW, float screenH) {
    if (screenW <= 0.0f || screenH <= 0.0f) return UIBinding::None;
    for (int i = static_cast<int>(layout.elements.size()) - 1; i >= 0; --i) {
        const UIElement& e = layout.elements[static_cast<size_t>(i)];
        if (!e.visible || e.binding == UIBinding::None) continue;
        const UIRect r = ComputeElementRect(e, screenW, screenH, layout.safeArea);
        if (clickX >= r.x && clickX <= r.x + r.w && clickY >= r.y && clickY <= r.y + r.h) {
            return e.binding;
        }
    }
    return UIBinding::None;
}

bool SaveUILayoutJson(const std::string& path, const UILayout& layout) {
    namespace fs = std::filesystem;
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path());
    }

    nlohmann::json root;
    root["name"] = layout.name;
    root["safe_area"] = {layout.safeArea.left, layout.safeArea.right, layout.safeArea.top, layout.safeArea.bottom};
    root["elements"] = nlohmann::json::array();

    for (const auto& e : layout.elements) {
        root["elements"].push_back({
            {"id", e.id},
            {"name", e.name},
            {"type", static_cast<int>(e.type)},
            {"binding", static_cast<int>(e.binding)},
            {"visible", e.visible},
            {"mobile_only", e.mobileOnly},
            {"anchor_min", {e.anchorMin.x, e.anchorMin.y}},
            {"anchor_max", {e.anchorMax.x, e.anchorMax.y}},
            {"pivot", {e.pivot.x, e.pivot.y}},
            {"anchored_pos", {e.anchoredPos.x, e.anchoredPos.y}},
            {"size", {e.size.x, e.size.y}},
            {"bg_color", {e.bgColor.r, e.bgColor.g, e.bgColor.b, e.bgColor.a}},
            {"fg_color", {e.fgColor.r, e.fgColor.g, e.fgColor.b, e.fgColor.a}},
            {"text", e.text},
            {"font_scale", e.fontScale},
            {"image_path", e.imagePath},
            {"sprite_atlas_path", e.spriteAtlasPath},
            {"sprite_name", e.spriteName},
            {"uv_min", {e.uvMin.x, e.uvMin.y}},
            {"uv_max", {e.uvMax.x, e.uvMax.y}},
            {"native_size", {e.nativeSize.x, e.nativeSize.y}},
            {"use_nine_slice", e.useNineSlice},
            {"slice_borders", {e.sliceBorders.x, e.sliceBorders.y, e.sliceBorders.z, e.sliceBorders.w}},
            {"fill_mode", static_cast<int>(e.fillMode)},
            {"fill_amount", e.fillAmount}
        });
    }

    std::ofstream os(path);
    if (!os.is_open()) {
        FPS_LOG_ERROR("Failed to save UI layout JSON: %s", path.c_str());
        return false;
    }
    os << root.dump(2);
    FPS_LOG_INFO("Saved UI layout (%zu widgets) to %s", layout.elements.size(), path.c_str());
    return true;
}

bool LoadUILayoutJson(const std::string& path, UILayout& outLayout) {
    std::ifstream is(path);
    if (!is.is_open()) {
        return false;
    }

    nlohmann::json root;
    try {
        is >> root;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("UI layout JSON parse error in %s: %s", path.c_str(), e.what());
        return false;
    }

    UILayout lvl;
    lvl.name = root.value("name", "HUD");
    if (root.contains("safe_area") && root["safe_area"].size() == 4) {
        lvl.safeArea.left = root["safe_area"][0];
        lvl.safeArea.right = root["safe_area"][1];
        lvl.safeArea.top = root["safe_area"][2];
        lvl.safeArea.bottom = root["safe_area"][3];
    }

    if (root.contains("elements") && root["elements"].is_array()) {
        for (const auto& je : root["elements"]) {
            UIElement e;
            e.id = je.value("id", 0u);
            e.name = je.value("name", "Widget");
            e.type = static_cast<UIElementType>(je.value("type", 0));
            e.binding = static_cast<UIBinding>(je.value("binding", 0));
            e.visible = je.value("visible", true);
            e.mobileOnly = je.value("mobile_only", false);
            if (je.contains("anchor_min") && je["anchor_min"].size() == 2) e.anchorMin = {je["anchor_min"][0], je["anchor_min"][1]};
            if (je.contains("anchor_max") && je["anchor_max"].size() == 2) e.anchorMax = {je["anchor_max"][0], je["anchor_max"][1]};
            if (je.contains("pivot") && je["pivot"].size() == 2) e.pivot = {je["pivot"][0], je["pivot"][1]};
            if (je.contains("anchored_pos") && je["anchored_pos"].size() == 2) e.anchoredPos = {je["anchored_pos"][0], je["anchored_pos"][1]};
            if (je.contains("size") && je["size"].size() == 2) e.size = {je["size"][0], je["size"][1]};
            if (je.contains("bg_color") && je["bg_color"].size() == 4) e.bgColor = {je["bg_color"][0], je["bg_color"][1], je["bg_color"][2], je["bg_color"][3]};
            if (je.contains("fg_color") && je["fg_color"].size() == 4) e.fgColor = {je["fg_color"][0], je["fg_color"][1], je["fg_color"][2], je["fg_color"][3]};
            e.text = je.value("text", "");
            e.fontScale = je.value("font_scale", 2.0f);
            e.imagePath = je.value("image_path", "");
            e.spriteAtlasPath = je.value("sprite_atlas_path", "");
            e.spriteName = je.value("sprite_name", "");
            if (je.contains("uv_min") && je["uv_min"].size() == 2) e.uvMin = {je["uv_min"][0], je["uv_min"][1]};
            if (je.contains("uv_max") && je["uv_max"].size() == 2) e.uvMax = {je["uv_max"][0], je["uv_max"][1]};
            if (je.contains("native_size") && je["native_size"].size() == 2) e.nativeSize = {je["native_size"][0], je["native_size"][1]};
            e.useNineSlice = je.value("use_nine_slice", false);
            if (je.contains("slice_borders") && je["slice_borders"].size() == 4) {
                e.sliceBorders = {je["slice_borders"][0], je["slice_borders"][1], je["slice_borders"][2], je["slice_borders"][3]};
            }
            e.fillMode = static_cast<UIFillMode>(je.value("fill_mode", 0));
            e.fillAmount = je.value("fill_amount", 1.0f);
            lvl.elements.push_back(std::move(e));
        }
    }

    outLayout = std::move(lvl);
    FPS_LOG_INFO("Loaded UI layout '%s' (%zu widgets) from %s", outLayout.name.c_str(), outLayout.elements.size(), path.c_str());
    return true;
}

} // namespace fps::ui
