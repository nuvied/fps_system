#include "Renderer/CompressedTexture.h"
#include "Renderer/GLApi.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fps::renderer {

namespace {

uint16_t PackRGB565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

void UnpackRGB565(uint16_t c, int& r, int& g, int& b) {
    r = ((c >> 11) & 31) * 255 / 31;
    g = ((c >> 5) & 63) * 255 / 63;
    b = (c & 31) * 255 / 31;
}

bool HasGLExtension(const char* target) {
    GLint numExt = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &numExt);
    for (GLint i = 0; i < numExt; ++i) {
        const char* ext = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
        if (ext && std::strcmp(ext, target) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

PackedTextureAsset CompressToBC1(int width, int height, const uint8_t* rgba) {
    PackedTextureAsset out;
    out.width = static_cast<uint32_t>(width);
    out.height = static_cast<uint32_t>(height);
    out.format = TextureCompressionFormat::BC1_DXT1;

    const int blocksX = (width + 3) / 4;
    const int blocksY = (height + 3) / 4;
    out.data.resize(static_cast<size_t>(blocksX) * static_cast<size_t>(blocksY) * 8u);

    size_t dstOffset = 0;
    for (int by = 0; by < blocksY; ++by) {
        for (int bx = 0; bx < blocksX; ++bx) {
            uint8_t minR = 255, minG = 255, minB = 255;
            uint8_t maxR = 0, maxG = 0, maxB = 0;

            uint8_t blockRgb[16][3];
            for (int py = 0; py < 4; ++py) {
                const int sy = std::min(by * 4 + py, height - 1);
                for (int px = 0; px < 4; ++px) {
                    const int sx = std::min(bx * 4 + px, width - 1);
                    const size_t idx = (static_cast<size_t>(sy) * static_cast<size_t>(width) + static_cast<size_t>(sx)) * 4u;
                    const uint8_t r = rgba[idx + 0];
                    const uint8_t g = rgba[idx + 1];
                    const uint8_t b = rgba[idx + 2];
                    blockRgb[py * 4 + px][0] = r;
                    blockRgb[py * 4 + px][1] = g;
                    blockRgb[py * 4 + px][2] = b;

                    minR = std::min(minR, r); minG = std::min(minG, g); minB = std::min(minB, b);
                    maxR = std::max(maxR, r); maxG = std::max(maxG, g); maxB = std::max(maxB, b);
                }
            }

            uint16_t c0 = PackRGB565(maxR, maxG, maxB);
            uint16_t c1 = PackRGB565(minR, minG, minB);
            if (c0 < c1) {
                std::swap(c0, c1);
            }

            int pal[4][3];
            UnpackRGB565(c0, pal[0][0], pal[0][1], pal[0][2]);
            UnpackRGB565(c1, pal[1][0], pal[1][1], pal[1][2]);
            for (int ch = 0; ch < 3; ++ch) {
                pal[2][ch] = (2 * pal[0][ch] + pal[1][ch]) / 3;
                pal[3][ch] = (pal[0][ch] + 2 * pal[1][ch]) / 3;
            }

            uint32_t indices = 0;
            for (int i = 0; i < 16; ++i) {
                int bestIdx = 0;
                int bestErr = 1 << 30;
                for (int p = 0; p < 4; ++p) {
                    const int dr = static_cast<int>(blockRgb[i][0]) - pal[p][0];
                    const int dg = static_cast<int>(blockRgb[i][1]) - pal[p][1];
                    const int db = static_cast<int>(blockRgb[i][2]) - pal[p][2];
                    const int err = dr * dr + dg * dg + db * db;
                    if (err < bestErr) {
                        bestErr = err;
                        bestIdx = p;
                    }
                }
                indices |= (static_cast<uint32_t>(bestIdx) << (2 * i));
            }

            out.data[dstOffset + 0] = static_cast<uint8_t>(c0 & 0xFF);
            out.data[dstOffset + 1] = static_cast<uint8_t>((c0 >> 8) & 0xFF);
            out.data[dstOffset + 2] = static_cast<uint8_t>(c1 & 0xFF);
            out.data[dstOffset + 3] = static_cast<uint8_t>((c1 >> 8) & 0xFF);
            out.data[dstOffset + 4] = static_cast<uint8_t>(indices & 0xFF);
            out.data[dstOffset + 5] = static_cast<uint8_t>((indices >> 8) & 0xFF);
            out.data[dstOffset + 6] = static_cast<uint8_t>((indices >> 16) & 0xFF);
            out.data[dstOffset + 7] = static_cast<uint8_t>((indices >> 24) & 0xFF);
            dstOffset += 8;
        }
    }

    return out;
}

PackedTextureAsset CompressToASTC4x4(int width, int height, const uint8_t* rgba) {
    PackedTextureAsset out;
    out.width = static_cast<uint32_t>(width);
    out.height = static_cast<uint32_t>(height);
    out.format = TextureCompressionFormat::ASTC_4x4;

    const int blocksX = (width + 3) / 4;
    const int blocksY = (height + 3) / 4;
    out.data.resize(static_cast<size_t>(blocksX) * static_cast<size_t>(blocksY) * 16u);

    // Encode each 4x4 block as a valid ASTC LDR Void-Extent constant-color block (16 bytes)
    size_t dstOffset = 0;
    for (int by = 0; by < blocksY; ++by) {
        for (int bx = 0; bx < blocksX; ++bx) {
            uint32_t sumR = 0, sumG = 0, sumB = 0, sumA = 0;
            for (int py = 0; py < 4; ++py) {
                const int sy = std::min(by * 4 + py, height - 1);
                for (int px = 0; px < 4; ++px) {
                    const int sx = std::min(bx * 4 + px, width - 1);
                    const size_t idx = (static_cast<size_t>(sy) * static_cast<size_t>(width) + static_cast<size_t>(sx)) * 4u;
                    sumR += rgba[idx + 0];
                    sumG += rgba[idx + 1];
                    sumB += rgba[idx + 2];
                    sumA += rgba[idx + 3];
                }
            }

            const uint16_t r16 = static_cast<uint16_t>((sumR / 16u) * 257u);
            const uint16_t g16 = static_cast<uint16_t>((sumG / 16u) * 257u);
            const uint16_t b16 = static_cast<uint16_t>((sumB / 16u) * 257u);
            const uint16_t a16 = static_cast<uint16_t>((sumA / 16u) * 257u);

            // ASTC 2D LDR void-extent header (bits 0..8 = 0x1FC, bits 9..63 = 1s)
            uint8_t* blk = out.data.data() + dstOffset;
            blk[0] = 0xFC;
            blk[1] = 0xFD;
            blk[2] = 0xFF;
            blk[3] = 0xFF;
            blk[4] = 0xFF;
            blk[5] = 0xFF;
            blk[6] = 0xFF;
            blk[7] = 0xFF;
            blk[8]  = static_cast<uint8_t>(r16 & 0xFF);
            blk[9]  = static_cast<uint8_t>((r16 >> 8) & 0xFF);
            blk[10] = static_cast<uint8_t>(g16 & 0xFF);
            blk[11] = static_cast<uint8_t>((g16 >> 8) & 0xFF);
            blk[12] = static_cast<uint8_t>(b16 & 0xFF);
            blk[13] = static_cast<uint8_t>((b16 >> 8) & 0xFF);
            blk[14] = static_cast<uint8_t>(a16 & 0xFF);
            blk[15] = static_cast<uint8_t>((a16 >> 8) & 0xFF);
            dstOffset += 16;
        }
    }

    return out;
}

bool SupportsDXT1() {
    return HasGLExtension("GL_EXT_texture_compression_s3tc") ||
           HasGLExtension("GL_EXT_texture_compression_dxt1");
}

bool SupportsASTC() {
    return HasGLExtension("GL_KHR_texture_compression_astc_ldr");
}

} // namespace fps::renderer
