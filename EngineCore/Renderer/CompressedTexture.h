#pragma once

#include <cstdint>
#include <vector>

namespace fps::renderer {

enum class TextureCompressionFormat : uint8_t {
    RGBA8    = 0,
    BC1_DXT1 = 1, // PC compressed (GL_COMPRESSED_RGB_S3TC_DXT1_EXT)
    ASTC_4x4 = 2  // Mobile compressed (GL_COMPRESSED_RGBA_ASTC_4x4_KHR)
};

struct PackedTextureAsset {
    uint32_t width = 0;
    uint32_t height = 0;
    TextureCompressionFormat format = TextureCompressionFormat::RGBA8;
    std::vector<uint8_t> data;
};

// Encodes RGBA8 pixels (width & height multiples of 4) to PC BC1/DXT1 (8 bytes per 4x4 block)
PackedTextureAsset CompressToBC1(int width, int height, const uint8_t* rgba);

// Encodes RGBA8 pixels (width & height multiples of 4) to Mobile ASTC 4x4 LDR (16 bytes per 4x4 block)
PackedTextureAsset CompressToASTC4x4(int width, int height, const uint8_t* rgba);

// Runtime GL extension queries
bool SupportsDXT1();
bool SupportsASTC();

} // namespace fps::renderer
