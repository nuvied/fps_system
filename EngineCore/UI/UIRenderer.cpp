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

    const float sw = static_cast<float>(viewportW);
    const float sh = static_cast<float>(viewportH);
    const float uiScale = sh / 720.0f;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    m_shader.Bind();
    glBindVertexArray(m_vao);

    char dynBuf[64];

    for (const UIElement& elem : layout.elements) {
        if (!elem.visible) continue;
        if (elem.mobileOnly && !ctx.showMobileWidgets) continue;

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
                if (elem.binding == UIBinding::TouchAds && ctx.touchHud->adsDown) bg.a = std::min(0.8f, bg.a + 0.30f);
                if (elem.binding == UIBinding::TouchAutoFire && ctx.touchHud->autoFireEnabled) bg = {0.25f, 0.88f, 0.45f, 0.55f};
            }
            if (imgTex) {
                DrawElementSprite(elem, r, uiScale, sw, sh, *imgTex, bg, elem.fillMode, elem.fillAmount);
            } else {
                DrawPixelRect(r.x, r.y, r.w, r.h, sw, sh, bg);
            }
            if (!elem.text.empty()) {
                const float textW = static_cast<float>(elem.text.size()) * 6.5f * elem.fontScale * uiScale;
                const float textH = 8.0f * elem.fontScale * uiScale;
                DrawBitmapText(elem.text.c_str(),
                         r.x + (r.w - textW) * 0.5f,
                         r.y + (r.h - textH) * 0.5f,
                         elem.fontScale * uiScale,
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
    const float panelW = 330.0f * sc;
    const float panelH = padY * 2.0f + lineH * 8.0f;

    // Translucent dark telemetry card + cyan accent bar
    DrawPixelRect(panelX, panelY, panelW, panelH, sw, sh, {0.04f, 0.06f, 0.09f, 0.82f});
    DrawPixelRect(panelX, panelY, panelW, 3.0f * sc, sw, sh, {0.22f, 0.88f, 0.96f, 0.95f});

    const float textX = panelX + padX;
    float y = panelY + padY;
    const float fontSc = 1.65f * sc;

    char line[128];
    const uint32_t totalDraws = stats.shadowDrawCalls + stats.worldDrawCalls + stats.viewmodelDrawCalls;
    const glm::vec4 fpsCol = (stats.fps >= 55.0f)
        ? glm::vec4{0.32f, 0.95f, 0.55f, 1.0f}
        : ((stats.fps >= 30.0f) ? glm::vec4{0.98f, 0.80f, 0.25f, 1.0f} : glm::vec4{0.98f, 0.30f, 0.28f, 1.0f});

    DrawBitmapText("PROFILER F3", textX, y, fontSc, sw, sh, {0.22f, 0.88f, 0.96f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "FPS: %.1f  FRAME: %.2f MS", stats.fps, stats.frameMs);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, fpsCol);
    y += lineH;

    std::snprintf(line, sizeof(line), "DRAWS: %u  W:%u S:%u VM:%u",
                  totalDraws, stats.worldDrawCalls, stats.shadowDrawCalls, stats.viewmodelDrawCalls);
    DrawBitmapText(line, textX, y, fontSc, sw, sh, {0.92f, 0.95f, 0.98f, 1.0f});
    y += lineH;

    std::snprintf(line, sizeof(line), "CULL: %u / %u  PCF:%s",
                  stats.culledWorld, stats.submittedWorld, stats.shadowsEnabled ? "ON" : "OFF");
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
