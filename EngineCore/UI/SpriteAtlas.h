#pragma once

#include "Renderer/Texture.h"

#include <glm/vec2.hpp>
#include <string>
#include <vector>

namespace fps::ui {

struct SpriteFrame {
    std::string name;
    glm::vec2 uvMin{0.0f, 0.0f};
    glm::vec2 uvMax{1.0f, 1.0f};
    int pixelW = 64;
    int pixelH = 64;
    bool rotated = false;
};

struct SpriteAtlas {
    std::string jsonPath;
    std::string imagePath;
    int texWidth = 0;
    int texHeight = 0;
    std::vector<SpriteFrame> frames;
    renderer::Texture texture;
    bool textureLoaded = false;

    void Destroy() {
        texture.Destroy();
        textureLoaded = false;
        frames.clear();
    }
};

// Loads Free Texture Packer / TexturePacker JSON hash sprite sheets (e.g. texture-0.json + texture-0.png)
bool LoadSpriteAtlas(const std::string& jsonPath, SpriteAtlas& outAtlas, bool loadGpuTexture = true);

} // namespace fps::ui
