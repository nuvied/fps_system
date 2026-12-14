#pragma once

#include <cstdint>

namespace fps::renderer {

class Framebuffer {
public:
    Framebuffer() = default;
    ~Framebuffer();

    Framebuffer(const Framebuffer&) = delete;
    Framebuffer& operator=(const Framebuffer&) = delete;

    bool Resize(int width, int height);
    void Destroy();

    void Bind() const;
    static void Unbind();

    [[nodiscard]] uint32_t GetColorTextureId() const { return m_colorTex; }
    [[nodiscard]] int GetWidth() const { return m_width; }
    [[nodiscard]] int GetHeight() const { return m_height; }
    [[nodiscard]] bool IsValid() const { return m_fbo != 0; }

private:
    uint32_t m_fbo = 0;
    uint32_t m_colorTex = 0;
    uint32_t m_depthRbo = 0;
    int m_width = 0;
    int m_height = 0;
};

} // namespace fps::renderer
