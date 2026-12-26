#include "UI/UIRenderer.h"
#include "Assets/ModelLoader.h"
#include "Renderer/GLApi.h"

#include <SDL3/SDL_filesystem.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace fps::ui {

namespace {

constexpr const char* kUiVertShader = R"(
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;

uniform vec4 uRect;   // xy = center NDC, zw = half-size NDC
uniform vec4 uUvRect; // xy = uvMin, zw = uvSize

out vec2 vUV;

void main() {
    vec2 pos = uRect.xy + aPos * uRect.zw;
    vUV = uUvRect.xy + aUV * uUvRect.zw;
    gl_Position = vec4(pos, 0.0, 1.0);
}
)";

constexpr const char* kUiFragShader = R"(
in vec2 vUV;

uniform vec4 uColor;
uniform float uUseTex;
uniform sampler2D uTex;

out vec4 FragColor;

void main() {
    if (uUseTex > 1.5) {
        FragColor = texture(uTex, vUV) * uColor;
    } else if (uUseTex > 0.5) {
        float mask = texture(uTex, vUV).a;
        FragColor = vec4(uColor.rgb, uColor.a * mask);
    } else {
        FragColor = uColor;
    }
}
)";

// Compact 5x7 uppercase ASCII glyph bitmaps (rows of 5 bits, top to bottom)
const uint8_t* GetGlyph5x7(char c) {
    static const uint8_t kSpace[7] = {0,0,0,0,0,0,0};
    static const uint8_t kDigits[10][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // 0
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 1
        {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, // 2
        {0x0E,0x11,0x01,0x06,0x01,0x11,0x0E}, // 3
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // 4
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 5
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // 6
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 7
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // 8
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 9
    };
    static const uint8_t kLetters[26][7] = {
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, // A
        {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // B
        {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // C
        {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, // D
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // E
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // F
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // G
        {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // H
        {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // I
        {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // J
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // K
        {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // L
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // M
        {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, // N
        {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // O
        {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // P
        {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // Q
        {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // R
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, // S
        {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // T
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // U
        {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // V
        {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, // W
        {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // X
        {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, // Y
        {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // Z
    };
    static const uint8_t kSlash[7] = {0x01,0x02,0x02,0x04,0x08,0x08,0x10};
    static const uint8_t kColon[7] = {0x00,0x04,0x04,0x00,0x04,0x04,0x00};
    static const uint8_t kDash[7]  = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
    static const uint8_t kDot[7]   = {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C};
    static const uint8_t kPlus[7]  = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00};

    const char uc = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (uc >= '0' && uc <= '9') return kDigits[uc - '0'];
    if (uc >= 'A' && uc <= 'Z') return kLetters[uc - 'A'];
    if (uc == '/') return kSlash;
    if (uc == ':') return kColon;
    if (uc == '-') return kDash;
    if (uc == '.') return kDot;
    if (uc == '+') return kPlus;
    return kSpace;
}

constexpr int kAtlasCols = 16;
constexpr int kAtlasRows = 4;
constexpr int kCellW = 8;
constexpr int kCellH = 8;
constexpr int kFirstChar = 32;

} // namespace

void UIRenderer::BuildBitmapFontAtlas() {
    const int atlasW = kAtlasCols * kCellW;
    const int atlasH = kAtlasRows * kCellH;
    std::vector<uint8_t> pixels(static_cast<size_t>(atlasW) * static_cast<size_t>(atlasH) * 4u, 0);

    for (int code = 32; code < 96; ++code) {
        const int idx = code - kFirstChar;
        const int gx = (idx % kAtlasCols) * kCellW;
        const int gy = (idx / kAtlasCols) * kCellH;
        const uint8_t* rows = GetGlyph5x7(static_cast<char>(code));

        for (int r = 0; r < 7; ++r) {
            for (int c = 0; c < 5; ++c) {
                if ((rows[r] & (1 << (4 - c))) != 0) {
                    const int px = gx + c + 1;
                    const int py = gy + r;
                    const size_t pIdx = (static_cast<size_t>(py) * static_cast<size_t>(atlasW) + static_cast<size_t>(px)) * 4u;
                    pixels[pIdx + 0] = 255;
                    pixels[pIdx + 1] = 255;
                    pixels[pIdx + 2] = 255;
                    pixels[pIdx + 3] = 255;
                }
            }
        }
    }

    m_fontAtlas.CreateRGBA8(atlasW, atlasH, pixels.data(), false);
    glBindTexture(GL_TEXTURE_2D, m_fontAtlas.GetId());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
}

bool UIRenderer::Initialize() {
    if (!m_shader.Compile(kUiVertShader, kUiFragShader)) {
        return false;
    }

    m_uRect = m_shader.GetUniformLocation("uRect");
    m_uUvRect = m_shader.GetUniformLocation("uUvRect");
    m_uColor = m_shader.GetUniformLocation("uColor");
    m_uUseTex = m_shader.GetUniformLocation("uUseTex");
    m_uTex = m_shader.GetUniformLocation("uTex");

    // Unit quad [-1..1] with top-left UV (0,0) -> bottom-right (1,1)
    const float verts[] = {
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f, -1.0f, 1.0f, 1.0f,
         1.0f,  1.0f, 1.0f, 0.0f,
        -1.0f, -1.0f, 0.0f, 1.0f,
         1.0f,  1.0f, 1.0f, 0.0f,
        -1.0f,  1.0f, 0.0f, 0.0f
    };

    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));
    glBindVertexArray(0);

    BuildBitmapFontAtlas();
    return true;
}

void UIRenderer::Shutdown() {
    m_uiTextureCache.clear();
    m_fontAtlas.Destroy();
    if (m_vbo != 0) {
        glDeleteBuffers(1, &m_vbo);
        m_vbo = 0;
    }
    if (m_vao != 0) {
        glDeleteVertexArrays(1, &m_vao);
        m_vao = 0;
    }
    m_shader.Destroy();
}

void UIRenderer::SetAssetsRoot(const std::string& assetsRoot) {
    if (m_assetsRoot != assetsRoot) {
        m_assetsRoot = assetsRoot;
        m_uiTextureCache.clear();
    }
}

const renderer::Texture* UIRenderer::GetOrLoadTexture(const std::string& path) const {
    if (path.empty()) return nullptr;
    auto it = m_uiTextureCache.find(path);
    if (it != m_uiTextureCache.end()) {
        return it->second.get();
    }

    namespace fs = std::filesystem;
    std::error_code ec;
    std::string resolved;
    auto tryPath = [&](const fs::path& candidate) -> bool {
        if (!candidate.empty() && fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
            resolved = candidate.generic_string();
            return true;
        }
        return false;
    };

    const fs::path raw(path);
    if (!tryPath(raw)) {
        if (!m_assetsRoot.empty()) {
            const fs::path assetsDir(m_assetsRoot);
            const fs::path projRoot = assetsDir.parent_path();
            if (!tryPath(projRoot / raw) && !tryPath(assetsDir / raw)) {
                // Also handle paths starting with "Assets/" when m_assetsRoot is the Assets dir itself
                if (path.rfind("Assets/", 0) == 0 || path.rfind("Assets\\", 0) == 0) {
                    tryPath(assetsDir / path.substr(7));
                }
            }
        }
        if (resolved.empty()) {
            if (const char* base = SDL_GetBasePath()) {
                const fs::path b(base);
                if (!tryPath(b / raw)) {
                    tryPath(b / ".." / ".." / ".." / raw);
                }
            }
        }
    }

    if (resolved.empty()) {
        return nullptr;
    }

    auto tex = std::make_unique<renderer::Texture>();
    if (!assets::LoadTextureFromFile(resolved, *tex)) {
        return nullptr;
    }
    const renderer::Texture* ptr = tex.get();
    m_uiTextureCache[path] = std::move(tex);
    return ptr;
}

void UIRenderer::DrawPixelRect(float x, float y, float w, float h, float screenW, float screenH, const glm::vec4& color) const {
    if (color.a <= 0.005f || w <= 0.5f || h <= 0.5f) return;

    const float cxNdc = ((x + w * 0.5f) / screenW) * 2.0f - 1.0f;
    const float cyNdc = 1.0f - ((y + h * 0.5f) / screenH) * 2.0f;
    const float hwNdc = w / screenW;
    const float hhNdc = h / screenH;

    m_shader.SetFloat(m_uUseTex, 0.0f);
    m_shader.SetVec4(m_uRect, {cxNdc, cyNdc, hwNdc, hhNdc});
    m_shader.SetVec4(m_uUvRect, {0.0f, 0.0f, 1.0f, 1.0f});
    m_shader.SetVec4(m_uColor, color);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

void UIRenderer::DrawTexturedRect(float x, float y, float w, float h, float screenW, float screenH,
                                  const renderer::Texture& tex, const glm::vec2& uvMin, const glm::vec2& uvMax,
                                  const glm::vec4& tint) const {
    if (tint.a <= 0.005f || w <= 0.5f || h <= 0.5f) return;

    const float cxNdc = ((x + w * 0.5f) / screenW) * 2.0f - 1.0f;
    const float cyNdc = 1.0f - ((y + h * 0.5f) / screenH) * 2.0f;
    const float hwNdc = w / screenW;
    const float hhNdc = h / screenH;

    tex.Bind(0);
    m_shader.SetInt(m_uTex, 0);
    m_shader.SetFloat(m_uUseTex, 2.0f);
    m_shader.SetVec4(m_uRect, {cxNdc, cyNdc, hwNdc, hhNdc});
    m_shader.SetVec4(m_uUvRect, {uvMin.x, uvMin.y, uvMax.x - uvMin.x, uvMax.y - uvMin.y});
    m_shader.SetVec4(m_uColor, tint);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

void UIRenderer::DrawElementSprite(const UIElement& elem, const UIRect& r, float uiScale, float screenW, float screenH,
                                   const renderer::Texture& tex, const glm::vec4& tint,
                                   UIFillMode activeFillMode, float fillFrac) const {
    if (tint.a <= 0.005f || r.w <= 0.5f || r.h <= 0.5f) return;

    const float frac = std::clamp(fillFrac, 0.0f, 1.0f);
    if (activeFillMode != UIFillMode::None && frac <= 0.001f) {
        return;
    }

    glm::vec2 srcPx = elem.nativeSize;
    if (srcPx.x <= 0.5f || srcPx.y <= 0.5f) {
        srcPx.x = std::max(1.0f, static_cast<float>(tex.GetWidth()) * std::abs(elem.uvMax.x - elem.uvMin.x));
        srcPx.y = std::max(1.0f, static_cast<float>(tex.GetHeight()) * std::abs(elem.uvMax.y - elem.uvMin.y));
    }

    if (elem.useNineSlice) {
        UISubQuad quads[9];
        const int count = ComputeNineSliceQuads(r, uiScale, elem.uvMin, elem.uvMax, srcPx, elem.sliceBorders, quads);
        UIRect clipRect = r;
        if (activeFillMode != UIFillMode::None) {
            const UISubQuad fq = ComputeFilledQuad(r, elem.uvMin, elem.uvMax, activeFillMode, frac);
            clipRect = {fq.x, fq.y, fq.w, fq.h};
        }
        for (int i = 0; i < count; ++i) {
            UISubQuad q = quads[i];
            if (activeFillMode != UIFillMode::None && !ClipSubQuadToRect(q, clipRect)) {
                continue;
            }
            DrawTexturedRect(q.x, q.y, q.w, q.h, screenW, screenH, tex, q.uvMin, q.uvMax, tint);
        }
    } else if (activeFillMode != UIFillMode::None) {
        const UISubQuad fq = ComputeFilledQuad(r, elem.uvMin, elem.uvMax, activeFillMode, frac);
        DrawTexturedRect(fq.x, fq.y, fq.w, fq.h, screenW, screenH, tex, fq.uvMin, fq.uvMax, tint);
    } else {
        DrawTexturedRect(r.x, r.y, r.w, r.h, screenW, screenH, tex, elem.uvMin, elem.uvMax, tint);
    }
}

void UIRenderer::DrawBitmapText(const char* text, float x, float y, float scalePx, float screenW, float screenH, const glm::vec4& color) const {
    if (!text || text[0] == '\0' || color.a <= 0.005f) return;

    m_fontAtlas.Bind(0);
    m_shader.SetInt(m_uTex, 0);
    m_shader.SetFloat(m_uUseTex, 1.0f);
    m_shader.SetVec4(m_uColor, color);

    const float glyphW = 6.5f * scalePx;
    const float glyphH = 8.0f * scalePx;
    const float cellU = 1.0f / static_cast<float>(kAtlasCols);
    const float cellV = 1.0f / static_cast<float>(kAtlasRows);

    float penX = x;
    for (const char* p = text; *p != '\0'; ++p) {
        const char uc = static_cast<char>(std::toupper(static_cast<unsigned char>(*p)));
        if (uc >= 32 && uc < 96) {
            const int idx = static_cast<int>(uc) - kFirstChar;
            const int col = idx % kAtlasCols;
            const int row = idx / kAtlasCols;

            const float cxNdc = ((penX + glyphW * 0.5f) / screenW) * 2.0f - 1.0f;
            const float cyNdc = 1.0f - ((y + glyphH * 0.5f) / screenH) * 2.0f;
            m_shader.SetVec4(m_uRect, {cxNdc, cyNdc, glyphW / screenW, glyphH / screenH});
            m_shader.SetVec4(m_uUvRect, {col * cellU, row * cellV, cellU, cellV});
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
        penX += glyphW;
    }
}

void UIRenderer::Render(const UILayout& layout, int viewportW, int viewportH, const UIContext& ctx) const {
    if (viewportW <= 0 || viewportH <= 0 || layout.elements.empty()) {
        return;
    }

    if (ctx.showCombatHud) {
        m_activeHudLayout = &layout;
    }

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float uiScale = sh / 720.0f;

    glViewport(0, 0, viewportW, viewportH);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    char dynBuf[64];

    for (const UIElement& elem : layout.elements) {
        if (!elem.visible) continue;
        if (elem.mobileOnly && !ctx.showMobileWidgets) continue;

        // Specialized tactical HUD widgets are rendered by their dedicated HUD methods (using this element's rect/visibility)
        switch (elem.binding) {
            case UIBinding::TouchInteract:
            case UIBinding::HudShieldBar:
            case UIBinding::HudGrenadeBadge:
            case UIBinding::HudMissionObjective:
            case UIBinding::HudRadar:
            case UIBinding::HudCompass:
            case UIBinding::HudInteractPrompt:
            case UIBinding::HudGameModeBanner:
            case UIBinding::HudAlertBanner:
            case UIBinding::HudRadioComms:
            case UIBinding::HudKillFeed:
                continue;
            default:
                break;
        }

        const UIRect r = ComputeElementRect(elem, sw, sh, layout.safeArea);
        const renderer::Texture* imgTex = elem.imagePath.empty() ? nullptr : GetOrLoadTexture(elem.imagePath);

        auto resolveFillFrac = [&](glm::vec4& outTint) -> float {
            float frac = std::clamp(elem.fillAmount, 0.0f, 1.0f);
            if (elem.binding == UIBinding::PlayerHealthBar) {
                frac = (ctx.playerMaxHealth > 0.0f) ? std::clamp(ctx.playerHealth / ctx.playerMaxHealth, 0.0f, 1.0f) : 0.0f;
                if (frac <= 0.30f && !imgTex) outTint = {0.95f, 0.22f, 0.20f, 0.95f};
            } else if (elem.binding == UIBinding::AmmoBar) {
                if (ctx.reloading) {
                    frac = std::clamp(ctx.reloadProgress, 0.0f, 1.0f);
                    if (!imgTex) outTint = {0.95f, 0.72f, 0.18f, 0.95f};
                } else {
                    frac = (ctx.magSize > 0) ? std::clamp(static_cast<float>(ctx.ammoInMag) / static_cast<float>(ctx.magSize), 0.0f, 1.0f) : 0.0f;
                    if (frac <= 0.25f && !imgTex) outTint = {0.95f, 0.25f, 0.22f, 0.95f};
                }
            }
            return frac;
        };

        if (elem.type == UIElementType::Panel || elem.type == UIElementType::Image) {
            if (imgTex) {
                glm::vec4 tint = (elem.type == UIElementType::Image) ? elem.fgColor : elem.bgColor;
                const float frac = (elem.fillMode != UIFillMode::None) ? resolveFillFrac(tint) : 1.0f;
                DrawElementSprite(elem, r, uiScale, sw, sh, *imgTex, tint, elem.fillMode, frac);
            } else {
                DrawPixelRect(r.x, r.y, r.w, r.h, sw, sh, elem.bgColor);
            }
        } else if (elem.type == UIElementType::ProgressBar) {
            glm::vec4 fillCol = elem.fgColor;
            const float frac = resolveFillFrac(fillCol);
            const UIFillMode mode = (elem.fillMode != UIFillMode::None) ? elem.fillMode : UIFillMode::HorizontalLeftToRight;

            if (imgTex) {
                if (elem.bgColor.a > 0.01f) {
                    DrawPixelRect(r.x, r.y, r.w, r.h, sw, sh, elem.bgColor);
                }
                DrawElementSprite(elem, r, uiScale, sw, sh, *imgTex, fillCol, mode, frac);
            } else {
                DrawPixelRect(r.x, r.y, r.w, r.h, sw, sh, elem.bgColor);
                const float pad = 2.0f * uiScale;
                const UIRect inner{r.x + pad, r.y + pad, std::max(0.0f, r.w - pad * 2.0f), std::max(1.0f, r.h - pad * 2.0f)};
                const UISubQuad fq = ComputeFilledQuad(inner, {0.0f, 0.0f}, {1.0f, 1.0f}, mode, frac);
                DrawPixelRect(fq.x, fq.y, fq.w, fq.h, sw, sh, fillCol);
            }
        } else if (elem.type == UIElementType::Text) {
            if (elem.bgColor.a > 0.01f) {
                DrawPixelRect(r.x, r.y, r.w, r.h, sw, sh, elem.bgColor);
            }
            const char* str = elem.text.c_str();
            if (elem.binding == UIBinding::PlayerHealthText) {
                std::snprintf(dynBuf, sizeof(dynBuf), "HP %d", static_cast<int>(ctx.playerHealth + 0.5f));
                str = dynBuf;
            } else if (elem.binding == UIBinding::AmmoText) {
                if (ctx.reloading) {
                    std::snprintf(dynBuf, sizeof(dynBuf), "RELOADING");
                } else {
                    std::snprintf(dynBuf, sizeof(dynBuf), "%d / %d  G:%d", ctx.ammoInMag, ctx.reserveAmmo, ctx.grenades);
                }
                str = dynBuf;
            } else if (elem.binding == UIBinding::WeaponNameText && ctx.weaponName) {
                str = ctx.weaponName;
            } else if (elem.binding == UIBinding::ScoreText) {
                std::snprintf(dynBuf, sizeof(dynBuf), "KILLS: %d / %d", ctx.kills, ctx.killTarget);
                str = dynBuf;
            }
            DrawBitmapText(str, r.x + 4.0f * uiScale, r.y + 4.0f * uiScale, elem.fontScale * uiScale, sw, sh, elem.fgColor);
        } else if (elem.type == UIElementType::Button) {
            glm::vec4 bg = elem.bgColor;
            if (ctx.touchHud) {
                if (elem.binding == UIBinding::TouchFire && ctx.touchHud->fireDown) bg.a = std::min(0.8f, bg.a + 0.30f);
                if (elem.binding == UIBinding::TouchAds && ctx.touchHud->adsDown) bg = {0.22f, 0.82f, 1.0f, 0.72f};
                if (elem.binding == UIBinding::TouchCrouch && ctx.touchHud->crouchDown) bg = {0.32f, 0.86f, 0.64f, 0.72f};
                if (elem.binding == UIBinding::TouchAutoFire && ctx.touchHud->autoFireEnabled) bg = {0.25f, 0.88f, 0.45f, 0.55f};
            }
            if (imgTex) {
                DrawElementSprite(elem, r, uiScale, sw, sh, *imgTex, bg, elem.fillMode, elem.fillAmount);
            } else if (!elem.mobileOnly) {
                const bool isGold = (elem.binding == UIBinding::MenuPlay && bg.r > bg.b);
                const glm::vec4 bCol = isGold ? glm::vec4{0.96f, 0.76f, 0.26f, 0.94f} : glm::vec4{0.26f, 0.74f, 0.94f, 0.65f};
                const glm::vec4 cCol = isGold ? glm::vec4{1.0f, 0.88f, 0.44f, 1.0f} : glm::vec4{0.44f, 0.92f, 1.0f, 0.95f};
                DrawTacticalFrame(r.x, r.y, r.w, r.h, uiScale, sw, sh, bg, bCol, cCol, 8.0f);
            } else {
                DrawPixelRect(r.x, r.y, r.w, r.h, sw, sh, bg);
            }
            if (!elem.text.empty()) {
                float btnFontScale = elem.fontScale * uiScale;
#if defined(__ANDROID__)
                if (elem.mobileOnly) {
                    btnFontScale *= 1.45f;
                }
#endif
                const float textW = static_cast<float>(elem.text.size()) * 6.5f * btnFontScale;
                const float textH = 8.0f * btnFontScale;
                DrawBitmapText(elem.text.c_str(),
                         r.x + (r.w - textW) * 0.5f,
                         r.y + (r.h - textH) * 0.5f,
                         btnFontScale,
                         sw, sh, elem.fgColor);
            }
        } else if (elem.type == UIElementType::TouchJoystick) {
            if (ctx.touchHud && ctx.touchHud->joystickActive) {
                const float bx = ctx.touchHud->joystickOrigin.x * sw - r.w * 0.5f;
                const float by = ctx.touchHud->joystickOrigin.y * sh - r.h * 0.5f;
                DrawPixelRect(bx, by, r.w, r.h, sw, sh, elem.bgColor);
                const float kx = ctx.touchHud->joystickCurrent.x * sw - r.w * 0.22f;
                const float ky = ctx.touchHud->joystickCurrent.y * sh - r.h * 0.22f;
                DrawPixelRect(kx, ky, r.w * 0.44f, r.h * 0.44f, sw, sh, elem.fgColor);
            } else {
                DrawPixelRect(r.x, r.y, r.w, r.h, sw, sh, elem.bgColor);
                DrawPixelRect(r.x + r.w * 0.28f, r.y + r.h * 0.28f, r.w * 0.44f, r.h * 0.44f, sw, sh, elem.fgColor);
            }
        }
    }

    if (ctx.showMobileWidgets) {
        const float sc = std::clamp(sh / 720.0f, 0.75f, 1.5f);
        const float f3X = sw * 0.008f;
        const float f3Y = sh * 0.014f;
        const float f3W = sw * 0.052f;
        const float f3H = sh * 0.062f;
        DrawPixelRect(f3X, f3Y, f3W, f3H, sw, sh, {0.06f, 0.09f, 0.14f, 0.68f});
        DrawBitmapText("F3", f3X + f3W * 0.28f, f3Y + f3H * 0.30f, 1.5f * sc, sw, sh, {0.22f, 0.88f, 0.96f, 0.95f});

        const float shdX = sw * 0.068f;
        const float shdW = sw * 0.092f;
        const glm::vec4 shdBg = ctx.realtimeShadowsEnabled
            ? glm::vec4{0.18f, 0.42f, 0.24f, 0.72f}
            : glm::vec4{0.08f, 0.10f, 0.14f, 0.68f};
        const glm::vec4 shdFg = ctx.realtimeShadowsEnabled
            ? glm::vec4{0.42f, 0.98f, 0.58f, 0.98f}
            : glm::vec4{0.82f, 0.85f, 0.90f, 0.92f};
        DrawPixelRect(shdX, f3Y, shdW, f3H, sw, sh, shdBg);
        DrawBitmapText(ctx.realtimeShadowsEnabled ? "SHD:ON" : "SHD:OFF",
                       shdX + shdW * 0.12f, f3Y + f3H * 0.30f, 1.35f * sc, sw, sh, shdFg);

        const float resX = sw * 0.168f;
        const float resW = sw * 0.095f;
        char resBuf[24];
        std::snprintf(resBuf, sizeof(resBuf), "RES:%d%%", static_cast<int>(ctx.renderScale * 100.0f + 0.5f));
        DrawPixelRect(resX, f3Y, resW, f3H, sw, sh, {0.08f, 0.12f, 0.18f, 0.68f});
        DrawBitmapText(resBuf, resX + resW * 0.10f, f3Y + f3H * 0.30f, 1.35f * sc, sw, sh, {0.95f, 0.85f, 0.45f, 0.96f});
    }

    // Tactical Vitals & Ordnance Clusters (editable via HudShieldBar & HudGrenadeBadge in UI Layout Editor)
    if (ctx.showCombatHud) {
        const float sc = std::clamp(sh / 720.0f, 0.75f, 1.35f);
        // Bottom-left Shield/Armor segmented bar in tactical frame
        const UIElement* shieldElem = FindElementByBinding(layout, UIBinding::HudShieldBar);
        if (ctx.playerMaxArmor > 0.0f && (!shieldElem || (shieldElem->visible && (!shieldElem->mobileOnly || ctx.showMobileWidgets)))) {
            float boxW = 248.0f * sc;
            float boxH = 38.0f * sc;
            float boxX = 18.0f * sc;
            float boxY = sh - 122.0f * sc;
            glm::vec4 bgCol{0.04f, 0.08f, 0.13f, 0.80f};
            glm::vec4 fillCol{0.26f, 0.84f, 1.0f, 0.96f};
            if (shieldElem) {
                const UIRect sr = ComputeElementRect(*shieldElem, sw, sh, layout.safeArea);
                boxX = sr.x; boxY = sr.y; boxW = sr.w; boxH = sr.h;
                bgCol = shieldElem->bgColor;
                fillCol = shieldElem->fgColor;
            }
            const float frac = std::clamp(ctx.playerArmor / ctx.playerMaxArmor, 0.0f, 1.0f);
            DrawTacticalFrame(boxX, boxY, boxW, boxH, sc, sw, sh,
                              bgCol,
                              {fillCol.r, fillCol.g, fillCol.b, 0.58f},
                              fillCol, 7.0f);
            char armBuf[36];
            std::snprintf(armBuf, sizeof(armBuf), "SHIELD: %d / %d",
                          static_cast<int>(ctx.playerArmor + 0.5f),
                          static_cast<int>(ctx.playerMaxArmor + 0.5f));
            const float fScale = shieldElem ? (shieldElem->fontScale * uiScale) : (1.25f * sc);
            DrawBitmapText(armBuf, boxX + 10.0f * sc, boxY + 5.0f * sc, fScale, sw, sh, {0.68f, 0.94f, 1.0f, 0.96f});
            const float barY = boxY + std::min(boxH * 0.52f, 20.0f * sc);
            const float barH = std::max(6.0f * sc, boxH - (barY - boxY) - 6.0f * sc);
            DrawSegmentedBar(boxX + 10.0f * sc, barY, std::max(16.0f, boxW - 20.0f * sc), barH, sc, sw, sh,
                             frac, 14, fillCol, {0.09f, 0.16f, 0.22f, 0.85f});
        }

        // Bottom-right Frag Ordnance tactical pill
        const UIElement* grenElem = FindElementByBinding(layout, UIBinding::HudGrenadeBadge);
        if (!grenElem || (grenElem->visible && (!grenElem->mobileOnly || ctx.showMobileWidgets))) {
            float ordW = 128.0f * sc;
            float ordH = 26.0f * sc;
            float ordX = sw - 22.0f * sc - ordW;
            float ordY = sh - 114.0f * sc;
            glm::vec4 bgCol{0.04f, 0.08f, 0.13f, 0.80f};
            const bool hasGren = (ctx.grenades > 0);
            glm::vec4 gCol = hasGren
                ? (grenElem ? grenElem->fgColor : glm::vec4{0.96f, 0.76f, 0.26f, 0.95f})
                : glm::vec4{0.45f, 0.52f, 0.60f, 0.70f};
            if (grenElem) {
                const UIRect gr = ComputeElementRect(*grenElem, sw, sh, layout.safeArea);
                ordX = gr.x; ordY = gr.y; ordW = gr.w; ordH = gr.h;
                bgCol = grenElem->bgColor;
            }
            DrawTacticalFrame(ordX, ordY, ordW, ordH, sc, sw, sh,
                              bgCol,
                              {gCol.r, gCol.g, gCol.b, 0.55f}, gCol, 6.0f);
            char gBuf[32];
            std::snprintf(gBuf, sizeof(gBuf), ctx.showMobileWidgets ? "FRAG x%d" : "FRAG x%d [G]", ctx.grenades);
            const float gf = grenElem ? (grenElem->fontScale * uiScale) : (1.35f * sc);
            const float gw = static_cast<float>(std::strlen(gBuf)) * 6.0f * gf;
            DrawBitmapText(gBuf, ordX + (ordW - gw) * 0.5f, ordY + (ordH - 8.0f * gf) * 0.5f, gf, sw, sh, gCol);
        }
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderOverlayScreen(int viewportW, int viewportH, const char* title, const char* subtitle, const char* prompt) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = sh / 720.0f;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // Full-screen dim backdrop + centered card
    DrawPixelRect(0.0f, 0.0f, sw, sh, sw, sh, {0.03f, 0.04f, 0.07f, 0.72f});

    const float cardW = 540.0f * sc;
    const float cardH = 220.0f * sc;
    const float cx = (sw - cardW) * 0.5f;
    const float cy = (sh - cardH) * 0.5f;
    DrawPixelRect(cx, cy, cardW, cardH, sw, sh, {0.08f, 0.10f, 0.15f, 0.92f});
    DrawPixelRect(cx, cy, cardW, 4.0f * sc, sw, sh, {0.30f, 0.85f, 0.55f, 0.95f});

    auto drawCentered = [&](const char* str, float yPos, float fontScale, const glm::vec4& col) {
        if (!str || str[0] == '\0') return;
        const float w = static_cast<float>(std::strlen(str)) * 6.5f * fontScale * sc;
        DrawBitmapText(str, (sw - w) * 0.5f, yPos, fontScale * sc, sw, sh, col);
    };

    drawCentered(title,    cy + 38.0f * sc,  3.5f, {0.96f, 0.98f, 1.0f, 1.0f});
    drawCentered(subtitle, cy + 105.0f * sc, 2.0f, {0.72f, 0.80f, 0.92f, 0.95f});
    drawCentered(prompt,   cy + 162.0f * sc, 2.1f, {0.32f, 0.92f, 0.58f, 1.0f});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderLoadingScreen(int viewportW, int viewportH, const char* title, const char* statusText, float progress, const char* assetName) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.5f);
    const float p = std::clamp(progress, 0.0f, 1.0f);

    glViewport(0, 0, viewportW, viewportH);
    glClearColor(0.03f, 0.04f, 0.07f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // Stylized dark FPS splash backdrop with subtle horizontal band & corner brackets
    DrawPixelRect(0.0f, 0.0f, sw, sh, sw, sh, {0.03f, 0.04f, 0.07f, 1.0f});
    DrawPixelRect(0.0f, sh * 0.25f, sw, sh * 0.50f, sw, sh, {0.045f, 0.06f, 0.095f, 0.85f});
    DrawPixelRect(0.0f, 0.0f, sw, 4.0f * sc, sw, sh, {0.26f, 0.84f, 0.56f, 0.90f});

    // Subtle screen corner tactical brackets
    const float brLen = 28.0f * sc;
    const float brThk = 2.0f * sc;
    const float brPad = 24.0f * sc;
    const glm::vec4 brCol{0.26f, 0.84f, 0.56f, 0.35f};
    DrawPixelRect(brPad, brPad, brLen, brThk, sw, sh, brCol);
    DrawPixelRect(brPad, brPad, brThk, brLen, sw, sh, brCol);
    DrawPixelRect(sw - brPad - brLen, brPad, brLen, brThk, sw, sh, brCol);
    DrawPixelRect(sw - brPad - brThk, brPad, brThk, brLen, sw, sh, brCol);
    DrawPixelRect(brPad, sh - brPad - brThk, brLen, brThk, sw, sh, brCol);
    DrawPixelRect(brPad, sh - brPad - brLen, brThk, brLen, sw, sh, brCol);
    DrawPixelRect(sw - brPad - brLen, sh - brPad - brThk, brLen, brThk, sw, sh, brCol);
    DrawPixelRect(sw - brPad - brThk, sh - brPad - brLen, brThk, brLen, sw, sh, brCol);

    // Centered splash card
    const float cardW = 640.0f * sc;
    const float cardH = 310.0f * sc;
    const float cx = (sw - cardW) * 0.5f;
    const float cy = (sh - cardH) * 0.5f;
    DrawPixelRect(cx - 2.0f * sc, cy - 2.0f * sc, cardW + 4.0f * sc, cardH + 4.0f * sc, sw, sh, {0.14f, 0.22f, 0.28f, 0.65f});
    DrawPixelRect(cx, cy, cardW, cardH, sw, sh, {0.07f, 0.09f, 0.14f, 0.96f});
    DrawPixelRect(cx, cy, cardW, 4.0f * sc, sw, sh, {0.26f, 0.84f, 0.56f, 1.0f});

    // Tactical crosshair emblem above title
    const float embX = sw * 0.5f;
    const float embY = cy + 48.0f * sc;
    const glm::vec4 emCol{0.26f, 0.84f, 0.56f, 1.0f};
    const float eOut = 22.0f * sc;
    const float eIn = 9.0f * sc;
    const float eThk = 3.0f * sc;
    DrawPixelRect(embX - eThk * 0.5f, embY - eOut, eThk, eOut - eIn, sw, sh, emCol);
    DrawPixelRect(embX - eThk * 0.5f, embY + eIn,  eThk, eOut - eIn, sw, sh, emCol);
    DrawPixelRect(embX - eOut, embY - eThk * 0.5f, eOut - eIn, eThk, sw, sh, emCol);
    DrawPixelRect(embX + eIn,  embY - eThk * 0.5f, eOut - eIn, eThk, sw, sh, emCol);
    DrawPixelRect(embX - 3.0f * sc, embY - 3.0f * sc, 6.0f * sc, 6.0f * sc, sw, sh, {0.95f, 0.98f, 1.0f, 1.0f});

    auto drawCentered = [&](const char* str, float yPos, float fontScale, const glm::vec4& col) {
        if (!str || str[0] == '\0') return;
        const float w = static_cast<float>(std::strlen(str)) * 6.5f * fontScale * sc;
        DrawBitmapText(str, (sw - w) * 0.5f, yPos, fontScale * sc, sw, sh, col);
    };

    drawCentered(title ? title : "FPS ENGINE", cy + 90.0f * sc, 3.2f, {0.96f, 0.98f, 1.0f, 1.0f});
    drawCentered(statusText ? statusText : "LOADING...", cy + 150.0f * sc, 1.65f, {0.72f, 0.80f, 0.92f, 0.95f});

    // Progress bar track + fill + percentage
    const float barW = cardW - 96.0f * sc;
    const float barH = 14.0f * sc;
    const float barX = cx + 48.0f * sc;
    const float barY = cy + 190.0f * sc;
    DrawPixelRect(barX, barY, barW, barH, sw, sh, {0.14f, 0.17f, 0.24f, 1.0f});
    if (p > 0.001f) {
        DrawPixelRect(barX, barY, barW * p, barH, sw, sh, {0.26f, 0.84f, 0.56f, 1.0f});
    }

    // Current loading asset name below the progress bar
    if (assetName && assetName[0] != '\0') {
        drawCentered(assetName, barY + barH + 14.0f * sc, 1.35f, {0.52f, 0.84f, 0.70f, 0.95f});
    }

    char pctBuf[16];
    std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(p * 100.0f + 0.5f));
    drawCentered(pctBuf, barY + barH + 42.0f * sc, 1.55f, {0.60f, 0.68f, 0.80f, 0.95f});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderProfilerOverlay(int viewportW, int viewportH, const ProfilerOverlayStats& stats) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.5f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    const float padX = 12.0f * sc;
    const float padY = 10.0f * sc;
    const float lineH = 17.0f * sc;
    const float panelX = 14.0f * sc;
    const float panelY = 14.0f * sc;
    const float fontSc = 1.65f * sc;
    const char* sceneLabel = (stats.sceneName && stats.sceneName[0] != '\0') ? stats.sceneName : "NONE";
    char sceneLine[128];
    std::snprintf(sceneLine, sizeof(sceneLine), "SCENE: %s", sceneLabel);
    const float sceneLineW = padX * 2.0f + static_cast<float>(std::strlen(sceneLine)) * 6.5f * fontSc;
    const float panelW = std::max(330.0f * sc, std::min(sceneLineW, sw - panelX * 2.0f));
    const float panelH = padY * 2.0f + lineH * 9.0f;

    // Translucent dark telemetry card + cyan accent bar
    DrawPixelRect(panelX, panelY, panelW, panelH, sw, sh, {0.04f, 0.06f, 0.09f, 0.82f});
    DrawPixelRect(panelX, panelY, panelW, 3.0f * sc, sw, sh, {0.22f, 0.88f, 0.96f, 0.95f});

    const float textX = panelX + padX;
    float y = panelY + padY;

    char line[128];
    const uint32_t totalDraws = stats.shadowDrawCalls + stats.worldDrawCalls + stats.viewmodelDrawCalls;
    const glm::vec4 fpsCol = (stats.fps >= 55.0f)
        ? glm::vec4{0.32f, 0.95f, 0.55f, 1.0f}
        : ((stats.fps >= 30.0f) ? glm::vec4{0.98f, 0.80f, 0.25f, 1.0f} : glm::vec4{0.98f, 0.30f, 0.28f, 1.0f});

    DrawBitmapText("PROFILER F3", textX, y, fontSc, sw, sh, {0.22f, 0.88f, 0.96f, 1.0f});
    y += lineH;

    DrawBitmapText(sceneLine, textX, y, fontSc, sw, sh, {0.95f, 0.90f, 0.55f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "FPS: %.1f  FRAME: %.2f MS", stats.fps, stats.frameMs);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, fpsCol);
    y += lineH;

    std::snprintf(line, sizeof(line), "DRAWS: %u  W:%u S:%u VM:%u",
                  totalDraws, stats.worldDrawCalls, stats.shadowDrawCalls, stats.viewmodelDrawCalls);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, {0.92f, 0.95f, 0.98f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "CULL: %u/%u  PCF:%s  RES:%d%%",
                  stats.culledWorld, stats.submittedWorld, stats.shadowsEnabled ? "ON" : "OFF",
                  static_cast<int>(stats.renderScale * 100.0f + 0.5f));
    DrawBitmapText(line, textX, y, fontSc, sw, sh, {0.82f, 0.88f, 0.95f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "VFX POOL: %zu / %zu", stats.vfxActive, stats.vfxCapacity);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, {0.88f, 0.82f, 0.65f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "PROJ POOL: %zu / %zu", stats.projActive, stats.projCapacity);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, {0.88f, 0.82f, 0.65f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "GRENADES: %zu / %zu", stats.grenadesActive, stats.grenadesCapacity);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, {0.88f, 0.82f, 0.65f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "AUDIO VOICES: %zu / %zu", stats.audioVoicesActive, stats.audioVoicesMax);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, {0.75f, 0.88f, 0.98f, 1.0f});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderCombatFeedback(int viewportW, int viewportH, const CombatHudFeedback& fb) const {
    const bool hasDamage = (fb.damageAlpha > 0.01f);
    const bool hasLowHp = (fb.lowHealthAlpha > 0.01f);
    const bool hasFeed = (fb.killFeed != nullptr && fb.killFeedCount > 0);
    if (viewportW <= 0 || viewportH <= 0 || (!hasDamage && !hasLowHp && !fb.incomingGrenade && !hasFeed)) {
        return;
    }

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.5f);
    const float cx = sw * 0.5f;
    const float cy = sh * 0.5f;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // 0. Pulsing Low-Health Crimson Edge Vignette (feathered multi-band border)
    if (hasLowHp) {
        const float pulse = 0.72f + 0.28f * std::sin(fb.lowHealthPulsePhase * 5.2f);
        const float baseA = std::clamp(fb.lowHealthAlpha, 0.0f, 1.0f) * pulse;
        const float maxDepth = 74.0f * sc;
        constexpr int kBands = 4;
        for (int b = 0; b < kBands; ++b) {
            const float f0 = static_cast<float>(b) / static_cast<float>(kBands);
            const float f1 = static_cast<float>(b + 1) / static_cast<float>(kBands);
            const float d0 = f0 * maxDepth;
            const float thick = (f1 - f0) * maxDepth;
            const float bandA = baseA * (1.0f - f0) * (1.0f - f0) * 0.34f;
            const glm::vec4 vc{0.68f, 0.03f, 0.03f, bandA};
            // Top & Bottom strips
            DrawPixelRect(d0, d0, sw - d0 * 2.0f, thick, sw, sh, vc);
            DrawPixelRect(d0, sh - d0 - thick, sw - d0 * 2.0f, thick, sw, sh, vc);
            // Left & Right strips (between top & bottom)
            const float midH = std::max(0.0f, sh - (d0 + thick) * 2.0f);
            DrawPixelRect(d0, d0 + thick, thick, midH, sw, sh, vc);
            DrawPixelRect(sw - d0 - thick, d0 + thick, thick, midH, sw, sh, vc);
        }
    }

    // 1. Directional Damage Arc around crosshair pointing toward attacker
    if (hasDamage) {
        const float radius = 112.0f * sc;
        const float alpha = std::clamp(fb.damageAlpha, 0.0f, 1.0f);
        constexpr int kSegs = 11;
        for (int i = -kSegs / 2; i <= kSegs / 2; ++i) {
            const float norm = static_cast<float>(i) / static_cast<float>(kSegs / 2); // [-1..1]
            const float ang = fb.damageAngleRad + norm * 0.42f;
            // 0 = up (-Y in screen space), +pi/2 = right (+X)
            const float px = cx + std::sin(ang) * radius;
            const float py = cy - std::cos(ang) * radius;
            const float taper = 1.0f - std::fabs(norm) * 0.65f;
            const float sz = (13.0f * taper + 4.0f) * sc;
            const glm::vec4 col{0.96f, 0.14f, 0.12f, alpha * taper * 0.88f};
            DrawPixelRect(px - sz * 0.5f, py - sz * 0.5f, sz, sz, sw, sh, col);
        }
    }

    // 2. Incoming Enemy Grenade Directional Warning
    if (fb.incomingGrenade) {
        const float pulse = 0.55f + 0.45f * std::sin(fb.grenadePulsePhase * 12.0f);
        const float radius = 82.0f * sc;
        const float gx = cx + std::sin(fb.incomingGrenadeAngleRad) * radius;
        const float gy = cy - std::cos(fb.incomingGrenadeAngleRad) * radius;
        const float boxSz = 16.0f * sc;
        DrawPixelRect(gx - boxSz * 0.5f, gy - boxSz * 0.5f, boxSz, boxSz, sw, sh,
                      {1.0f, 0.42f, 0.08f, 0.90f * pulse});

        const char* warnTxt = "! GRENADE !";
        const float fontPx = 2.0f * sc;
        const float textW = static_cast<float>(std::strlen(warnTxt)) * 6.0f * fontPx;
        const float pillW = textW + 18.0f * sc;
        const float pillH = 22.0f * sc;
        const float pillX = cx - pillW * 0.5f;
        const float pillY = cy + 68.0f * sc;
        DrawPixelRect(pillX, pillY, pillW, pillH, sw, sh, {0.22f, 0.04f, 0.02f, 0.82f * pulse});
        DrawBitmapText(warnTxt, pillX + 9.0f * sc, pillY + 4.0f * sc, fontPx, sw, sh, {1.0f, 0.72f, 0.22f, pulse});
    }

    // 3. Kill Feed (up to 4 entries, editable via HudKillFeed in UI Layout Editor)
    const UIElement* kfElem = m_activeHudLayout ? FindElementByBinding(*m_activeHudLayout, UIBinding::HudKillFeed) : nullptr;
    if (hasFeed && (!kfElem || kfElem->visible)) {
        const float uiScale = sh / 720.0f;
        const float fontPx = kfElem ? (kfElem->fontScale * uiScale) : (2.0f * sc);
        const float padX = 10.0f * sc;
        const float rowH = 24.0f * sc;
        const float gapY = 5.0f * sc;
        const int count = std::min(fb.killFeedCount, 4);

        float rightEdge = sw - 16.0f * sc;
        float startY = 16.0f * sc;
        bool alignLeft = false;
        if (kfElem) {
            const UIRect kr = ComputeElementRect(*kfElem, sw, sh, m_activeHudLayout->safeArea);
            startY = kr.y;
            if (kfElem->anchorMin.x < 0.5f) {
                alignLeft = true;
                rightEdge = kr.x;
            } else {
                rightEdge = kr.x + kr.w;
            }
        }

        for (int i = 0; i < count; ++i) {
            const KillFeedEntry& e = fb.killFeed[i];
            if (e.timeRemaining <= 0.0f || e.text.empty()) continue;
            const float fade = std::clamp(e.timeRemaining / 0.8f, 0.0f, 1.0f);
            const float textW = static_cast<float>(e.text.size()) * 6.0f * fontPx;
            const float boxW = textW + padX * 2.0f + 5.0f * sc;
            const float boxX = alignLeft ? rightEdge : (rightEdge - boxW);
            const float boxY = startY + static_cast<float>(i) * (rowH + gapY);

            const glm::vec4 bg = kfElem ? kfElem->bgColor : glm::vec4{0.06f, 0.07f, 0.10f, 0.74f};
            DrawPixelRect(boxX, boxY, boxW, rowH, sw, sh, {bg.r, bg.g, bg.b, bg.a * fade});
            const glm::vec4 accent = e.isHeadshot
                ? glm::vec4{1.0f, 0.78f, 0.18f, 0.95f * fade}
                : glm::vec4{0.92f, 0.28f, 0.24f, 0.90f * fade};
            DrawPixelRect(boxX, boxY, 4.0f * sc, rowH, sw, sh, accent);

            const glm::vec4 textCol = e.isHeadshot
                ? glm::vec4{1.0f, 0.92f, 0.55f, fade}
                : glm::vec4{0.94f, 0.96f, 0.98f, fade};
            DrawBitmapText(e.text.c_str(), boxX + padX + 3.0f * sc, boxY + 5.0f * sc, fontPx, sw, sh, textCol);
        }
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderGameModeBanner(int viewportW, int viewportH, const char* bannerText, const char* subBannerText) const {
    if (viewportW <= 0 || viewportH <= 0 || !bannerText || bannerText[0] == '\0') return;

    const UIElement* elem = m_activeHudLayout ? FindElementByBinding(*m_activeHudLayout, UIBinding::HudGameModeBanner) : nullptr;
    if (elem && !elem->visible) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.4f);
    const float uiScale = sh / 720.0f;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    const float fontPx = elem ? (elem->fontScale * uiScale) : (2.0f * sc);
    const float textW = static_cast<float>(std::strlen(bannerText)) * 6.0f * fontPx;
    float pillW = textW + 28.0f * sc;
    float pillH = 26.0f * sc;
    float pillX = (sw - pillW) * 0.5f;
    float pillY = 12.0f * sc;
    glm::vec4 bgCol{0.06f, 0.08f, 0.12f, 0.78f};
    glm::vec4 accCol{0.26f, 0.74f, 0.98f, 0.92f};
    if (elem) {
        const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
        pillW = std::max(r.w, textW + 24.0f * sc);
        pillH = r.h;
        pillX = r.x + (r.w - pillW) * 0.5f;
        pillY = r.y;
        bgCol = elem->bgColor;
        accCol = elem->fgColor;
    }

    DrawPixelRect(pillX, pillY, pillW, pillH, sw, sh, bgCol);
    DrawPixelRect(pillX, pillY, pillW, 2.5f * sc, sw, sh, accCol);
    DrawBitmapText(bannerText, pillX + (pillW - textW) * 0.5f, pillY + (pillH - 8.0f * fontPx) * 0.5f, fontPx, sw, sh, {0.95f, 0.97f, 1.0f, 1.0f});

    if (subBannerText && subBannerText[0] != '\0') {
        const float subW = static_cast<float>(std::strlen(subBannerText)) * 6.0f * fontPx;
        const float subPillW = subW + 24.0f * sc;
        const float subPillH = 24.0f * sc;
        const float subX = pillX + (pillW - subPillW) * 0.5f;
        const float subY = pillY + pillH + 6.0f * sc;
        DrawPixelRect(subX, subY, subPillW, subPillH, sw, sh, {0.14f, 0.10f, 0.03f, 0.85f});
        DrawBitmapText(subBannerText, subX + 12.0f * sc, subY + 6.0f * sc, fontPx, sw, sh, {1.0f, 0.86f, 0.30f, 1.0f});
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderAlertBanner(int viewportW, int viewportH, const char* text, float alpha, bool isCompletion) const {
    if (viewportW <= 0 || viewportH <= 0 || !text || text[0] == '\0' || alpha <= 0.01f) return;

    const UIElement* elem = m_activeHudLayout ? FindElementByBinding(*m_activeHudLayout, UIBinding::HudAlertBanner) : nullptr;
    if (elem && !elem->visible) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.4f);
    const float uiScale = sh / 720.0f;
    const float a = std::clamp(alpha, 0.0f, 1.0f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    const float fontPx = elem ? (elem->fontScale * uiScale) : (2.25f * sc);
    const float textW = static_cast<float>(std::strlen(text)) * 6.0f * fontPx;
    float pillW = textW + 40.0f * sc;
    float pillH = 34.0f * sc;
    float pillX = (sw - pillW) * 0.5f;
    float pillY = sh * 0.16f;
    if (elem) {
        const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
        pillW = std::max(r.w, textW + 32.0f * sc);
        pillH = r.h;
        pillX = r.x + (r.w - pillW) * 0.5f;
        pillY = r.y;
    }

    const glm::vec4 bg = isCompletion
        ? glm::vec4{0.05f, 0.16f, 0.09f, 0.88f * a}
        : glm::vec4{0.22f, 0.04f, 0.04f, 0.90f * a};
    const glm::vec4 accent = isCompletion
        ? glm::vec4{0.22f, 0.96f, 0.50f, a}
        : glm::vec4{1.0f, 0.28f, 0.22f, a};
    const glm::vec4 txtCol = isCompletion
        ? glm::vec4{0.90f, 1.0f, 0.92f, a}
        : glm::vec4{1.0f, 0.92f, 0.90f, a};

    DrawPixelRect(pillX, pillY, pillW, pillH, sw, sh, bg);
    DrawPixelRect(pillX, pillY, pillW, 3.0f * sc, sw, sh, accent);
    DrawPixelRect(pillX, pillY + pillH - 3.0f * sc, pillW, 3.0f * sc, sw, sh, accent);
    DrawBitmapText(text, pillX + (pillW - textW) * 0.5f, pillY + (pillH - 8.0f * fontPx) * 0.5f, fontPx, sw, sh, txtCol);

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderInteractionPrompt(int viewportW, int viewportH, const char* keyLabel, const char* promptText, bool isMobile) const {
    if (viewportW <= 0 || viewportH <= 0 || !promptText || promptText[0] == '\0') return;

    const UIElement* elem = nullptr;
    if (m_activeHudLayout) {
        if (isMobile) {
            elem = FindElementByBinding(*m_activeHudLayout, UIBinding::TouchInteract);
            if (!elem) elem = FindElementByBinding(*m_activeHudLayout, UIBinding::HudInteractPrompt);
        } else {
            elem = FindElementByBinding(*m_activeHudLayout, UIBinding::HudInteractPrompt);
        }
        if (elem && !elem->visible) return;
    }

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.4f);
    const float uiScale = sh / 720.0f;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    if (isMobile) {
        // Android / Touch UI: tactile interactive button (NO "Press E" message!)
        const float btnFont = elem ? (elem->fontScale * uiScale) : (2.1f * sc);
        char btnLabel[96];
        std::snprintf(btnLabel, sizeof(btnLabel), "INTERACT: %s", promptText);
        const float labelW = static_cast<float>(std::strlen(btnLabel)) * 6.0f * btnFont;
        float btnW = std::max(220.0f * sc, labelW + 38.0f * sc);
        float btnH = 54.0f * sc;
        float btnX = (sw - btnW) * 0.5f;
        float btnY = sh * 0.62f;
        glm::vec4 bgCol{0.08f, 0.34f, 0.48f, 0.88f};
        glm::vec4 fgCol{0.96f, 0.99f, 1.0f, 1.0f};
        if (elem) {
            const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
            btnW = std::max(r.w, labelW + 28.0f * sc);
            btnH = std::max(r.h, 44.0f * sc);
            btnX = r.x + (r.w - btnW) * 0.5f;
            btnY = r.y + (r.h - btnH) * 0.5f;
            bgCol = elem->bgColor;
            fgCol = elem->fgColor;
        }
        DrawTacticalFrame(btnX, btnY, btnW, btnH, sc, sw, sh,
                          bgCol,
                          {0.34f, 0.90f, 1.0f, 0.95f},
                          {0.98f, 0.84f, 0.32f, 1.0f}, 9.0f);
        DrawBitmapText(btnLabel,
                       btnX + (btnW - labelW) * 0.5f,
                       btnY + (btnH - 8.0f * btnFont) * 0.5f,
                       btnFont, sw, sh, fgCol);

        glBindVertexArray(0);
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
        return;
    }

    const char* keyStr = (keyLabel && keyLabel[0] != '\0') ? keyLabel : "E";
    const float keyFont = 2.0f * sc;
    const float msgFont = elem ? (elem->fontScale * uiScale) : (1.9f * sc);
    const float iconSize = 30.0f * sc;
    const float keyTextW = static_cast<float>(std::strlen(keyStr)) * 6.0f * keyFont;
    const float msgTextW = static_cast<float>(std::strlen(promptText)) * 6.0f * msgFont;
    const float gap = 10.0f * sc;
    const float padX = 14.0f * sc;
    float pillW = padX + iconSize + gap + msgTextW + padX;
    float pillH = 42.0f * sc;
    float pillX = (sw - pillW) * 0.5f;
    float pillY = sh * 0.62f;
    glm::vec4 bgCol{0.05f, 0.08f, 0.12f, 0.84f};
    glm::vec4 accCol{0.28f, 0.84f, 1.0f, 0.95f};
    if (elem) {
        const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
        pillW = std::max(r.w, pillW);
        pillH = r.h;
        pillX = r.x + (r.w - pillW) * 0.5f;
        pillY = r.y;
        bgCol = elem->bgColor;
        accCol = elem->fgColor;
    }

    // Outer container
    DrawPixelRect(pillX, pillY, pillW, pillH, sw, sh, bgCol);
    DrawPixelRect(pillX, pillY, pillW, 2.5f * sc, sw, sh, accCol);
    DrawPixelRect(pillX, pillY + pillH - 2.0f * sc, pillW, 2.0f * sc, sw, sh, {accCol.r, accCol.g, accCol.b, 0.45f});

    // Interaction keycap icon box
    const float boxX = pillX + padX;
    const float boxY = pillY + (pillH - iconSize) * 0.5f;
    DrawPixelRect(boxX, boxY, iconSize, iconSize, sw, sh, {0.16f, 0.58f, 0.82f, 0.95f});
    DrawPixelRect(boxX + 2.0f * sc, boxY + 2.0f * sc, iconSize - 4.0f * sc, iconSize - 4.0f * sc,
                  sw, sh, {0.08f, 0.14f, 0.22f, 0.96f});
    DrawBitmapText(keyStr,
                   boxX + (iconSize - keyTextW) * 0.5f,
                   boxY + (iconSize - 8.0f * keyFont) * 0.5f + 1.0f * sc,
                   keyFont, sw, sh, {0.95f, 0.99f, 1.0f, 1.0f});

    // Interaction name text
    DrawBitmapText(promptText,
                   boxX + iconSize + gap,
                   pillY + (pillH - 8.0f * msgFont) * 0.5f + 1.0f * sc,
                   msgFont, sw, sh, {0.96f, 0.98f, 1.0f, 1.0f});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderObjectiveHud(int viewportW, int viewportH, const ObjectiveHudEntry* entries, int count) const {
    if (viewportW <= 0 || viewportH <= 0 || !entries || count <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.4f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // 1. Top-center Zone Badges (A / B / C) below GameMode banner
    const int n = std::min(count, 6);
    const float badgeW = 40.0f * sc;
    const float badgeH = 26.0f * sc;
    const float gap = 8.0f * sc;
    const float totalW = static_cast<float>(n) * badgeW + static_cast<float>(n - 1) * gap;
    const float startX = (sw - totalW) * 0.5f;
    const float startY = 44.0f * sc;
    const float fontPx = 2.0f * sc;

    const ObjectiveHudEntry* activeInside = nullptr;
    for (int i = 0; i < n; ++i) {
        const ObjectiveHudEntry& oz = entries[i];
        if (oz.playerInside) activeInside = &oz;

        const float bx = startX + static_cast<float>(i) * (badgeW + gap);
        glm::vec4 bgCol{0.18f, 0.20f, 0.25f, 0.84f};
        if (oz.contested)         bgCol = {0.72f, 0.56f, 0.10f, 0.92f};
        else if (oz.owner == 1)   bgCol = {0.14f, 0.44f, 0.86f, 0.92f};
        else if (oz.owner == 2)   bgCol = {0.78f, 0.18f, 0.16f, 0.92f};

        DrawPixelRect(bx, startY, badgeW, badgeH, sw, sh, bgCol);
        const char* lbl = (oz.label && oz.label[0]) ? oz.label : "?";
        const float tw = static_cast<float>(std::strlen(lbl)) * 6.0f * fontPx;
        DrawBitmapText(lbl, bx + (badgeW - tw) * 0.5f, startY + 6.0f * sc, fontPx, sw, sh, {1.0f, 1.0f, 1.0f, 1.0f});
    }

    // 2. Active Capture Progress Bar when player stands inside a zone
    if (activeInside) {
        const float barW = 240.0f * sc;
        const float barH = 16.0f * sc;
        const float barX = (sw - barW) * 0.5f;
        const float barY = sh * 0.68f;
        const float pct = std::clamp(std::fabs(activeInside->progress), 0.0f, 1.0f);

        char titleBuf[64];
        if (activeInside->contested) {
            std::snprintf(titleBuf, sizeof(titleBuf), "ZONE %s - CONTESTED", activeInside->label);
        } else if (activeInside->owner == 1) {
            std::snprintf(titleBuf, sizeof(titleBuf), "ZONE %s - SECURED", activeInside->label);
        } else {
            std::snprintf(titleBuf, sizeof(titleBuf), "CAPTURING ZONE %s (%d%%)", activeInside->label, static_cast<int>(pct * 100.0f));
        }

        const float tw = static_cast<float>(std::strlen(titleBuf)) * 6.0f * fontPx;
        DrawBitmapText(titleBuf, (sw - tw) * 0.5f, barY - 22.0f * sc, fontPx, sw, sh, {1.0f, 0.96f, 0.85f, 1.0f});
        DrawPixelRect(barX, barY, barW, barH, sw, sh, {0.06f, 0.08f, 0.12f, 0.85f});
        const glm::vec4 fillCol = activeInside->contested
            ? glm::vec4{1.0f, 0.82f, 0.18f, 0.95f}
            : (activeInside->progress >= 0.0f ? glm::vec4{0.22f, 0.68f, 1.0f, 0.95f} : glm::vec4{0.94f, 0.24f, 0.20f, 0.95f});
        DrawPixelRect(barX + 2.0f * sc, barY + 2.0f * sc, (barW - 4.0f * sc) * pct, barH - 4.0f * sc, sw, sh, fillCol);
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderWaypoints(int viewportW, int viewportH, const glm::mat4& viewProj, const glm::vec3& cameraPos,
                                 const WaypointMarker* markers, int count, float animTimeSec) const {
    if (viewportW <= 0 || viewportH <= 0 || !markers || count <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.4f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    const float padX = 42.0f * sc;
    const float padY = 46.0f * sc;
    const float fontPx = 1.45f * sc;

    const int n = std::min(count, 12);
    for (int i = 0; i < n; ++i) {
        const WaypointMarker& m = markers[i];
        const float dist = glm::length(m.worldPos - cameraPos);
        const glm::vec4 clip = viewProj * glm::vec4(m.worldPos, 1.0f);
        const bool behind = (clip.w <= 0.001f);
        const float invW = 1.0f / std::max(std::fabs(clip.w), 0.001f);
        float ndcX = clip.x * invW;
        float ndcY = clip.y * invW;
        if (behind) {
            ndcX = -ndcX;
            ndcY = -ndcY;
        }

        float sx = (ndcX * 0.5f + 0.5f) * sw;
        float sy = (0.5f - ndcY * 0.5f) * sh;
        const bool clamped = behind || (sx < padX || sx > sw - padX || sy < padY || sy > sh - padY);
        if (clamped) {
            const float cx = sw * 0.5f;
            const float cy = sh * 0.5f;
            float dx = sx - cx;
            float dy = sy - cy;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-4f) { dx = 0.0f; dy = -1.0f; } else { dx /= len; dy /= len; }
            const float maxX = cx - padX;
            const float maxY = cy - padY;
            const float tx = (std::fabs(dx) > 1e-4f) ? (maxX / std::fabs(dx)) : 1e9f;
            const float ty = (std::fabs(dy) > 1e-4f) ? (maxY / std::fabs(dy)) : 1e9f;
            const float t = std::min(tx, ty);
            sx = cx + dx * t;
            sy = cy + dy * t;
        }

        const float pulseScale = m.pulse ? (1.0f + 0.16f * std::sin(animTimeSec * 6.5f)) : 1.0f;
        glm::vec4 col{0.18f, 0.94f, 0.48f, 0.95f}; // Extraction green
        if (m.kind == 1)      col = {0.98f, 0.78f, 0.20f, 0.95f}; // Objective amber
        else if (m.kind == 2) col = {0.96f, 0.24f, 0.22f, 0.92f}; // Hostile red

        const float sz = (clamped ? 9.0f : 11.0f) * sc * pulseScale;
        DrawPixelRect(sx - sz * 0.5f - 2.0f * sc, sy - sz * 0.5f - 2.0f * sc, sz + 4.0f * sc, sz + 4.0f * sc, sw, sh, {0.03f, 0.04f, 0.06f, 0.80f});
        DrawPixelRect(sx - sz * 0.5f, sy - sz * 0.5f, sz, sz, sw, sh, col);
        DrawPixelRect(sx - sz * 0.22f, sy - sz * 0.22f, sz * 0.44f, sz * 0.44f, sw, sh, {1.0f, 1.0f, 1.0f, 0.95f});

        char labelBuf[48];
        if (m.label && m.label[0]) {
            std::snprintf(labelBuf, sizeof(labelBuf), "%s %dM", m.label, static_cast<int>(dist + 0.5f));
        } else {
            std::snprintf(labelBuf, sizeof(labelBuf), "%dM", static_cast<int>(dist + 0.5f));
        }
        const float tw = static_cast<float>(std::strlen(labelBuf)) * 6.0f * fontPx;
        const float lx = std::clamp(sx - tw * 0.5f, 8.0f * sc, sw - tw - 8.0f * sc);
        const float ly = sy + sz * 0.5f + 5.0f * sc;
        DrawPixelRect(lx - 4.0f * sc, ly - 2.0f * sc, tw + 8.0f * sc, 7.0f * fontPx + 4.0f * sc, sw, sh, {0.04f, 0.05f, 0.08f, 0.72f});
        DrawBitmapText(labelBuf, lx, ly, fontPx, sw, sh, col);
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::DrawTacticalFrame(float x, float y, float w, float h, float sc, float sw, float sh,
                                   const glm::vec4& bgCol, const glm::vec4& borderCol,
                                   const glm::vec4& cornerCol, float cornerLen) const {
    const float b = std::max(1.0f, 1.5f * sc);
    const float cl = std::min(cornerLen * sc, std::min(w, h) * 0.35f);
    const float ct = std::max(2.0f, 2.2f * sc);

    // Translucent glass fill
    DrawPixelRect(x, y, w, h, sw, sh, bgCol);
    // Crisp 1.5px perimeter stroke
    DrawPixelRect(x, y, w, b, sw, sh, borderCol);
    DrawPixelRect(x, y + h - b, w, b, sw, sh, borderCol);
    DrawPixelRect(x, y, b, h, sw, sh, borderCol);
    DrawPixelRect(x + w - b, y, b, h, sw, sh, borderCol);

    // Glowing L-bracket corners
    DrawPixelRect(x, y, cl, ct, sw, sh, cornerCol);
    DrawPixelRect(x, y, ct, cl, sw, sh, cornerCol);
    DrawPixelRect(x + w - cl, y, cl, ct, sw, sh, cornerCol);
    DrawPixelRect(x + w - ct, y, ct, cl, sw, sh, cornerCol);
    DrawPixelRect(x, y + h - ct, cl, ct, sw, sh, cornerCol);
    DrawPixelRect(x, y + h - cl, ct, cl, sw, sh, cornerCol);
    DrawPixelRect(x + w - cl, y + h - ct, cl, ct, sw, sh, cornerCol);
    DrawPixelRect(x + w - ct, y + h - cl, ct, cl, sw, sh, cornerCol);
}

void UIRenderer::DrawTacticalButton(float x, float y, float w, float h, float sc, float sw, float sh,
                                    const char* label, bool highlighted, bool isGoldCta) const {
    const glm::vec4 bg = isGoldCta
        ? glm::vec4{0.28f, 0.21f, 0.08f, 0.94f}
        : (highlighted ? glm::vec4{0.10f, 0.24f, 0.34f, 0.94f} : glm::vec4{0.06f, 0.10f, 0.16f, 0.88f});
    const glm::vec4 border = isGoldCta
        ? glm::vec4{0.96f, 0.76f, 0.26f, 0.96f}
        : (highlighted ? glm::vec4{0.34f, 0.86f, 0.98f, 0.92f} : glm::vec4{0.22f, 0.56f, 0.72f, 0.52f});
    const glm::vec4 corner = isGoldCta
        ? glm::vec4{1.0f, 0.86f, 0.42f, 1.0f}
        : (highlighted ? glm::vec4{0.52f, 0.94f, 1.0f, 1.0f} : glm::vec4{0.30f, 0.76f, 0.94f, 0.78f});
    DrawTacticalFrame(x, y, w, h, sc, sw, sh, bg, border, corner, 8.0f);

    if (highlighted || isGoldCta) {
        DrawPixelRect(x + 2.0f * sc, y + 3.0f * sc, 3.5f * sc, h - 6.0f * sc, sw, sh, corner);
    }

    if (label && label[0]) {
        const float font = std::clamp(h * 0.048f, 1.35f * sc, 2.0f * sc);
        const float tw = static_cast<float>(std::strlen(label)) * 6.0f * font;
        const float ty = y + (h - 7.0f * font) * 0.5f;
        const glm::vec4 txtCol = isGoldCta
            ? glm::vec4{1.0f, 0.94f, 0.74f, 1.0f}
            : (highlighted ? glm::vec4{0.96f, 0.99f, 1.0f, 1.0f} : glm::vec4{0.82f, 0.90f, 0.96f, 0.95f});
        DrawBitmapText(label, x + (w - tw) * 0.5f, ty, font, sw, sh, txtCol);
    }
}

void UIRenderer::DrawSegmentedBar(float x, float y, float w, float h, float sc, float sw, float sh,
                                  float frac, int segments, const glm::vec4& fillCol, const glm::vec4& emptyCol) const {
    const int segs = std::max(1, segments);
    const float gap = std::max(1.5f, 2.2f * sc);
    const float segW = std::max(2.0f, (w - gap * static_cast<float>(segs - 1)) / static_cast<float>(segs));
    const float clamped = std::clamp(frac, 0.0f, 1.0f);
    const int filled = static_cast<int>(std::round(clamped * static_cast<float>(segs)));
    for (int i = 0; i < segs; ++i) {
        const float sx = x + static_cast<float>(i) * (segW + gap);
        DrawPixelRect(sx, y, segW, h, sw, sh, (i < filled) ? fillCol : emptyCol);
    }
}

void UIRenderer::DrawHeaderBar(float sw, float sh, float sc,
                               const char* leftTitle, const char* leftSub,
                               const char* rightTitle, const char* rightSub) const {
    const float barH = 58.0f * sc;
    DrawPixelRect(0.0f, 0.0f, sw, barH, sw, sh, {0.03f, 0.06f, 0.10f, 0.92f});
    DrawPixelRect(0.0f, barH - 2.0f * sc, sw, 2.0f * sc, sw, sh, {0.26f, 0.78f, 0.96f, 0.65f});
    DrawPixelRect(20.0f * sc, barH - 3.0f * sc, 140.0f * sc, 3.0f * sc, sw, sh, {0.42f, 0.92f, 1.0f, 0.95f});

    if (leftTitle && leftTitle[0]) {
        DrawBitmapText(leftTitle, 24.0f * sc, 12.0f * sc, 2.35f * sc, sw, sh, {0.92f, 0.97f, 1.0f, 1.0f});
    }
    if (leftSub && leftSub[0]) {
        DrawBitmapText(leftSub, 24.0f * sc, 36.0f * sc, 1.30f * sc, sw, sh, {0.46f, 0.76f, 0.92f, 0.88f});
    }
    if (rightTitle && rightTitle[0]) {
        const float rf = 1.75f * sc;
        const float rw = static_cast<float>(std::strlen(rightTitle)) * 6.0f * rf;
        DrawBitmapText(rightTitle, sw - 24.0f * sc - rw, 13.0f * sc, rf, sw, sh, {0.94f, 0.97f, 1.0f, 1.0f});
    }
    if (rightSub && rightSub[0]) {
        const float sf = 1.30f * sc;
        const float rw = static_cast<float>(std::strlen(rightSub)) * 6.0f * sf;
        DrawBitmapText(rightSub, sw - 24.0f * sc - rw, 36.0f * sc, sf, sw, sh, {0.96f, 0.78f, 0.28f, 0.96f});
    }
}

void UIRenderer::RenderMissionTracker(int viewportW, int viewportH, const MissionTrackerState& state) const {
    if (viewportW <= 0 || viewportH <= 0 || !state.objectiveTitle || !state.objectiveTitle[0]) return;

    const UIElement* elem = m_activeHudLayout ? FindElementByBinding(*m_activeHudLayout, UIBinding::HudMissionObjective) : nullptr;
    if (elem && !elem->visible) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.72f, 1.35f);
    const float uiScale = sh / 720.0f;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    const float fHdr = 1.20f * sc;
    const float fTitle = elem ? (elem->fontScale * uiScale) : (1.60f * sc);
    const float fSub = 1.25f * sc;
    const bool hasDetail = (state.objectiveDetail && state.objectiveDetail[0] != '\0');
    const float w1 = static_cast<float>(std::strlen(state.objectiveTitle)) * 6.0f * fTitle;
    const float w2 = hasDetail ? static_cast<float>(std::strlen(state.objectiveDetail)) * 6.0f * fSub : 0.0f;
    float boxW = std::clamp(std::max(w1, w2) + 52.0f * sc, 230.0f * sc, sw * 0.48f);
    float boxH = hasDetail ? (46.0f * sc) : (32.0f * sc);
    float boxX = (sw - boxW) * 0.5f;
    float boxY = 38.0f * sc;
    glm::vec4 bgCol{0.04f, 0.08f, 0.13f, 0.76f};
    glm::vec4 accent = state.isExtractionReady
        ? glm::vec4{0.20f, 0.96f, 0.52f, 1.0f}
        : glm::vec4{0.34f, 0.86f, 0.98f, 0.96f};
    if (elem) {
        const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
        boxW = std::max(r.w, std::min(sw * 0.65f, std::max(w1, w2) + 46.0f * sc));
        boxH = std::max(r.h, hasDetail ? (44.0f * sc) : (30.0f * sc));
        boxX = r.x + (r.w - boxW) * 0.5f;
        boxY = r.y;
        bgCol = elem->bgColor;
        if (!state.isExtractionReady) accent = elem->fgColor;
    }

    DrawTacticalFrame(boxX, boxY, boxW, boxH, sc, sw, sh,
                      bgCol,
                      {accent.r, accent.g, accent.b, 0.52f},
                      accent, 7.0f);

    // Objective diamond icon badge on left
    const float ix = boxX + 14.0f * sc;
    const float iy = boxY + (boxH - 12.0f * sc) * 0.5f;
    DrawPixelRect(ix, iy, 12.0f * sc, 12.0f * sc, sw, sh, {accent.r, accent.g, accent.b, 0.25f});
    DrawPixelRect(ix + 3.0f * sc, iy + 3.0f * sc, 6.0f * sc, 6.0f * sc, sw, sh, accent);

    const float tx = boxX + 34.0f * sc;
    DrawBitmapText("CURRENT OBJECTIVE:", tx, boxY + 5.0f * sc, fHdr, sw, sh, {0.52f, 0.82f, 0.95f, 0.88f});
    DrawBitmapText(state.objectiveTitle, tx, boxY + 17.0f * sc, fTitle, sw, sh, {0.95f, 0.98f, 1.0f, 1.0f});
    if (hasDetail) {
        DrawBitmapText(state.objectiveDetail, tx, boxY + 32.0f * sc, fSub, sw, sh, accent);
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderRadar(int viewportW, int viewportH, float playerX, float playerZ, float playerYawRad,
                             const RadarBlip* blips, int count, float rangeMeters, float animTimeSec) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const UIElement* elem = m_activeHudLayout ? FindElementByBinding(*m_activeHudLayout, UIBinding::HudRadar) : nullptr;
    if (elem && !elem->visible) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.35f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    float size = 120.0f * sc;
    float rx = 18.0f * sc;
    float ry = 18.0f * sc;
    glm::vec4 bgCol{0.03f, 0.07f, 0.11f, 0.82f};
    glm::vec4 borderCol{0.26f, 0.78f, 0.96f, 0.62f};
    glm::vec4 cornerCol{0.44f, 0.92f, 1.0f, 0.95f};
    if (elem) {
        const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
        size = std::max(48.0f * sc, std::min(r.w, r.h));
        rx = r.x;
        ry = r.y;
        bgCol = elem->bgColor;
        borderCol = {elem->fgColor.r, elem->fgColor.g, elem->fgColor.b, 0.62f};
        cornerCol = elem->fgColor;
    }
    const float cx = rx + size * 0.5f;
    const float cy = ry + size * 0.5f;
    const float halfR = size * 0.5f - 8.0f * sc;

    DrawTacticalFrame(rx, ry, size, size, sc, sw, sh,
                      bgCol,
                      borderCol,
                      cornerCol, 10.0f);

    // Subtle concentric radar grid rings + crosshairs
    DrawPixelRect(rx + 6.0f * sc, cy - 0.5f * sc, size - 12.0f * sc, 1.0f * sc, sw, sh, {0.28f, 0.68f, 0.86f, 0.24f});
    DrawPixelRect(cx - 0.5f * sc, ry + 6.0f * sc, 1.0f * sc, size - 12.0f * sc, sw, sh, {0.28f, 0.68f, 0.86f, 0.24f});
    for (int ring = 1; ring <= 2; ++ring) {
        const float rs = size * (ring == 1 ? 0.36f : 0.70f);
        const float ox = cx - rs * 0.5f;
        const float oy = cy - rs * 0.5f;
        const glm::vec4 rc{0.28f, 0.72f, 0.90f, 0.22f};
        DrawPixelRect(ox, oy, rs, 1.0f * sc, sw, sh, rc);
        DrawPixelRect(ox, oy + rs, rs, 1.0f * sc, sw, sh, rc);
        DrawPixelRect(ox, oy, 1.0f * sc, rs, sw, sh, rc);
        DrawPixelRect(ox + rs, oy, 1.0f * sc, rs, sw, sh, rc);
    }

    // Tactical sector micro-readout to the right of the radar (Reference #4)
    DrawBitmapText("TACTICAL // RADAR", rx + size + 10.0f * sc, ry + 4.0f * sc, 1.20f * sc, sw, sh, {0.48f, 0.84f, 0.96f, 0.85f});
    DrawBitmapText("RANGE: 45M", rx + size + 10.0f * sc, ry + 18.0f * sc, 1.15f * sc, sw, sh, {0.72f, 0.84f, 0.92f, 0.68f});

    // Camera forward from yaw (yaw=0 -> -Z, positive yaw -> right/+X)
    const float sinY = std::sin(playerYawRad);
    const float cosY = std::cos(playerYawRad);
    const float fwdX = sinY;
    const float fwdZ = -cosY;
    const float rightX = cosY;
    const float rightZ = sinY;

    // North indicator ('N' at world -Z)
    {
        const float nRight = rightZ * (-1.0f);
        const float nFwd = fwdZ * (-1.0f);
        const float nx = cx + nRight * (halfR - 3.0f * sc);
        const float ny = cy - nFwd * (halfR - 3.0f * sc);
        DrawBitmapText("N", nx - 3.5f * sc, ny - 4.0f * sc, 1.2f * sc, sw, sh, {0.55f, 0.85f, 1.0f, 0.85f});
    }

    const float invRange = 1.0f / std::max(rangeMeters, 5.0f);
    if (blips && count > 0) {
        for (int i = 0; i < count; ++i) {
            const RadarBlip& b = blips[i];
            const float dx = b.worldX - playerX;
            const float dz = b.worldZ - playerZ;
            const float localRight = dx * rightX + dz * rightZ;
            const float localFwd = dx * fwdX + dz * fwdZ;

            float nx = localRight * invRange;
            float ny = localFwd * invRange;
            const float distNorm = std::sqrt(nx * nx + ny * ny);
            if (distNorm > 1.0f) {
                if (b.kind == 2 || b.kind == 3) {
                    nx /= distNorm;
                    ny /= distNorm;
                } else {
                    continue;
                }
            }

            const float bx = cx + nx * halfR;
            const float by = cy - ny * halfR;
            glm::vec4 col{0.96f, 0.24f, 0.22f, 0.96f}; // Hostile red
            float bSz = 5.0f * sc;
            if (b.kind == 1)      { col = {0.26f, 0.66f, 1.0f, 0.95f};  bSz = 4.5f * sc; } // Friendly blue
            else if (b.kind == 2) { col = {0.18f, 0.96f, 0.48f, 1.0f};  bSz = 7.0f * sc; } // Extraction green
            else if (b.kind == 3) { col = {0.98f, 0.80f, 0.22f, 0.95f}; bSz = 6.0f * sc; } // Objective amber
            if (b.pulsing) {
                bSz *= (1.0f + 0.35f * std::sin(animTimeSec * 8.0f));
            }
            DrawPixelRect(bx - bSz * 0.5f, by - bSz * 0.5f, bSz, bSz, sw, sh, col);
        }
    }

    // Player center indicator (pointing UP)
    DrawPixelRect(cx - 3.0f * sc, cy - 3.0f * sc, 6.0f * sc, 6.0f * sc, sw, sh, {1.0f, 1.0f, 1.0f, 1.0f});
    DrawPixelRect(cx - 1.5f * sc, cy - 7.5f * sc, 3.0f * sc, 4.5f * sc, sw, sh, {0.35f, 0.95f, 1.0f, 1.0f});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

namespace {

struct SettingsMenuLayout {
    float sw = 1280.0f;
    float sh = 720.0f;
    float sc = 1.0f;
    float panelX = 0.0f, panelY = 0.0f, panelW = 0.0f, panelH = 0.0f;
    float rowStartY = 0.0f;
    float rowStep = 0.0f;
    float rowH = 0.0f;
    float ctrlX = 0.0f;
    float ctrlW = 0.0f;
    float btnSmallW = 0.0f;
    float actionY = 0.0f;
    float actionH = 0.0f;
    float actionW = 0.0f;
    float actionGap = 0.0f;
    float actionStartX = 0.0f;

    static SettingsMenuLayout Compute(int viewportW, int viewportH) {
        SettingsMenuLayout l{};
        l.sw = static_cast<float>(viewportW);
        l.sh = static_cast<float>(viewportH);
        l.sc = std::clamp(std::min(l.sw / 1100.0f, l.sh / 700.0f), 0.68f, 1.45f);
        l.panelW = std::min(580.0f * l.sc, l.sw - 32.0f);
        l.panelH = std::min(468.0f * l.sc, l.sh - 32.0f);
        l.panelX = (l.sw - l.panelW) * 0.5f;
        l.panelY = (l.sh - l.panelH) * 0.5f;
        l.rowStartY = l.panelY + 68.0f * l.sc;
        l.rowH = 32.0f * l.sc;
        l.rowStep = 41.0f * l.sc;
        l.ctrlW = 240.0f * l.sc;
        l.ctrlX = l.panelX + l.panelW - 22.0f * l.sc - l.ctrlW;
        l.btnSmallW = 36.0f * l.sc;
        l.actionH = 38.0f * l.sc;
        l.actionY = l.panelY + l.panelH - 22.0f * l.sc - l.actionH;
        l.actionGap = 10.0f * l.sc;
        l.actionW = (l.panelW - 44.0f * l.sc - 3.0f * l.actionGap) / 4.0f;
        l.actionStartX = l.panelX + 22.0f * l.sc;
        return l;
    }

    static bool InRect(float px, float py, float x, float y, float w, float h) {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

} // namespace

void UIRenderer::RenderSettingsMenu(int viewportW, int viewportH, const SettingsMenuState& state) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const SettingsMenuLayout l = SettingsMenuLayout::Compute(viewportW, viewportH);
    const float sc = l.sc;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // Dimmed full-screen backdrop
    DrawPixelRect(0.0f, 0.0f, l.sw, l.sh, l.sw, l.sh, {0.02f, 0.05f, 0.09f, 0.78f});

    // Tactical Settings Card with cyan perimeter + glowing L-brackets
    DrawTacticalFrame(l.panelX, l.panelY, l.panelW, l.panelH, sc, l.sw, l.sh,
                      {0.04f, 0.08f, 0.13f, 0.95f},
                      {0.26f, 0.76f, 0.96f, 0.65f},
                      {0.46f, 0.92f, 1.0f, 1.0f}, 12.0f);

    // Title
    const char* title = "SYSTEM // PAUSED SETTINGS";
    const float titleFont = 2.55f * sc;
    const float titleW = static_cast<float>(std::strlen(title)) * 6.0f * titleFont;
    DrawBitmapText(title, l.panelX + (l.panelW - titleW) * 0.5f, l.panelY + 20.0f * sc, titleFont, l.sw, l.sh, {0.92f, 0.97f, 1.0f, 1.0f});
    DrawPixelRect(l.panelX + 20.0f * sc, l.panelY + 50.0f * sc, l.panelW - 40.0f * sc, 1.5f * sc, l.sw, l.sh, {0.26f, 0.76f, 0.96f, 0.45f});

    const float lblFont = 2.0f * sc;
    const float lblX = l.panelX + 22.0f * sc;

    auto drawSliderRow = [&](int rowIdx, const char* label, const char* valText, float frac) {
        const float y = l.rowStartY + static_cast<float>(rowIdx) * l.rowStep;
        DrawPixelRect(l.panelX + 14.0f * sc, y, l.panelW - 28.0f * sc, l.rowH, l.sw, l.sh, {0.12f, 0.14f, 0.19f, 0.72f});
        DrawBitmapText(label, lblX, y + 10.0f * sc, lblFont, l.sw, l.sh, {0.88f, 0.91f, 0.96f, 1.0f});

        // [-] button
        DrawPixelRect(l.ctrlX, y + 3.0f * sc, l.btnSmallW, l.rowH - 6.0f * sc, l.sw, l.sh, {0.20f, 0.24f, 0.32f, 0.95f});
        DrawBitmapText("-", l.ctrlX + 12.0f * sc, y + 10.0f * sc, lblFont, l.sw, l.sh, {0.95f, 0.97f, 1.0f, 1.0f});

        // [+] button
        const float plusX = l.ctrlX + l.ctrlW - l.btnSmallW;
        DrawPixelRect(plusX, y + 3.0f * sc, l.btnSmallW, l.rowH - 6.0f * sc, l.sw, l.sh, {0.20f, 0.24f, 0.32f, 0.95f});
        DrawBitmapText("+", plusX + 12.0f * sc, y + 10.0f * sc, lblFont, l.sw, l.sh, {0.95f, 0.97f, 1.0f, 1.0f});

        // Progress bar + centered value text between [-] and [+]
        const float barX = l.ctrlX + l.btnSmallW + 6.0f * sc;
        const float barW = l.ctrlW - 2.0f * l.btnSmallW - 12.0f * sc;
        const float barH = l.rowH - 10.0f * sc;
        const float barY = y + 5.0f * sc;
        DrawPixelRect(barX, barY, barW, barH, l.sw, l.sh, {0.06f, 0.08f, 0.11f, 0.90f});
        DrawPixelRect(barX, barY, barW * std::clamp(frac, 0.0f, 1.0f), barH, l.sw, l.sh, {0.24f, 0.66f, 0.92f, 0.85f});
        const float valW = static_cast<float>(std::strlen(valText)) * 6.0f * lblFont;
        DrawBitmapText(valText, barX + (barW - valW) * 0.5f, y + 10.0f * sc, lblFont, l.sw, l.sh, {1.0f, 1.0f, 1.0f, 1.0f});
    };

    auto drawToggleRow = [&](int rowIdx, const char* label, const char* valText, bool active) {
        const float y = l.rowStartY + static_cast<float>(rowIdx) * l.rowStep;
        DrawPixelRect(l.panelX + 14.0f * sc, y, l.panelW - 28.0f * sc, l.rowH, l.sw, l.sh, {0.12f, 0.14f, 0.19f, 0.72f});
        DrawBitmapText(label, lblX, y + 10.0f * sc, lblFont, l.sw, l.sh, {0.88f, 0.91f, 0.96f, 1.0f});

        const glm::vec4 btnCol = active ? glm::vec4{0.18f, 0.56f, 0.34f, 0.95f} : glm::vec4{0.26f, 0.28f, 0.34f, 0.95f};
        DrawPixelRect(l.ctrlX, y + 3.0f * sc, l.ctrlW, l.rowH - 6.0f * sc, l.sw, l.sh, btnCol);
        const float valW = static_cast<float>(std::strlen(valText)) * 6.0f * lblFont;
        DrawBitmapText(valText, l.ctrlX + (l.ctrlW - valW) * 0.5f, y + 10.0f * sc, lblFont, l.sw, l.sh, {1.0f, 1.0f, 1.0f, 1.0f});
    };

    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1fX", state.sensitivity);
    drawSliderRow(0, "SENSITIVITY", buf, (state.sensitivity - 0.3f) / (2.5f - 0.3f));

    std::snprintf(buf, sizeof(buf), "%d DEG", static_cast<int>(state.baseFov + 0.5f));
    drawSliderRow(1, "FIELD OF VIEW", buf, (state.baseFov - 60.0f) / (105.0f - 60.0f));

    std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(state.masterVolume * 100.0f + 0.5f));
    drawSliderRow(2, "MASTER VOLUME", buf, state.masterVolume);

    drawToggleRow(3, "REALTIME SHADOWS", state.shadowsEnabled ? "ON" : "OFF", state.shadowsEnabled);

    std::snprintf(buf, sizeof(buf), "%d%%", static_cast<int>(state.renderScale * 100.0f + 0.5f));
    drawToggleRow(4, "RENDER SCALE", buf, state.renderScale > 0.90f);

    drawToggleRow(5, "AIM ASSIST", state.aimAssistEnabled ? "ON" : "OFF", state.aimAssistEnabled);

    const char* diffLabel = (state.difficultyIndex == 0) ? "RECRUIT" : (state.difficultyIndex == 2 ? "VETERAN" : "REGULAR");
    drawToggleRow(6, "DIFFICULTY", diffLabel, state.difficultyIndex == 2);

    // Bottom action buttons: RESUME / LOADOUT / RESTART / MAIN MENU
    DrawTacticalButton(l.actionStartX + 0.0f * (l.actionW + l.actionGap), l.actionY, l.actionW, l.actionH, sc, l.sw, l.sh, "RESUME", true, true);
    DrawTacticalButton(l.actionStartX + 1.0f * (l.actionW + l.actionGap), l.actionY, l.actionW, l.actionH, sc, l.sw, l.sh, "LOADOUT", true, false);
    DrawTacticalButton(l.actionStartX + 2.0f * (l.actionW + l.actionGap), l.actionY, l.actionW, l.actionH, sc, l.sw, l.sh, "RESTART", false, false);
    DrawTacticalButton(l.actionStartX + 3.0f * (l.actionW + l.actionGap), l.actionY, l.actionW, l.actionH, sc, l.sw, l.sh, "MENU", false, false);

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

SettingsMenuAction UIRenderer::HitTestSettingsMenu(int viewportW, int viewportH, float clickX, float clickY) {
    if (viewportW <= 0 || viewportH <= 0) return SettingsMenuAction::None;
    const SettingsMenuLayout l = SettingsMenuLayout::Compute(viewportW, viewportH);

    // Slider rows 0..2: [-] on left, [+] on right
    const SettingsMenuAction decActs[3] = {SettingsMenuAction::SensDec, SettingsMenuAction::FovDec, SettingsMenuAction::VolDec};
    const SettingsMenuAction incActs[3] = {SettingsMenuAction::SensInc, SettingsMenuAction::FovInc, SettingsMenuAction::VolInc};
    for (int r = 0; r < 3; ++r) {
        const float y = l.rowStartY + static_cast<float>(r) * l.rowStep;
        if (SettingsMenuLayout::InRect(clickX, clickY, l.ctrlX, y, l.btnSmallW + 8.0f * l.sc, l.rowH)) {
            return decActs[r];
        }
        const float plusX = l.ctrlX + l.ctrlW - l.btnSmallW - 8.0f * l.sc;
        if (SettingsMenuLayout::InRect(clickX, clickY, plusX, y, l.btnSmallW + 8.0f * l.sc, l.rowH)) {
            return incActs[r];
        }
    }

    // Toggle rows 3..6
    const SettingsMenuAction togActs[4] = {
        SettingsMenuAction::ToggleShadows,
        SettingsMenuAction::CycleRenderScale,
        SettingsMenuAction::ToggleAimAssist,
        SettingsMenuAction::CycleDifficulty
    };
    for (int r = 0; r < 4; ++r) {
        const float y = l.rowStartY + static_cast<float>(r + 3) * l.rowStep;
        if (SettingsMenuLayout::InRect(clickX, clickY, l.ctrlX, y, l.ctrlW, l.rowH)) {
            return togActs[r];
        }
    }

    // Bottom action buttons
    const SettingsMenuAction btnActs[4] = {
        SettingsMenuAction::Resume,
        SettingsMenuAction::OpenLoadout,
        SettingsMenuAction::Restart,
        SettingsMenuAction::QuitToMenu
    };
    for (int b = 0; b < 4; ++b) {
        const float x = l.actionStartX + static_cast<float>(b) * (l.actionW + l.actionGap);
        if (SettingsMenuLayout::InRect(clickX, clickY, x, l.actionY, l.actionW, l.actionH)) {
            return btnActs[b];
        }
    }
    return SettingsMenuAction::None;
}

void UIRenderer::RenderLoadoutMenu(int viewportW, int viewportH, const LoadoutMenuState& state) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.65f, 1.45f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // Full-screen tactical armory backdrop + subtle blueprint grid
    DrawPixelRect(0.0f, 0.0f, sw, sh, sw, sh, {0.02f, 0.05f, 0.09f, 0.92f});
    const float gridStep = 48.0f * sc;
    for (float gx = 0.0f; gx < sw; gx += gridStep) {
        DrawPixelRect(gx, 58.0f * sc, 1.0f, sh - 58.0f * sc, sw, sh, {0.18f, 0.56f, 0.76f, 0.06f});
    }
    for (float gy = 64.0f * sc; gy < sh; gy += gridStep) {
        DrawPixelRect(0.0f, gy, sw, 1.0f, sw, sh, {0.18f, 0.56f, 0.76f, 0.06f});
    }

    char starRight[48];
    std::snprintf(starRight, sizeof(starRight), "CAMPAIGN STARS: %d", state.playerStars);
    DrawHeaderBar(sw, sh, sc, "ARMORY // LOADOUT SELECTOR", "TACTICAL WEAPON CUSTOMIZATION", "OPERATOR_01", starRight);

    const float pad = 26.0f * sc;
    const float contentY = 82.0f * sc;
    const float contentH = sh - contentY - 32.0f * sc;
    const float leftW = std::clamp(sw * 0.25f, 240.0f * sc, 330.0f * sc);
    const float rightW = std::clamp(sw * 0.29f, 275.0f * sc, 380.0f * sc);
    const float centerX = pad + leftW + 20.0f * sc;
    const float centerW = std::max(220.0f * sc, sw - pad * 2.0f - leftW - rightW - 40.0f * sc);
    const float rightX = sw - pad - rightW;

    // 1. LEFT COLUMN: Active Weapon Selector Card (Gold-framed like Reference #3)
    DrawTacticalFrame(pad, contentY, leftW, contentH, sc, sw, sh,
                      {0.04f, 0.08f, 0.13f, 0.90f}, {0.24f, 0.70f, 0.92f, 0.55f}, {0.42f, 0.90f, 1.0f, 0.95f}, 10.0f);
    DrawBitmapText("PRIMARY WEAPON", pad + 16.0f * sc, contentY + 16.0f * sc, 1.55f * sc, sw, sh, {0.52f, 0.84f, 0.98f, 0.95f});

    const float cardX = pad + 14.0f * sc;
    const float cardY = contentY + 46.0f * sc;
    const float cardW = leftW - 28.0f * sc;
    const float cardH = 112.0f * sc;
    const glm::vec4 wBorder = state.weaponLocked
        ? glm::vec4{0.92f, 0.28f, 0.24f, 0.92f}
        : glm::vec4{0.96f, 0.76f, 0.26f, 0.96f};
    DrawTacticalFrame(cardX, cardY, cardW, cardH, sc, sw, sh,
                      {0.10f, 0.14f, 0.18f, 0.94f}, wBorder, wBorder, 10.0f);

    const char* wName = (state.weaponName && state.weaponName[0]) ? state.weaponName : "WEAPON";
    DrawBitmapText(wName, cardX + 14.0f * sc, cardY + 18.0f * sc, 2.25f * sc, sw, sh, {0.98f, 0.95f, 0.84f, 1.0f});
    if (state.weaponLocked) {
        char lockBuf[48];
        std::snprintf(lockBuf, sizeof(lockBuf), "LOCKED // REQ %d STARS", state.requiredStars);
        DrawBitmapText(lockBuf, cardX + 14.0f * sc, cardY + 52.0f * sc, 1.35f * sc, sw, sh, {0.96f, 0.40f, 0.36f, 1.0f});
    } else {
        DrawBitmapText("STATUS: EQUIPPED", cardX + 14.0f * sc, cardY + 52.0f * sc, 1.35f * sc, sw, sh, {0.34f, 0.96f, 0.62f, 1.0f});
    }

    // [< PREV] and [NEXT >] weapon buttons
    const float navY = cardY + cardH + 14.0f * sc;
    const float navH = 38.0f * sc;
    const float halfNavW = (cardW - 10.0f * sc) * 0.5f;
    DrawTacticalButton(cardX, navY, halfNavW, navH, sc, sw, sh, "< PREV", false, false);
    DrawTacticalButton(cardX + halfNavW + 10.0f * sc, navY, halfNavW, navH, sc, sw, sh, "NEXT >", false, false);

    // Back button pinned at bottom-left
    const float btnH = 44.0f * sc;
    DrawTacticalButton(cardX, contentY + contentH - btnH - 14.0f * sc, cardW, btnH, sc, sw, sh, "[ BACK ]", false, false);

    // 2. CENTER AREA: Holographic Attachment Callout Grid (4 clickable cards)
    DrawTacticalFrame(centerX, contentY, centerW, contentH, sc, sw, sh,
                      {0.03f, 0.07f, 0.12f, 0.78f}, {0.22f, 0.66f, 0.88f, 0.45f}, {0.36f, 0.86f, 0.98f, 0.85f}, 12.0f);
    DrawBitmapText("ATTACHMENT MODULES // CLICK TO CYCLE", centerX + 18.0f * sc, contentY + 16.0f * sc, 1.45f * sc, sw, sh, {0.48f, 0.84f, 0.98f, 0.92f});

    // Subtle schematic center reticle
    const float midX = centerX + centerW * 0.5f;
    const float midY = contentY + contentH * 0.52f;
    DrawPixelRect(centerX + 24.0f * sc, midY, centerW - 48.0f * sc, 1.0f, sw, sh, {0.26f, 0.78f, 0.96f, 0.22f});
    DrawPixelRect(midX, contentY + 46.0f * sc, 1.0f, contentH - 70.0f * sc, sw, sh, {0.26f, 0.78f, 0.96f, 0.22f});

    const char* slotLabels[4] = {"OPTIC // SIGHT", "MUZZLE // BARREL", "UNDERBARREL // GRIP", "MAGAZINE // AMMO"};
    const char* slotVals[4] = {
        (state.opticName  && state.opticName[0])  ? state.opticName  : "NONE",
        (state.muzzleName && state.muzzleName[0]) ? state.muzzleName : "NONE",
        (state.gripName   && state.gripName[0])   ? state.gripName   : "NONE",
        (state.magName    && state.magName[0])    ? state.magName    : "NONE"
    };
    const float slotW = (centerW - 54.0f * sc) * 0.5f;
    const float slotH = 88.0f * sc;
    const float slotStartY = contentY + 64.0f * sc;
    const float slotRowGap = 24.0f * sc;
    for (int s = 0; s < 4; ++s) {
        const int col = s % 2;
        const int row = s / 2;
        const float sx = centerX + 18.0f * sc + static_cast<float>(col) * (slotW + 18.0f * sc);
        const float sy = slotStartY + static_cast<float>(row) * (slotH + slotRowGap);
        const bool equipped = (std::strcmp(slotVals[s], "NONE") != 0);
        const glm::vec4 sBorder = equipped ? glm::vec4{0.34f, 0.88f, 1.0f, 0.92f} : glm::vec4{0.22f, 0.52f, 0.68f, 0.50f};
        DrawTacticalFrame(sx, sy, slotW, slotH, sc, sw, sh,
                          equipped ? glm::vec4{0.07f, 0.16f, 0.24f, 0.92f} : glm::vec4{0.05f, 0.09f, 0.14f, 0.86f},
                          sBorder, equipped ? glm::vec4{0.96f, 0.78f, 0.28f, 0.96f} : sBorder, 8.0f);
        DrawBitmapText(slotLabels[s], sx + 12.0f * sc, sy + 14.0f * sc, 1.25f * sc, sw, sh, {0.52f, 0.82f, 0.96f, 0.88f});
        DrawBitmapText(slotVals[s], sx + 12.0f * sc, sy + 42.0f * sc, 1.80f * sc, sw, sh,
                       equipped ? glm::vec4{1.0f, 0.94f, 0.72f, 1.0f} : glm::vec4{0.62f, 0.70f, 0.78f, 0.85f});
    }

    // 3. RIGHT COLUMN: Weapon Telemetry & Segmented Stat Bars (Reference #3)
    DrawTacticalFrame(rightX, contentY, rightW, contentH, sc, sw, sh,
                      {0.04f, 0.08f, 0.13f, 0.94f}, {0.28f, 0.78f, 0.96f, 0.65f}, {0.46f, 0.94f, 1.0f, 1.0f}, 12.0f);
    DrawBitmapText(wName, rightX + 18.0f * sc, contentY + 18.0f * sc, 2.20f * sc, sw, sh, {0.96f, 0.99f, 1.0f, 1.0f});
    DrawBitmapText("// TACTICAL BALLISTICS", rightX + 18.0f * sc, contentY + 44.0f * sc, 1.25f * sc, sw, sh, {0.48f, 0.82f, 0.96f, 0.88f});
    DrawPixelRect(rightX + 16.0f * sc, contentY + 66.0f * sc, rightW - 32.0f * sc, 1.5f * sc, sw, sh, {0.26f, 0.76f, 0.96f, 0.42f});

    auto drawStatBar = [&](int idx, const char* label, float frac, const char* valStr, const glm::vec4& col) {
        const float y = contentY + 84.0f * sc + static_cast<float>(idx) * 52.0f * sc;
        DrawBitmapText(label, rightX + 18.0f * sc, y, 1.35f * sc, sw, sh, {0.82f, 0.90f, 0.96f, 0.95f});
        const float vw = static_cast<float>(std::strlen(valStr)) * 6.0f * (1.40f * sc);
        DrawBitmapText(valStr, rightX + rightW - 18.0f * sc - vw, y, 1.40f * sc, sw, sh, {0.96f, 0.98f, 1.0f, 1.0f});
        DrawSegmentedBar(rightX + 18.0f * sc, y + 18.0f * sc, rightW - 36.0f * sc, 13.0f * sc, sc, sw, sh,
                         frac, 16, col, {0.10f, 0.16f, 0.22f, 0.85f});
    };

    char bDmg[16], bMag[16], bCtrl[16], bOpt[16];
    std::snprintf(bDmg, sizeof(bDmg), "%.0f", state.damage);
    std::snprintf(bMag, sizeof(bMag), "%d", state.magSize);
    const float ctrlScore = std::clamp(1.0f - (state.recoilPitch / 4.5f), 0.1f, 1.0f);
    std::snprintf(bCtrl, sizeof(bCtrl), "%d%%", static_cast<int>(ctrlScore * 100.0f));
    const float zoomScore = std::clamp((75.0f - state.adsFov) / 50.0f, 0.1f, 1.0f);
    std::snprintf(bOpt, sizeof(bOpt), "%.0f DEG", state.adsFov);

    drawStatBar(0, "DAMAGE",   std::clamp(state.damage / 95.0f, 0.08f, 1.0f), bDmg,  {0.96f, 0.76f, 0.26f, 0.96f});
    drawStatBar(1, "MAGAZINE", std::clamp(static_cast<float>(state.magSize) / 45.0f, 0.1f, 1.0f), bMag, {0.32f, 0.84f, 0.98f, 0.95f});
    drawStatBar(2, "CONTROL",  ctrlScore, bCtrl, {0.32f, 0.92f, 0.68f, 0.95f});
    drawStatBar(3, "OPTICS",   zoomScore, bOpt,  {0.46f, 0.80f, 1.0f, 0.95f});

    // Gold CTA: [ EQUIP & DEPLOY > ]
    DrawTacticalButton(rightX + 16.0f * sc, contentY + contentH - btnH - 14.0f * sc, rightW - 32.0f * sc, btnH,
                       sc, sw, sh, "[ EQUIP & DEPLOY > ]", true, true);

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

LoadoutMenuAction UIRenderer::HitTestLoadoutMenu(int viewportW, int viewportH, float clickX, float clickY) {
    if (viewportW <= 0 || viewportH <= 0) return LoadoutMenuAction::None;
    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.65f, 1.45f);

    const float pad = 26.0f * sc;
    const float contentY = 82.0f * sc;
    const float contentH = sh - contentY - 32.0f * sc;
    const float leftW = std::clamp(sw * 0.25f, 240.0f * sc, 330.0f * sc);
    const float rightW = std::clamp(sw * 0.29f, 275.0f * sc, 380.0f * sc);
    const float centerX = pad + leftW + 20.0f * sc;
    const float centerW = std::max(220.0f * sc, sw - pad * 2.0f - leftW - rightW - 40.0f * sc);
    const float rightX = sw - pad - rightW;

    const float cardX = pad + 14.0f * sc;
    const float cardY = contentY + 46.0f * sc;
    const float cardW = leftW - 28.0f * sc;
    const float cardH = 112.0f * sc;
    const float navY = cardY + cardH + 14.0f * sc;
    const float navH = 38.0f * sc;
    const float halfNavW = (cardW - 10.0f * sc) * 0.5f;

    if (SettingsMenuLayout::InRect(clickX, clickY, cardX, navY, halfNavW, navH)) {
        return LoadoutMenuAction::PrevWeapon;
    }
    if (SettingsMenuLayout::InRect(clickX, clickY, cardX + halfNavW + 10.0f * sc, navY, halfNavW, navH)) {
        return LoadoutMenuAction::NextWeapon;
    }

    const LoadoutMenuAction slotActs[4] = {
        LoadoutMenuAction::CycleOptic,
        LoadoutMenuAction::CycleMuzzle,
        LoadoutMenuAction::CycleGrip,
        LoadoutMenuAction::CycleMagazine
    };
    const float slotW = (centerW - 54.0f * sc) * 0.5f;
    const float slotH = 88.0f * sc;
    const float slotStartY = contentY + 64.0f * sc;
    const float slotRowGap = 24.0f * sc;
    for (int s = 0; s < 4; ++s) {
        const int col = s % 2;
        const int row = s / 2;
        const float sx = centerX + 18.0f * sc + static_cast<float>(col) * (slotW + 18.0f * sc);
        const float sy = slotStartY + static_cast<float>(row) * (slotH + slotRowGap);
        if (SettingsMenuLayout::InRect(clickX, clickY, sx, sy, slotW, slotH)) {
            return slotActs[s];
        }
    }

    const float btnH = 44.0f * sc;
    if (SettingsMenuLayout::InRect(clickX, clickY, cardX, contentY + contentH - btnH - 14.0f * sc, cardW, btnH)) {
        return LoadoutMenuAction::Back;
    }
    if (SettingsMenuLayout::InRect(clickX, clickY, rightX + 16.0f * sc, contentY + contentH - btnH - 14.0f * sc, rightW - 32.0f * sc, btnH)) {
        return LoadoutMenuAction::Deploy;
    }
    return LoadoutMenuAction::None;
}

void UIRenderer::RenderLevelSelectMenu(int viewportW, int viewportH, const LevelSelectEntry* levels, int count, int selectedIdx) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.65f, 1.45f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // Full-screen orbital command backdrop + subtle tactical grid
    DrawPixelRect(0.0f, 0.0f, sw, sh, sw, sh, {0.02f, 0.05f, 0.09f, 0.94f});
    const float gridStep = 56.0f * sc;
    for (float gx = 0.0f; gx < sw; gx += gridStep) {
        DrawPixelRect(gx, 58.0f * sc, 1.0f, sh - 58.0f * sc, sw, sh, {0.20f, 0.62f, 0.84f, 0.05f});
    }
    for (float gy = 64.0f * sc; gy < sh; gy += gridStep) {
        DrawPixelRect(0.0f, gy, sw, 1.0f, sw, sh, {0.20f, 0.62f, 0.84f, 0.05f});
    }

    int earnedStarsTotal = 0;
    int clearedCount = 0;
    const int n = std::min(std::max(0, count), 6);
    for (int i = 0; i < n; ++i) {
        if (levels) {
            earnedStarsTotal += std::clamp(levels[i].bestStars, 0, 3);
            if (levels[i].cleared) ++clearedCount;
        }
    }
    char starRight[48];
    std::snprintf(starRight, sizeof(starRight), "STARS: %d / %d", earnedStarsTotal, std::max(1, n) * 3);
    DrawHeaderBar(sw, sh, sc, "OPERATIONS // MISSION SELECTION", "TACTICAL COMMAND // CAMPAIGN MATRIX", "OPERATOR_01", starRight);

    const float pad = 26.0f * sc;
    const float contentY = 82.0f * sc;
    const float contentH = sh - contentY - 32.0f * sc;
    const float leftW = std::clamp(sw * 0.27f, 260.0f * sc, 355.0f * sc);
    const float rightW = std::clamp(sw * 0.30f, 285.0f * sc, 390.0f * sc);
    const float rightX = sw - pad - rightW;
    const int safeSel = (n > 0) ? std::clamp(selectedIdx, 0, n - 1) : 0;

    // 1. CENTER HOLOGRAPHIC ORBITAL MAP (Reference #2)
    const float mapCx = pad + leftW + (rightX - (pad + leftW)) * 0.5f;
    const float mapCy = contentY + contentH * 0.48f;
    const float mapR = std::min((rightX - (pad + leftW)) * 0.38f, contentH * 0.38f);
    if (mapR > 40.0f * sc) {
        DrawPixelRect(mapCx - mapR * 1.15f, mapCy, mapR * 2.3f, 1.0f, sw, sh, {0.28f, 0.78f, 0.96f, 0.22f});
        DrawPixelRect(mapCx, mapCy - mapR * 1.15f, 1.0f, mapR * 2.3f, sw, sh, {0.28f, 0.78f, 0.96f, 0.22f});
        for (int ring = 1; ring <= 3; ++ring) {
            const float rr = mapR * (static_cast<float>(ring) / 3.0f);
            const glm::vec4 rc = (ring == 2) ? glm::vec4{0.96f, 0.76f, 0.26f, 0.28f} : glm::vec4{0.28f, 0.78f, 0.96f, 0.28f};
            DrawPixelRect(mapCx - rr, mapCy - rr, rr * 2.0f, 1.5f * sc, sw, sh, rc);
            DrawPixelRect(mapCx - rr, mapCy + rr, rr * 2.0f, 1.5f * sc, sw, sh, rc);
            DrawPixelRect(mapCx - rr, mapCy - rr, 1.5f * sc, rr * 2.0f, sw, sh, rc);
            DrawPixelRect(mapCx + rr, mapCy - rr, 1.5f * sc, rr * 2.0f, sw, sh, rc);
        }
        // Plot each mission as a tactical sector node around the orbital ring
        for (int i = 0; i < n; ++i) {
            const float ang = -1.2f + static_cast<float>(i) * (6.28318f / static_cast<float>(std::max(1, n)));
            const float nx = mapCx + std::cos(ang) * (mapR * 0.68f);
            const float ny = mapCy + std::sin(ang) * (mapR * 0.56f);
            const bool isSel = (i == safeSel);
            const bool isClr = (levels && levels[i].cleared);
            const float nSz = isSel ? (16.0f * sc) : (10.0f * sc);
            const glm::vec4 nCol = isSel
                ? glm::vec4{0.98f, 0.78f, 0.24f, 1.0f}
                : (isClr ? glm::vec4{0.22f, 0.94f, 0.52f, 0.95f} : glm::vec4{0.34f, 0.86f, 1.0f, 0.92f});
            if (isSel) {
                DrawPixelRect(nx - nSz * 0.85f, ny - nSz * 0.85f, nSz * 1.7f, nSz * 1.7f, sw, sh, {0.98f, 0.78f, 0.24f, 0.25f});
            }
            DrawPixelRect(nx - nSz * 0.5f, ny - nSz * 0.5f, nSz, nSz, sw, sh, nCol);
            char nodeLbl[32];
            std::snprintf(nodeLbl, sizeof(nodeLbl), "SEC %02d", i + 1);
            DrawBitmapText(nodeLbl, nx + nSz * 0.7f, ny - 5.0f * sc, 1.25f * sc, sw, sh, nCol);
        }
    }

    // 2. LEFT PANEL: Sector List + Total Campaign Completion Bar
    DrawTacticalFrame(pad, contentY, leftW, contentH, sc, sw, sh,
                      {0.04f, 0.08f, 0.13f, 0.92f}, {0.24f, 0.72f, 0.94f, 0.55f}, {0.42f, 0.90f, 1.0f, 0.95f}, 10.0f);
    DrawBitmapText("DEPLOYMENT SECTORS", pad + 16.0f * sc, contentY + 14.0f * sc, 1.50f * sc, sw, sh, {0.50f, 0.84f, 0.98f, 0.92f});

    const float rowStartY = contentY + 42.0f * sc;
    const float rowH = 52.0f * sc;
    const float rowStep = 60.0f * sc;
    for (int i = 0; i < n; ++i) {
        const float y = rowStartY + static_cast<float>(i) * rowStep;
        const bool isSel = (i == safeSel);
        const bool isClr = (levels && levels[i].cleared);
        const glm::vec4 rBorder = isSel
            ? glm::vec4{0.96f, 0.76f, 0.26f, 0.95f}
            : (isClr ? glm::vec4{0.20f, 0.86f, 0.48f, 0.65f} : glm::vec4{0.24f, 0.62f, 0.82f, 0.45f});
        DrawTacticalFrame(pad + 12.0f * sc, y, leftW - 24.0f * sc, rowH, sc, sw, sh,
                          isSel ? glm::vec4{0.12f, 0.20f, 0.28f, 0.94f} : glm::vec4{0.06f, 0.10f, 0.16f, 0.86f},
                          rBorder, rBorder, 7.0f);

        char rowTitle[64];
        std::snprintf(rowTitle, sizeof(rowTitle), "SECTOR %02d: %s", i + 1, (levels && levels[i].name) ? levels[i].name : "MISSION");
        DrawBitmapText(rowTitle, pad + 24.0f * sc, y + 10.0f * sc, 1.45f * sc, sw, sh, {0.96f, 0.98f, 1.0f, 1.0f});
        DrawBitmapText(isClr ? "100% SECURED" : "ACTIVE TARGET", pad + 24.0f * sc, y + 30.0f * sc, 1.20f * sc, sw, sh,
                       isClr ? glm::vec4{0.32f, 0.96f, 0.56f, 0.95f} : glm::vec4{0.48f, 0.84f, 0.98f, 0.88f});

        // 3 Star pips on right side of row
        const int stars = (levels) ? std::clamp(levels[i].bestStars, 0, 3) : 0;
        for (int s = 0; s < 3; ++s) {
            const float sx = pad + leftW - 58.0f * sc + static_cast<float>(s) * 14.0f * sc;
            DrawPixelRect(sx, y + 29.0f * sc, 10.0f * sc, 10.0f * sc, sw, sh,
                          (s < stars) ? glm::vec4{1.0f, 0.84f, 0.20f, 1.0f} : glm::vec4{0.18f, 0.24f, 0.30f, 0.85f});
        }
    }

    // Campaign Completion Bar + Back button at bottom of Left Panel
    const float compY = contentY + contentH - 102.0f * sc;
    const float compFrac = (n > 0) ? (static_cast<float>(clearedCount) / static_cast<float>(n)) : 0.0f;
    char compBuf[48];
    std::snprintf(compBuf, sizeof(compBuf), "CAMPAIGN COMPLETION: %d%%", static_cast<int>(compFrac * 100.0f + 0.5f));
    DrawBitmapText(compBuf, pad + 16.0f * sc, compY, 1.25f * sc, sw, sh, {0.72f, 0.86f, 0.96f, 0.92f});
    DrawSegmentedBar(pad + 16.0f * sc, compY + 18.0f * sc, leftW - 32.0f * sc, 11.0f * sc, sc, sw, sh,
                     compFrac, 14, {0.32f, 0.86f, 0.98f, 0.95f}, {0.10f, 0.16f, 0.22f, 0.85f});

    const float btnH = 42.0f * sc;
    DrawTacticalButton(pad + 14.0f * sc, contentY + contentH - btnH - 14.0f * sc, leftW - 28.0f * sc, btnH, sc, sw, sh, "[ BACK ]", false, false);

    // 3. RIGHT PANEL: Gold-Bordered Selected Operation Briefing Card (Reference #2)
    DrawTacticalFrame(rightX, contentY, rightW, contentH, sc, sw, sh,
                      {0.04f, 0.08f, 0.13f, 0.95f},
                      {0.96f, 0.76f, 0.26f, 0.90f},
                      {1.0f, 0.88f, 0.44f, 1.0f}, 14.0f);

    const char* selName = (levels && n > 0 && levels[safeSel].name) ? levels[safeSel].name : "MISSION";
    const bool selCleared = (levels && n > 0 && levels[safeSel].cleared);
    char opHdr[80];
    std::snprintf(opHdr, sizeof(opHdr), "SECTOR %02d // %s", safeSel + 1, selName);
    DrawBitmapText(opHdr, rightX + 18.0f * sc, contentY + 20.0f * sc, 1.85f * sc, sw, sh, {0.98f, 0.99f, 1.0f, 1.0f});
    DrawBitmapText(selCleared ? "STATUS: SECURED // REPLAY READY" : "STATUS: ACTIVE // THREAT: HIGH",
                   rightX + 18.0f * sc, contentY + 46.0f * sc, 1.25f * sc, sw, sh,
                   selCleared ? glm::vec4{0.32f, 0.96f, 0.56f, 0.96f} : glm::vec4{0.98f, 0.48f, 0.34f, 0.96f});
    DrawPixelRect(rightX + 16.0f * sc, contentY + 68.0f * sc, rightW - 32.0f * sc, 1.5f * sc, sw, sh, {0.96f, 0.76f, 0.26f, 0.45f});

    DrawBitmapText("OBJECTIVES:", rightX + 18.0f * sc, contentY + 86.0f * sc, 1.40f * sc, sw, sh, {0.54f, 0.84f, 0.98f, 0.92f});
    DrawBitmapText("> NEUTRALIZE HOSTILE FORCES", rightX + 20.0f * sc, contentY + 112.0f * sc, 1.35f * sc, sw, sh, {0.90f, 0.95f, 0.98f, 0.95f});
    DrawBitmapText("> COMPLETE UNDER PAR TIME", rightX + 20.0f * sc, contentY + 136.0f * sc, 1.35f * sc, sw, sh, {0.90f, 0.95f, 0.98f, 0.95f});
    DrawBitmapText("> SECURE EXTRACTION POINT", rightX + 20.0f * sc, contentY + 160.0f * sc, 1.35f * sc, sw, sh, {0.90f, 0.95f, 0.98f, 0.95f});

    if (levels && n > 0 && levels[safeSel].bestTimeSec > 0.0f) {
        const int bs = static_cast<int>(levels[safeSel].bestTimeSec + 0.5f);
        char btBuf[48];
        std::snprintf(btBuf, sizeof(btBuf), "BEST TIME: %02d:%02d", bs / 60, bs % 60);
        DrawBitmapText(btBuf, rightX + 18.0f * sc, contentY + 202.0f * sc, 1.45f * sc, sw, sh, {1.0f, 0.86f, 0.32f, 0.96f});
    }

    // Gold CTA: [ LAUNCH OPERATION > ]
    DrawTacticalButton(rightX + 16.0f * sc, contentY + contentH - btnH - 14.0f * sc, rightW - 32.0f * sc, btnH,
                       sc, sw, sh, "[ LAUNCH OPERATION > ]", true, true);

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

LevelSelectHitResult UIRenderer::HitTestLevelSelectMenu(int viewportW, int viewportH, int count, float clickX, float clickY) {
    LevelSelectHitResult res{};
    if (viewportW <= 0 || viewportH <= 0) return res;
    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(std::min(sw / 1280.0f, sh / 720.0f), 0.65f, 1.45f);

    const float pad = 26.0f * sc;
    const float contentY = 82.0f * sc;
    const float contentH = sh - contentY - 32.0f * sc;
    const float leftW = std::clamp(sw * 0.27f, 260.0f * sc, 355.0f * sc);
    const float rightW = std::clamp(sw * 0.30f, 285.0f * sc, 390.0f * sc);
    const float rightX = sw - pad - rightW;

    const float rowStartY = contentY + 42.0f * sc;
    const float rowH = 52.0f * sc;
    const float rowStep = 60.0f * sc;
    const int n = std::min(std::max(0, count), 6);
    for (int i = 0; i < n; ++i) {
        const float y = rowStartY + static_cast<float>(i) * rowStep;
        if (SettingsMenuLayout::InRect(clickX, clickY, pad + 12.0f * sc, y, leftW - 24.0f * sc, rowH)) {
            res.selectedIndex = i;
            return res;
        }
    }

    const float btnH = 42.0f * sc;
    if (SettingsMenuLayout::InRect(clickX, clickY, pad + 14.0f * sc, contentY + contentH - btnH - 14.0f * sc, leftW - 28.0f * sc, btnH)) {
        res.backPressed = true;
        return res;
    }
    if (n > 0 && SettingsMenuLayout::InRect(clickX, clickY, rightX + 16.0f * sc, contentY + contentH - btnH - 14.0f * sc, rightW - 32.0f * sc, btnH)) {
        res.selectedIndex = 0;
        return res;
    }
    return res;
}

void UIRenderer::RenderMultiplayerMenu(int viewportW, int viewportH, const MultiplayerMenuState& state) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.72f, 1.35f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    DrawPixelRect(0.0f, 0.0f, sw, sh, sw, sh, {0.02f, 0.04f, 0.08f, 0.90f});
    DrawHeaderBar(sw, sh, sc, "MULTIPLAYER // NETWORK OPS", "ENET UDP CO-OP & PVP",
                  state.inSession ? "CONNECTED" : "LOBBY BROWSER", state.statusText ? state.statusText : "READY");

    const float pad = 28.0f * sc;
    const float topY = 74.0f * sc;
    const float panelH = sh - topY - 76.0f * sc;
    const float leftW = std::clamp(sw * 0.43f, 340.0f * sc, 520.0f * sc);
    const float rightX = pad + leftW + 20.0f * sc;
    const float rightW = std::max(300.0f * sc, sw - rightX - pad);

    // Left Panel: Host / Direct Join / LAN Discovery
    DrawTacticalFrame(pad, topY, leftW, panelH, sc, sw, sh,
                      {0.04f, 0.08f, 0.13f, 0.88f},
                      {0.26f, 0.74f, 0.94f, 0.58f},
                      {0.44f, 0.92f, 1.0f, 0.95f}, 10.0f);
    DrawBitmapText("SESSION CONNECT // LAN & IP", pad + 16.0f * sc, topY + 14.0f * sc, 1.55f * sc, sw, sh, {0.48f, 0.88f, 1.0f, 0.96f});

    const float btnX = pad + 16.0f * sc;
    const float btnW = leftW - 32.0f * sc;
    if (!state.inSession) {
        DrawTacticalButton(btnX, topY + 46.0f * sc, btnW, 44.0f * sc, sc, sw, sh, "[ HOST LAN / IP SERVER ]", true, true);

        // Editable Server Address (IP:PORT or playit.gg hostname:port) + JOIN button
        const float addrW = btnW * 0.68f - 4.0f * sc;
        const float joinW = btnW - addrW - 8.0f * sc;
        const float rowY = topY + 100.0f * sc;
        const glm::vec4 addrBg = state.editingDirectAddress
            ? glm::vec4{0.08f, 0.22f, 0.34f, 0.96f}
            : glm::vec4{0.05f, 0.10f, 0.16f, 0.92f};
        const glm::vec4 addrBorder = state.editingDirectAddress
            ? glm::vec4{1.0f, 0.86f, 0.32f, 1.0f}
            : glm::vec4{0.30f, 0.78f, 0.98f, 0.72f};
        DrawTacticalFrame(btnX, rowY, addrW, 42.0f * sc, sc, sw, sh, addrBg, addrBorder, addrBorder, 7.0f);
        char addrBuf[96];
        std::snprintf(addrBuf, sizeof(addrBuf), "%s%s",
                      state.directIp ? state.directIp : "127.0.0.1:27015",
                      state.editingDirectAddress ? "_" : "");
        DrawBitmapText(addrBuf, btnX + 10.0f * sc, rowY + 14.0f * sc, 1.40f * sc, sw, sh, {0.96f, 0.98f, 1.0f, 1.0f});
        DrawTacticalButton(btnX + addrW + 8.0f * sc, rowY, joinW, 42.0f * sc, sc, sw, sh, "[ JOIN ]", true, false);
        DrawBitmapText(state.editingDirectAddress ? "TYPE OR CTRL+V PASTE HOST:PORT, PRESS ENTER" : "TAP BOX TO EDIT IP:PORT (TAILSCALE / PLAYIT.GG)",
                       btnX + 2.0f * sc, rowY + 48.0f * sc, 1.15f * sc, sw, sh, {0.58f, 0.76f, 0.88f, 0.85f});
    } else {
        DrawTacticalButton(btnX, topY + 46.0f * sc, btnW, 40.0f * sc, sc, sw, sh, "[ DISCONNECT FROM SESSION ]", false, false);
        if (state.isHost) {
            char modeBuf[64];
            std::snprintf(modeBuf, sizeof(modeBuf), "MODE: %s", state.modeName ? state.modeName : "PVP: TDM");
            DrawTacticalButton(btnX, topY + 96.0f * sc, btnW, 38.0f * sc, sc, sw, sh, modeBuf, false, false);
            char scnBuf[64];
            std::snprintf(scnBuf, sizeof(scnBuf), "MAP: %s", state.sceneName ? state.sceneName : "CityBlocks");
            DrawTacticalButton(btnX, topY + 142.0f * sc, btnW, 38.0f * sc, sc, sw, sh, scnBuf, false, false);
        }
    }

    // Discovered LAN Servers List
    const float lanY = topY + 196.0f * sc;
    DrawBitmapText("DISCOVERED LAN SERVERS (AUTO-SCAN):", btnX, lanY, 1.35f * sc, sw, sh, {0.68f, 0.84f, 0.96f, 0.88f});
    if (state.lanServerCount <= 0 || !state.lanServers) {
        DrawBitmapText("SEARCHING LOCAL NETWORK ON UDP :27016...", btnX, lanY + 26.0f * sc, 1.30f * sc, sw, sh, {0.55f, 0.66f, 0.76f, 0.78f});
    } else {
        const int shown = std::min(state.lanServerCount, 4);
        for (int i = 0; i < shown; ++i) {
            const auto& srv = state.lanServers[i];
            const float rowY = lanY + 24.0f * sc + static_cast<float>(i) * 46.0f * sc;
            char srvLbl[128];
            std::snprintf(srvLbl, sizeof(srvLbl), "%s | %s (%d/%d) [%s]",
                          srv.hostName ? srv.hostName : "Host",
                          srv.sceneName ? srv.sceneName : "Map",
                          srv.playerCount, srv.maxPlayers,
                          srv.ip ? srv.ip : "LAN");
            DrawTacticalButton(btnX, rowY, btnW, 38.0f * sc, sc, sw, sh, srvLbl, false, false);
        }
    }

    // Right Panel: Lobby Roster & Launch Controls
    DrawTacticalFrame(rightX, topY, rightW, panelH, sc, sw, sh,
                      {0.04f, 0.08f, 0.13f, 0.88f},
                      {0.96f, 0.76f, 0.26f, 0.56f},
                      {1.0f, 0.86f, 0.36f, 0.96f}, 10.0f);
    DrawBitmapText("SQUAD ROSTER & MATCH BRIEFING", rightX + 16.0f * sc, topY + 14.0f * sc, 1.55f * sc, sw, sh, {1.0f, 0.86f, 0.38f, 0.98f});

    char infoBuf[128];
    std::snprintf(infoBuf, sizeof(infoBuf), "MODE: %s   |   MAP: %s",
                  state.modeName ? state.modeName : "PVP: TDM",
                  state.sceneName ? state.sceneName : "CityBlocks");
    DrawBitmapText(infoBuf, rightX + 16.0f * sc, topY + 42.0f * sc, 1.35f * sc, sw, sh, {0.82f, 0.92f, 1.0f, 0.92f});

    const float listY = topY + 74.0f * sc;
    if (state.rosterCount <= 0 || !state.roster) {
        DrawBitmapText("HOST A SERVER OR JOIN A LAN/IP MATCH TO DEPLOY.", rightX + 16.0f * sc, listY + 10.0f * sc,
                       1.35f * sc, sw, sh, {0.60f, 0.72f, 0.84f, 0.80f});
    } else {
        const int rCount = std::min(state.rosterCount, 8);
        for (int i = 0; i < rCount; ++i) {
            const auto& rp = state.roster[i];
            const float ry = listY + static_cast<float>(i) * 34.0f * sc;
            DrawPixelRect(rightX + 16.0f * sc, ry, rightW - 32.0f * sc, 28.0f * sc, sw, sh, {0.06f, 0.11f, 0.18f, 0.86f});
            char rLine[128];
            std::snprintf(rLine, sizeof(rLine), "%s%s   [%s]   %s   %dms",
                          rp.name ? rp.name : "Player",
                          rp.isHost ? " (HOST)" : "",
                          rp.teamLabel ? rp.teamLabel : "SOLO",
                          rp.ready ? "READY" : "WAITING",
                          rp.pingMs);
            const glm::vec4 tc = rp.ready ? glm::vec4{0.34f, 0.98f, 0.60f, 0.98f} : glm::vec4{0.92f, 0.96f, 1.0f, 0.92f};
            DrawBitmapText(rLine, rightX + 26.0f * sc, ry + 8.0f * sc, 1.35f * sc, sw, sh, tc);
        }
    }

    // Right panel bottom action buttons
    const float actY = topY + panelH - 58.0f * sc;
    if (state.inSession) {
        const float halfW = (rightW - 44.0f * sc) * 0.5f;
        DrawTacticalButton(rightX + 16.0f * sc, actY, halfW, 42.0f * sc, sc, sw, sh, "[ SWITCH TEAM ]", false, false);
        if (state.isHost) {
            DrawTacticalButton(rightX + 28.0f * sc + halfW, actY, halfW, 42.0f * sc, sc, sw, sh, "[ LAUNCH MATCH > ]", true, true);
        } else {
            DrawTacticalButton(rightX + 28.0f * sc + halfW, actY, halfW, 42.0f * sc, sc, sw, sh, "[ TOGGLE READY ]", true, true);
        }
    }

    // Bottom-left Back button
    DrawTacticalButton(pad, sh - 58.0f * sc, 180.0f * sc, 40.0f * sc, sc, sw, sh, "< MAIN MENU", false, false);

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

MultiplayerMenuAction UIRenderer::HitTestMultiplayerMenu(int viewportW, int viewportH, bool inSession, bool isHost, int lanCount, float clickX, float clickY) {
    if (viewportW <= 0 || viewportH <= 0) return MultiplayerMenuAction::None;
    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.72f, 1.35f);

    auto hit = [&](float x, float y, float w, float h) {
        return clickX >= x && clickX <= x + w && clickY >= y && clickY <= y + h;
    };

    const float pad = 28.0f * sc;
    const float topY = 74.0f * sc;
    const float panelH = sh - topY - 76.0f * sc;
    const float leftW = std::clamp(sw * 0.43f, 340.0f * sc, 520.0f * sc);
    const float rightX = pad + leftW + 20.0f * sc;
    const float rightW = std::max(300.0f * sc, sw - rightX - pad);
    const float btnX = pad + 16.0f * sc;
    const float btnW = leftW - 32.0f * sc;

    if (hit(pad, sh - 58.0f * sc, 180.0f * sc, 40.0f * sc)) return MultiplayerMenuAction::Back;

    if (!inSession) {
        if (hit(btnX, topY + 46.0f * sc, btnW, 44.0f * sc)) return MultiplayerMenuAction::HostLan;
        const float addrW = btnW * 0.68f - 4.0f * sc;
        const float joinW = btnW - addrW - 8.0f * sc;
        if (hit(btnX, topY + 100.0f * sc, addrW, 42.0f * sc)) return MultiplayerMenuAction::EditDirectAddress;
        if (hit(btnX + addrW + 8.0f * sc, topY + 100.0f * sc, joinW, 42.0f * sc)) return MultiplayerMenuAction::JoinDirect;
    } else {
        if (hit(btnX, topY + 46.0f * sc, btnW, 40.0f * sc)) return MultiplayerMenuAction::Disconnect;
        if (isHost) {
            if (hit(btnX, topY + 96.0f * sc, btnW, 38.0f * sc)) return MultiplayerMenuAction::CycleMode;
            if (hit(btnX, topY + 142.0f * sc, btnW, 38.0f * sc)) return MultiplayerMenuAction::CycleScene;
        }
        const float actY = topY + panelH - 58.0f * sc;
        const float halfW = (rightW - 44.0f * sc) * 0.5f;
        if (hit(rightX + 16.0f * sc, actY, halfW, 42.0f * sc)) return MultiplayerMenuAction::SwitchTeam;
        if (hit(rightX + 28.0f * sc + halfW, actY, halfW, 42.0f * sc)) {
            return isHost ? MultiplayerMenuAction::StartMatch : MultiplayerMenuAction::ToggleReady;
        }
    }

    const float lanY = topY + 196.0f * sc;
    const int shown = std::min(lanCount, 4);
    for (int i = 0; i < shown; ++i) {
        const float rowY = lanY + 24.0f * sc + static_cast<float>(i) * 46.0f * sc;
        if (hit(btnX, rowY, btnW, 38.0f * sc)) {
            return static_cast<MultiplayerMenuAction>(static_cast<uint8_t>(MultiplayerMenuAction::JoinLan0) + i);
        }
    }

    return MultiplayerMenuAction::None;
}

void UIRenderer::RenderEndScreen(int viewportW, int viewportH, const EndScreenState& state) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const SettingsMenuLayout l = SettingsMenuLayout::Compute(viewportW, viewportH);
    const float sc = l.sc;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    const glm::vec4 bgDim = state.isVictory
        ? glm::vec4{0.02f, 0.06f, 0.05f, 0.80f}
        : glm::vec4{0.10f, 0.02f, 0.02f, 0.82f};
    const glm::vec4 stripe = state.isVictory
        ? glm::vec4{0.18f, 0.90f, 0.46f, 1.0f}
        : glm::vec4{0.94f, 0.20f, 0.18f, 1.0f};

    DrawPixelRect(0.0f, 0.0f, l.sw, l.sh, l.sw, l.sh, bgDim);
    DrawTacticalFrame(l.panelX, l.panelY, l.panelW, l.panelH, sc, l.sw, l.sh,
                      {0.04f, 0.08f, 0.13f, 0.96f},
                      {stripe.r, stripe.g, stripe.b, 0.70f},
                      stripe, 14.0f);

    const char* title = state.isVictory ? "MISSION CLEARED" : "YOU DIED";
    const float titleFont = 3.8f * sc;
    const float titleW = static_cast<float>(std::strlen(title)) * 6.0f * titleFont;
    DrawBitmapText(title, l.panelX + (l.panelW - titleW) * 0.5f, l.panelY + 34.0f * sc, titleFont, l.sw, l.sh, stripe);

    const float subFont = 2.2f * sc;
    const char* lvlName = (state.levelName && state.levelName[0]) ? state.levelName : "MISSION";
    const float lvlW = static_cast<float>(std::strlen(lvlName)) * 6.0f * subFont;
    DrawBitmapText(lvlName, l.panelX + (l.panelW - lvlW) * 0.5f, l.panelY + 94.0f * sc, subFont, l.sw, l.sh, {0.92f, 0.95f, 1.0f, 1.0f});

    // Stats card + Star Rating (on Victory)
    const int totalSec = std::max(0, static_cast<int>(state.elapsedSec + 0.5f));
    char stat1[96], stat2[96];
    std::snprintf(stat1, sizeof(stat1), "HOSTILES ELIMINATED: %d   (HEADSHOTS: %d)", state.kills, state.headshots);
    std::snprintf(stat2, sizeof(stat2), "MISSION TIME: %02d:%02d", totalSec / 60, totalSec % 60);

    const float cardY = l.panelY + 132.0f * sc;
    const float cardH = state.isVictory ? (168.0f * sc) : (96.0f * sc);
    DrawPixelRect(l.panelX + 24.0f * sc, cardY, l.panelW - 48.0f * sc, cardH, l.sw, l.sh, {0.11f, 0.14f, 0.19f, 0.88f});
    const float fStat = 1.85f * sc;
    const float w1 = static_cast<float>(std::strlen(stat1)) * 6.0f * fStat;
    const float w2 = static_cast<float>(std::strlen(stat2)) * 6.0f * fStat;
    DrawBitmapText(stat1, l.panelX + (l.panelW - w1) * 0.5f, cardY + 18.0f * sc, fStat, l.sw, l.sh, {0.95f, 0.92f, 0.72f, 1.0f});
    DrawBitmapText(stat2, l.panelX + (l.panelW - w2) * 0.5f, cardY + 46.0f * sc, fStat, l.sw, l.sh, {0.72f, 0.88f, 1.0f, 1.0f});

    if (state.isVictory) {
        const float starSz = 26.0f * sc;
        const float starGap = 24.0f * sc;
        const float totalStarW = 3.0f * starSz + 2.0f * starGap;
        const float starX0 = l.panelX + (l.panelW - totalStarW) * 0.5f;
        const float starY = cardY + 78.0f * sc;
        const bool earned[3] = {state.earnedStars >= 1, state.starSpeed, state.starMarksman};
        const char* starLabels[3] = {"CLEAR", "SPEED", "SKILL"};
        for (int s = 0; s < 3; ++s) {
            const float sx = starX0 + static_cast<float>(s) * (starSz + starGap);
            const glm::vec4 sCol = earned[s]
                ? glm::vec4{1.0f, 0.84f, 0.18f, 1.0f}
                : glm::vec4{0.22f, 0.25f, 0.32f, 0.90f};
            DrawPixelRect(sx, starY, starSz, starSz, l.sw, l.sh, sCol);
            if (earned[s]) {
                DrawPixelRect(sx + 6.0f * sc, starY + 6.0f * sc, starSz - 12.0f * sc, starSz - 12.0f * sc, l.sw, l.sh, {1.0f, 0.96f, 0.72f, 0.95f});
            }
            const float lw = static_cast<float>(std::strlen(starLabels[s])) * 6.0f * (1.25f * sc);
            DrawBitmapText(starLabels[s], sx + (starSz - lw) * 0.5f, starY + starSz + 5.0f * sc, 1.25f * sc, l.sw, l.sh,
                           earned[s] ? glm::vec4{1.0f, 0.92f, 0.52f, 1.0f} : glm::vec4{0.55f, 0.60f, 0.68f, 0.85f});
        }

        if (state.unlockBanner && state.unlockBanner[0]) {
            const float ubY = cardY + 132.0f * sc;
            DrawPixelRect(l.panelX + 40.0f * sc, ubY, l.panelW - 80.0f * sc, 26.0f * sc, l.sw, l.sh, {0.10f, 0.38f, 0.22f, 0.95f});
            const float uw = static_cast<float>(std::strlen(state.unlockBanner)) * 6.0f * (1.55f * sc);
            DrawBitmapText(state.unlockBanner, l.panelX + (l.panelW - uw) * 0.5f, ubY + 7.0f * sc, 1.55f * sc, l.sw, l.sh, {0.55f, 1.0f, 0.72f, 1.0f});
        }
    }

    // 4 bottom buttons matching SettingsMenuLayout
    const float lblFont = 1.85f * sc;
    auto drawBtn = [&](int idx, const char* text, const glm::vec4& col) {
        const float x = l.actionStartX + static_cast<float>(idx) * (l.actionW + l.actionGap);
        DrawPixelRect(x, l.actionY, l.actionW, l.actionH, l.sw, l.sh, col);
        const float tw = static_cast<float>(std::strlen(text)) * 6.0f * lblFont;
        DrawBitmapText(text, x + (l.actionW - tw) * 0.5f, l.actionY + 12.0f * sc, lblFont, l.sw, l.sh, {1.0f, 1.0f, 1.0f, 1.0f});
    };

    if (state.isVictory) {
        drawBtn(0, state.hasNextLevel ? "NEXT LVL" : "REPLAY", {0.16f, 0.62f, 0.34f, 0.96f});
        drawBtn(1, "REPLAY",    {0.20f, 0.46f, 0.76f, 0.96f});
        drawBtn(2, "LEVELS",    {0.52f, 0.40f, 0.16f, 0.96f});
        drawBtn(3, "MAIN MENU", {0.42f, 0.22f, 0.24f, 0.96f});
    } else if (state.hasCheckpoint) {
        drawBtn(0, "CHECKPOINT", {0.16f, 0.62f, 0.42f, 0.96f});
        drawBtn(1, "RESTART",    {0.72f, 0.36f, 0.16f, 0.96f});
        drawBtn(2, "LEVELS",     {0.52f, 0.40f, 0.16f, 0.96f});
        drawBtn(3, "MAIN MENU",  {0.42f, 0.22f, 0.24f, 0.96f});
    } else {
        drawBtn(0, "RETRY",     {0.76f, 0.22f, 0.20f, 0.96f});
        drawBtn(1, "LOADOUT",   {0.18f, 0.46f, 0.78f, 0.96f});
        drawBtn(2, "LEVELS",    {0.52f, 0.40f, 0.16f, 0.96f});
        drawBtn(3, "MAIN MENU", {0.34f, 0.34f, 0.40f, 0.96f});
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

EndScreenAction UIRenderer::HitTestEndScreen(int viewportW, int viewportH, float clickX, float clickY) {
    if (viewportW <= 0 || viewportH <= 0) return EndScreenAction::None;
    const SettingsMenuLayout l = SettingsMenuLayout::Compute(viewportW, viewportH);
    const EndScreenAction acts[4] = {
        EndScreenAction::Primary,
        EndScreenAction::Secondary,
        EndScreenAction::LevelSelect,
        EndScreenAction::MainMenu
    };
    for (int b = 0; b < 4; ++b) {
        const float x = l.actionStartX + static_cast<float>(b) * (l.actionW + l.actionGap);
        if (SettingsMenuLayout::InRect(clickX, clickY, x, l.actionY, l.actionW, l.actionH)) {
            return acts[b];
        }
    }
    return EndScreenAction::None;
}

void UIRenderer::RenderRadioComms(int viewportW, int viewportH, const char* speaker, const char* message, float alpha) const {
    if (viewportW <= 0 || viewportH <= 0 || !message || !message[0] || alpha <= 0.01f) return;

    const UIElement* elem = m_activeHudLayout ? FindElementByBinding(*m_activeHudLayout, UIBinding::HudRadioComms) : nullptr;
    if (elem && !elem->visible) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.72f, 1.45f);
    const float uiScale = sh / 720.0f;
    const float a = std::clamp(alpha, 0.0f, 1.0f);

    const char* spk = (speaker && speaker[0]) ? speaker : "OVERWATCH";
    char header[64];
    std::snprintf(header, sizeof(header), "[RADIO // %s]", spk);

    const float hdrFont = 1.65f * sc;
    const float msgFont = elem ? (elem->fontScale * uiScale) : (1.95f * sc);
    const float hdrW = static_cast<float>(std::strlen(header)) * 6.0f * hdrFont;
    const float msgW = static_cast<float>(std::strlen(message)) * 6.0f * msgFont;
    const float padX = 20.0f * sc;
    float boxW = std::clamp(std::max(hdrW, msgW) + padX * 2.0f, 260.0f * sc, sw - 48.0f * sc);
    float boxH = 62.0f * sc;
    float boxX = (sw - boxW) * 0.5f;
    float boxY = sh - 168.0f * sc;
    glm::vec4 bgCol{0.04f, 0.08f, 0.11f, 0.84f};
    glm::vec4 accCol{0.20f, 0.88f, 0.72f, 0.96f};
    if (elem) {
        const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
        boxW = std::clamp(std::max(r.w, std::max(hdrW, msgW) + padX * 2.0f), 220.0f * sc, sw - 32.0f * sc);
        boxH = std::max(r.h, 54.0f * sc);
        boxX = r.x + (r.w - boxW) * 0.5f;
        boxY = r.y;
        bgCol = elem->bgColor;
        accCol = elem->fgColor;
    }

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // Dark tactical comms panel + cyan/green left accent bar
    DrawPixelRect(boxX, boxY, boxW, boxH, sw, sh, {bgCol.r, bgCol.g, bgCol.b, bgCol.a * a});
    DrawPixelRect(boxX, boxY, 4.0f * sc, boxH, sw, sh, {accCol.r, accCol.g, accCol.b, accCol.a * a});
    DrawPixelRect(boxX, boxY, boxW, 2.0f * sc, sw, sh, {accCol.r, accCol.g, accCol.b, 0.45f * a});

    DrawBitmapText(header, boxX + padX, boxY + 10.0f * sc, hdrFont, sw, sh, {0.36f, 0.96f, 0.78f, a});
    DrawBitmapText(message, boxX + padX, boxY + 32.0f * sc, msgFont, sw, sh, {0.95f, 0.97f, 1.0f, a});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderCheckpointToast(int viewportW, int viewportH, const char* label, float alpha) const {
    if (viewportW <= 0 || viewportH <= 0 || !label || !label[0] || alpha <= 0.01f) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.72f, 1.45f);
    const float a = std::clamp(alpha, 0.0f, 1.0f);

    const float font = 1.65f * sc;
    const float tw = static_cast<float>(std::strlen(label)) * 6.0f * font;
    const float boxW = tw + 36.0f * sc;
    const float boxH = 28.0f * sc;
    const float boxX = (sw - boxW) * 0.5f;
    const float boxY = 66.0f * sc;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    DrawPixelRect(boxX, boxY, boxW, boxH, sw, sh, {0.05f, 0.14f, 0.18f, 0.84f * a});
    DrawPixelRect(boxX, boxY, 4.0f * sc, boxH, sw, sh, {0.24f, 0.86f, 1.0f, 0.95f * a});
    DrawBitmapText(label, boxX + 18.0f * sc, boxY + 8.0f * sc, font, sw, sh, {0.72f, 0.96f, 1.0f, a});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderCompassBar(int viewportW, int viewportH, float playerX, float playerZ, float playerYawRad,
                                  const RadarBlip* blips, int count) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const UIElement* elem = m_activeHudLayout ? FindElementByBinding(*m_activeHudLayout, UIBinding::HudCompass) : nullptr;
    if (elem && !elem->visible) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.72f, 1.4f);

    float barW = 360.0f * sc;
    float barH = 22.0f * sc;
    float barX = (sw - barW) * 0.5f;
    float barY = 10.0f * sc;
    glm::vec4 bgCol{0.04f, 0.06f, 0.09f, 0.58f};
    if (elem) {
        const UIRect r = ComputeElementRect(*elem, sw, sh, m_activeHudLayout->safeArea);
        barX = r.x; barY = r.y; barW = r.w; barH = r.h;
        bgCol = elem->bgColor;
    }
    const float halfFovRad = 1.15f; // ~132 deg visible ribbon

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    // Translucent ribbon backdrop + center heading caret
    DrawPixelRect(barX, barY, barW, barH, sw, sh, bgCol);
    DrawPixelRect(barX, barY + barH - 1.5f * sc, barW, 1.5f * sc, sw, sh, {0.40f, 0.72f, 0.90f, 0.40f});
    const float cx = barX + barW * 0.5f;
    DrawPixelRect(cx - 1.5f * sc, barY - 3.0f * sc, 3.0f * sc, 5.0f * sc, sw, sh, {0.95f, 0.98f, 1.0f, 0.92f});

    auto wrapPi = [](float a) -> float {
        constexpr float kPi = 3.14159265f;
        while (a > kPi) a -= 2.0f * kPi;
        while (a < -kPi) a += 2.0f * kPi;
        return a;
    };

    // Camera forward in world XZ: yaw=0 -> -Z (North), yaw=+pi/2 -> +X (East)
    const float heading = playerYawRad;
    struct DirTick { float ang; const char* lbl; bool major; };
    constexpr float kPi = 3.14159265f;
    const DirTick ticks[8] = {
        { 0.0f,            "N",  true  },
        { kPi * 0.25f,     "NE", false },
        { kPi * 0.50f,     "E",  true  },
        { kPi * 0.75f,     "SE", false },
        { kPi,             "S",  true  },
        {-kPi * 0.75f,     "SW", false },
        {-kPi * 0.50f,     "W",  true  },
        {-kPi * 0.25f,     "NW", false }
    };

    const float fontPx = 1.45f * sc;
    for (const DirTick& dt : ticks) {
        const float rel = wrapPi(dt.ang - heading);
        if (std::fabs(rel) > halfFovRad) continue;
        const float norm = rel / halfFovRad; // [-1..1]
        const float edgeFade = std::clamp(1.0f - std::fabs(norm) * 0.85f, 0.15f, 1.0f);
        const float tx = cx + norm * (barW * 0.46f);
        const float tw = static_cast<float>(std::strlen(dt.lbl)) * 6.0f * fontPx;
        const glm::vec4 col = dt.major
            ? glm::vec4{0.92f, 0.96f, 1.0f, 0.92f * edgeFade}
            : glm::vec4{0.62f, 0.72f, 0.82f, 0.72f * edgeFade};
        DrawBitmapText(dt.lbl, tx - tw * 0.5f, barY + 6.0f * sc, fontPx, sw, sh, col);
    }

    // Project tactical blips onto compass ribbon (Extraction / Objectives / Engaged Hostiles / Allies)
    if (blips && count > 0) {
        for (int i = 0; i < count; ++i) {
            const RadarBlip& b = blips[i];
            // Only show hostiles if pulsing (engaged/firing) so compass doesn't spoil stealth
            if (b.kind == 0 && !b.pulsing) continue;
            const float dx = b.worldX - playerX;
            const float dz = b.worldZ - playerZ;
            if (dx * dx + dz * dz < 1.0f) continue;
            const float targetAng = std::atan2(dx, -dz);
            const float rel = std::clamp(wrapPi(targetAng - heading) / halfFovRad, -1.0f, 1.0f);
            const float px = cx + rel * (barW * 0.47f);
            const float sz = (b.kind == 2 || b.kind == 3) ? (7.0f * sc) : (5.5f * sc);
            glm::vec4 col{0.96f, 0.24f, 0.22f, 0.95f};
            if (b.kind == 1)      col = {0.26f, 0.68f, 1.0f, 0.88f};
            else if (b.kind == 2) col = {0.20f, 0.96f, 0.48f, 0.98f};
            else if (b.kind == 3) col = {1.0f, 0.82f, 0.22f, 0.96f};
            DrawPixelRect(px - sz * 0.5f, barY + barH - sz - 2.0f * sc, sz, sz, sw, sh, col);
        }
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderScopeOverlay(int viewportW, int viewportH, float adsAlpha) const {
    if (viewportW <= 0 || viewportH <= 0 || adsAlpha <= 0.55f) return;
    const float a = std::clamp((adsAlpha - 0.55f) / 0.35f, 0.0f, 1.0f);

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.75f, 1.5f);
    const float cx = sw * 0.5f;
    const float cy = sh * 0.5f;
    const float aperture = sh * 0.42f; // square-ish tactical scope window

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    const glm::vec4 maskCol{0.01f, 0.01f, 0.02f, 0.94f * a};
    // Outer scope housing mask (left, right, top, bottom)
    const float leftW = std::max(0.0f, cx - aperture);
    const float topH  = std::max(0.0f, cy - aperture);
    DrawPixelRect(0.0f, 0.0f, leftW, sh, sw, sh, maskCol);
    DrawPixelRect(cx + aperture, 0.0f, sw - (cx + aperture), sh, sw, sh, maskCol);
    DrawPixelRect(leftW, 0.0f, aperture * 2.0f, topH, sw, sh, maskCol);
    DrawPixelRect(leftW, cy + aperture, aperture * 2.0f, sh - (cy + aperture), sw, sh, maskCol);

    // Subtle inner lens frame border
    const float border = 3.0f * sc;
    const glm::vec4 ringCol{0.05f, 0.06f, 0.08f, 0.92f * a};
    DrawPixelRect(leftW, topH, aperture * 2.0f, border, sw, sh, ringCol);
    DrawPixelRect(leftW, cy + aperture - border, aperture * 2.0f, border, sw, sh, ringCol);
    DrawPixelRect(leftW, topH, border, aperture * 2.0f, sw, sh, ringCol);
    DrawPixelRect(cx + aperture - border, topH, border, aperture * 2.0f, sw, sh, ringCol);

    // Crisp mil-dot crosshair lines
    const float lineT = std::max(1.5f, 1.5f * sc);
    const glm::vec4 hairCol{0.02f, 0.02f, 0.03f, 0.88f * a};
    DrawPixelRect(leftW, cy - lineT * 0.5f, aperture * 2.0f, lineT, sw, sh, hairCol);
    DrawPixelRect(cx - lineT * 0.5f, topH, lineT, aperture * 2.0f, sw, sh, hairCol);

    // Mil-dot range ticks along horizontal & vertical stadia
    const float tickStep = 28.0f * sc;
    const float tickSz = 5.0f * sc;
    for (int t = 1; t <= 4; ++t) {
        const float off = static_cast<float>(t) * tickStep;
        DrawPixelRect(cx + off - 1.0f, cy - tickSz * 0.5f, 2.0f * sc, tickSz, sw, sh, hairCol);
        DrawPixelRect(cx - off - 1.0f, cy - tickSz * 0.5f, 2.0f * sc, tickSz, sw, sh, hairCol);
        DrawPixelRect(cx - tickSz * 0.5f, cy + off - 1.0f, tickSz, 2.0f * sc, sw, sh, hairCol);
        DrawPixelRect(cx - tickSz * 0.5f, cy - off - 1.0f, tickSz, 2.0f * sc, sw, sh, hairCol);
    }

    // Illuminated crimson center dot
    const float dotSz = 4.0f * sc;
    DrawPixelRect(cx - dotSz * 0.5f, cy - dotSz * 0.5f, dotSz, dotSz, sw, sh, {1.0f, 0.16f, 0.14f, 0.96f * a});

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderCutsceneOverlay(int viewportW, int viewportH, bool letterbox, const char* speaker,
                                       const char* subtitle, bool skippable, float progressFrac) const {
    if (viewportW <= 0 || viewportH <= 0) return;

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float sc = std::clamp(sh / 720.0f, 0.72f, 1.45f);
    const float barH = letterbox ? (sh * 0.12f) : (sh * 0.09f);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    if (letterbox) {
        // Cinematic 2.35:1 black letterbox bars with subtle cyan hairline border
        DrawPixelRect(0.0f, 0.0f, sw, barH, sw, sh, {0.01f, 0.02f, 0.04f, 0.96f});
        DrawPixelRect(0.0f, barH - 1.5f * sc, sw, 1.5f * sc, sw, sh, {0.26f, 0.76f, 0.96f, 0.35f});
        DrawPixelRect(0.0f, sh - barH, sw, barH, sw, sh, {0.01f, 0.02f, 0.04f, 0.96f});
        DrawPixelRect(0.0f, sh - barH, sw, 1.5f * sc, sw, sh, {0.26f, 0.76f, 0.96f, 0.35f});
    }

    // Subtle thin progress line along bottom edge
    const float prog = std::clamp(progressFrac, 0.0f, 1.0f);
    DrawPixelRect(0.0f, sh - 3.0f * sc, sw * prog, 3.0f * sc, sw, sh, {0.34f, 0.86f, 0.98f, 0.85f});

    // Centered cinematic subtitle + optional speaker label inside bottom letterbox area
    if (subtitle && subtitle[0]) {
        const float msgFont = 2.15f * sc;
        const float msgW = static_cast<float>(std::strlen(subtitle)) * 6.0f * msgFont;
        const float msgY = sh - barH * 0.52f;
        if (speaker && speaker[0]) {
            char spkHdr[64];
            std::snprintf(spkHdr, sizeof(spkHdr), "// %s", speaker);
            const float spkFont = 1.50f * sc;
            const float spkW = static_cast<float>(std::strlen(spkHdr)) * 6.0f * spkFont;
            DrawBitmapText(spkHdr, (sw - spkW) * 0.5f, msgY - 22.0f * sc, spkFont, sw, sh, {0.96f, 0.78f, 0.28f, 0.98f});
        }
        DrawBitmapText(subtitle, (sw - msgW) * 0.5f, msgY, msgFont, sw, sh, {0.96f, 0.98f, 1.0f, 1.0f});
    }

    if (skippable) {
        const char* skipTxt = "[SPACE / ESC] SKIP";
        const float sf = 1.40f * sc;
        const float swTxt = static_cast<float>(std::strlen(skipTxt)) * 6.0f * sf;
        DrawBitmapText(skipTxt, sw - 22.0f * sc - swTxt, sh - 26.0f * sc, sf, sw, sh, {0.68f, 0.84f, 0.96f, 0.80f});
    }

    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

void UIRenderer::RenderScreenFade(int viewportW, int viewportH, const glm::vec4& fadeColor) const {
    if (viewportW <= 0 || viewportH <= 0 || fadeColor.a <= 0.005f) return;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);
    DrawPixelRect(0.0f, 0.0f, static_cast<float>(viewportW), static_cast<float>(viewportH),
                  static_cast<float>(viewportW), static_cast<float>(viewportH), fadeColor);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
}

} // namespace fps::ui
