#include "Renderer/Texture.h"
#include "Renderer/GLApi.h"
#include "Core/Log.h"

#include <algorithm>
#include <cmath>

#ifndef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGB_S3TC_DXT1_EXT 0x83F0
#endif
#ifndef GL_COMPRESSED_RGBA_ASTC_4x4_KHR
#define GL_COMPRESSED_RGBA_ASTC_4x4_KHR 0x93B0
#endif

namespace fps::renderer {

Texture::~Texture() {
    Destroy();
}

Texture::Texture(Texture&& other) noexcept
    : m_id(other.m_id), m_width(other.m_width), m_height(other.m_height) {
    other.m_id = 0;
    other.m_width = 0;
    other.m_height = 0;
}

Texture& Texture::operator=(Texture&& other) noexcept {
    if (this != &other) {
        Destroy();
        m_id = other.m_id;
        m_width = other.m_width;
        m_height = other.m_height;
        other.m_id = 0;
        other.m_width = 0;
        other.m_height = 0;
    }
    return *this;
}

bool Texture::CreateRGBA8(int width, int height, const uint8_t* pixels, bool generateMipmaps) {
    Destroy();

    glGenTextures(1, &m_id);
    glBindTexture(GL_TEXTURE_2D, m_id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    if (generateMipmaps) {
        glGenerateMipmap(GL_TEXTURE_2D);
#if defined(FPS_USE_GLES3)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
#else
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
#endif
    } else {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    m_width = width;
    m_height = height;
    return m_id != 0;
}

bool Texture::CreateCompressed(const PackedTextureAsset& asset) {
    if (asset.width == 0 || asset.height == 0 || asset.data.empty()) {
        return false;
    }

    if (asset.format == TextureCompressionFormat::RGBA8) {
        return CreateRGBA8(static_cast<int>(asset.width), static_cast<int>(asset.height), asset.data.data(), true);
    }

    GLenum internalFmt = 0;
    if (asset.format == TextureCompressionFormat::BC1_DXT1 && SupportsDXT1()) {
        internalFmt = GL_COMPRESSED_RGB_S3TC_DXT1_EXT;
    } else if (asset.format == TextureCompressionFormat::ASTC_4x4 && SupportsASTC()) {
        internalFmt = GL_COMPRESSED_RGBA_ASTC_4x4_KHR;
    } else {
        return false;
    }

    Destroy();
    glGenTextures(1, &m_id);
    glBindTexture(GL_TEXTURE_2D, m_id);
    glCompressedTexImage2D(GL_TEXTURE_2D,
                           0,
                           internalFmt,
                           static_cast<GLsizei>(asset.width),
                           static_cast<GLsizei>(asset.height),
                           0,
                           static_cast<GLsizei>(asset.data.size()),
                           asset.data.data());

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    m_width = static_cast<int>(asset.width);
    m_height = static_cast<int>(asset.height);
    return m_id != 0;
}

std::vector<uint8_t> Texture::GenerateGrayboxGridPixels(int size, uint32_t baseColorRGBA, uint32_t lineColorRGBA, uint32_t subLineColorRGBA) {
    std::vector<uint8_t> pixels(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u);

    auto unpack = [](uint32_t rgba, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) {
        r = static_cast<uint8_t>((rgba >> 24) & 0xFF);
        g = static_cast<uint8_t>((rgba >> 16) & 0xFF);
        b = static_cast<uint8_t>((rgba >> 8) & 0xFF);
        a = static_cast<uint8_t>(rgba & 0xFF);
    };

    uint8_t br, bg, bb, ba;
    uint8_t lr, lg, lb, la;
    uint8_t sr, sg, sb, sa;
    unpack(baseColorRGBA, br, bg, bb, ba);
    unpack(lineColorRGBA, lr, lg, lb, la);
    unpack(subLineColorRGBA, sr, sg, sb, sa);

    const int subStep = size / 4;
    const int half = size / 2;

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const bool isBorder = (x < 3 || y < 3 || x >= size - 3 || y >= size - 3);
            const bool isSubLine = (subStep > 0) && ((x % subStep) == 0 || (y % subStep) == 0);
            const bool isCheckerAlt = ((x < half) != (y < half));

            uint8_t r = br, g = bg, b = bb, a = ba;
            if (isCheckerAlt) {
                r = static_cast<uint8_t>(r * 92 / 100);
                g = static_cast<uint8_t>(g * 92 / 100);
                b = static_cast<uint8_t>(b * 92 / 100);
            }
            if (isSubLine) {
                r = sr; g = sg; b = sb; a = sa;
            }
            if (isBorder) {
                r = lr; g = lg; b = lb; a = la;
            }

            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4u;
            pixels[idx + 0] = r;
            pixels[idx + 1] = g;
            pixels[idx + 2] = b;
            pixels[idx + 3] = a;
        }
    }
    return pixels;
}

std::vector<uint8_t> Texture::GenerateBakedLightmapPixels(int size) {
    std::vector<uint8_t> pixels(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u);
    for (int y = 0; y < size; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(std::max(size - 1, 1));
        for (int x = 0; x < size; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(std::max(size - 1, 1));
            // Subtle baked edge ambient occlusion + soft overhead warm bounce
            const float edgeX = std::min(u, 1.0f - u) * 2.0f;
            const float edgeY = std::min(v, 1.0f - v) * 2.0f;
            const float ao = 0.72f + 0.28f * std::sqrt(std::clamp(edgeX * edgeY * 2.5f, 0.0f, 1.0f));
            const float bounce = 0.88f + 0.12f * v;

            const uint8_t r = static_cast<uint8_t>(std::clamp(ao * bounce * 245.0f, 0.0f, 255.0f));
            const uint8_t g = static_cast<uint8_t>(std::clamp(ao * bounce * 240.0f, 0.0f, 255.0f));
            const uint8_t b = static_cast<uint8_t>(std::clamp(ao * bounce * 232.0f, 0.0f, 255.0f));

            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4u;
            pixels[idx + 0] = r;
            pixels[idx + 1] = g;
            pixels[idx + 2] = b;
            pixels[idx + 3] = 255;
        }
    }
    return pixels;
}

bool Texture::CreateGrayboxGrid(int size, uint32_t baseColorRGBA, uint32_t lineColorRGBA, uint32_t subLineColorRGBA) {
    const auto pixels = GenerateGrayboxGridPixels(size, baseColorRGBA, lineColorRGBA, subLineColorRGBA);
    return CreateRGBA8(size, size, pixels.data(), true);
}

bool Texture::CreateBakedLightmap(int size) {
    const auto pixels = GenerateBakedLightmapPixels(size);
    return CreateRGBA8(size, size, pixels.data(), false);
}

void Texture::Destroy() {
    if (m_id != 0) {
        glDeleteTextures(1, &m_id);
        m_id = 0;
    }
    m_width = 0;
    m_height = 0;
}

void Texture::Bind(uint32_t slot) const {
    glActiveTexture(GL_TEXTURE0 + slot);
    glBindTexture(GL_TEXTURE_2D, m_id);
}

} // namespace fps::renderer
