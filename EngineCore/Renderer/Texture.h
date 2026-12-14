#pragma once

#include "Renderer/CompressedTexture.h"

#include <cstdint>
#include <vector>

namespace fps::renderer {

class Texture {
public:
    Texture() = default;
    ~Texture();

    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
    Texture(Texture&& other) noexcept;
    Texture& operator=(Texture&& other) noexcept;

    bool CreateRGBA8(int width, int height, const uint8_t* pixels, bool generateMipmaps = true);
    bool CreateCompressed(const PackedTextureAsset& asset);
    bool CreateGrayboxGrid(int size, uint32_t baseColorRGBA, uint32_t lineColorRGBA, uint32_t subLineColorRGBA);
    bool CreateBakedLightmap(int size);
    void Destroy();

    void Bind(uint32_t slot = 0) const;
    [[nodiscard]] uint32_t GetId() const { return m_id; }
    [[nodiscard]] int GetWidth() const { return m_width; }
    [[nodiscard]] int GetHeight() const { return m_height; }

    static std::vector<uint8_t> GenerateGrayboxGridPixels(int size, uint32_t baseColorRGBA, uint32_t lineColorRGBA, uint32_t subLineColorRGBA);
    static std::vector<uint8_t> GenerateBakedLightmapPixels(int size);

private:
    uint32_t m_id = 0;
    int m_width = 0;
    int m_height = 0;
};

} // namespace fps::renderer
