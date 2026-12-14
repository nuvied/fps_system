#pragma once

#include "Platform/InputState.h"
#include "Renderer/Shader.h"
#include "Renderer/Texture.h"
#include "UI/UILayout.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace fps::ui {

struct UIContext {
    float playerHealth = 100.0f;
    float playerMaxHealth = 100.0f;
    int ammoInMag = 30;
    int magSize = 30;
    int reserveAmmo = 120;
    int grenades = 3;
    bool reloading = false;
    float reloadProgress = 0.0f;
    const char* weaponName = "M4 CARBINE";
    int kills = 0;
    int killTarget = 6;

    bool showMobileWidgets = false;
    const platform::TouchHudState* touchHud = nullptr;
};

struct ProfilerOverlayStats {
    float fps = 0.0f;
    float frameMs = 0.0f;
    uint32_t submittedWorld = 0;
    uint32_t culledWorld = 0;
    uint32_t shadowDrawCalls = 0;
    uint32_t worldDrawCalls = 0;
    uint32_t viewmodelDrawCalls = 0;
    size_t vfxActive = 0;
    size_t vfxCapacity = 0;
    size_t projActive = 0;
    size_t projCapacity = 0;
    size_t grenadesActive = 0;
    size_t grenadesCapacity = 0;
    size_t audioVoicesActive = 0;
    size_t audioVoicesMax = 24;
    bool shadowsEnabled = true;
};

class UIRenderer {
public:
    bool Initialize();
    void Shutdown();

    void Render(const UILayout& layout, int viewportW, int viewportH, const UIContext& ctx) const;
    void RenderOverlayScreen(int viewportW, int viewportH, const char* title, const char* subtitle, const char* prompt) const;
    void RenderProfilerOverlay(int viewportW, int viewportH, const ProfilerOverlayStats& stats) const;
    void RenderScreenFade(int viewportW, int viewportH, const glm::vec4& fadeColor) const;

    void SetAssetsRoot(const std::string& assetsRoot);
    const renderer::Texture* GetOrLoadTexture(const std::string& path) const;

private:
    void BuildBitmapFontAtlas();
    void DrawPixelRect(float x, float y, float w, float h, float screenW, float screenH, const glm::vec4& color) const;
    void DrawTexturedRect(float x, float y, float w, float h, float screenW, float screenH,
                          const renderer::Texture& tex, const glm::vec2& uvMin, const glm::vec2& uvMax,
                          const glm::vec4& tint) const;
    void DrawElementSprite(const UIElement& elem, const UIRect& r, float uiScale, float screenW, float screenH,
                           const renderer::Texture& tex, const glm::vec4& tint,
                           UIFillMode activeFillMode, float fillFrac) const;
    void DrawBitmapText(const char* text, float x, float y, float scalePx, float screenW, float screenH, const glm::vec4& color) const;

    renderer::Shader m_shader;
    int32_t m_uRect = -1;
    int32_t m_uUvRect = -1;
    int32_t m_uColor = -1;
    int32_t m_uUseTex = -1;
    int32_t m_uTex = -1;

    uint32_t m_vao = 0;
    uint32_t m_vbo = 0;
    renderer::Texture m_fontAtlas;
    std::string m_assetsRoot;
    mutable std::unordered_map<std::string, std::unique_ptr<renderer::Texture>> m_uiTextureCache;
};

} // namespace fps::ui
