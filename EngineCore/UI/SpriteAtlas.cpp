#include "UI/SpriteAtlas.h"
#include "Assets/ModelLoader.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fps::ui {

bool LoadSpriteAtlas(const std::string& jsonPath, SpriteAtlas& outAtlas, bool loadGpuTexture) {
    std::ifstream is(jsonPath);
    if (!is.is_open()) {
        return false;
    }

    nlohmann::json root;
    try {
        is >> root;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("SpriteAtlas JSON parse error in %s: %s", jsonPath.c_str(), e.what());
        return false;
    }

    if (!root.contains("frames") || !root["frames"].is_object()) {
        return false;
    }

    SpriteAtlas atlas;
    atlas.jsonPath = jsonPath;

    const std::filesystem::path baseDir = std::filesystem::path(jsonPath).parent_path();
    std::string imageRel = "texture.png";
    int texW = 2048;
    int texH = 2048;

    if (root.contains("meta") && root["meta"].is_object()) {
        const auto& meta = root["meta"];
        imageRel = meta.value("image", imageRel);
        if (meta.contains("size") && meta["size"].is_object()) {
            texW = meta["size"].value("w", texW);
            texH = meta["size"].value("h", texH);
        }
    }

    atlas.texWidth = std::max(texW, 1);
    atlas.texHeight = std::max(texH, 1);
    atlas.imagePath = (baseDir / imageRel).generic_string();

    const float invW = 1.0f / static_cast<float>(atlas.texWidth);
    const float invH = 1.0f / static_cast<float>(atlas.texHeight);

    for (auto it = root["frames"].begin(); it != root["frames"].end(); ++it) {
        if (!it.value().is_object() || !it.value().contains("frame")) continue;
        const auto& fr = it.value()["frame"];
        const int fx = fr.value("x", 0);
        const int fy = fr.value("y", 0);
        const int fw = fr.value("w", 1);
        const int fh = fr.value("h", 1);
        const bool rotated = it.value().value("rotated", false);

        const int uvSpanW = rotated ? fh : fw;
        const int uvSpanH = rotated ? fw : fh;

        SpriteFrame sf;
        sf.name = it.key();
        sf.pixelW = fw;
        sf.pixelH = fh;
        sf.rotated = rotated;
        sf.uvMin = {static_cast<float>(fx) * invW, static_cast<float>(fy) * invH};
        sf.uvMax = {static_cast<float>(fx + uvSpanW) * invW, static_cast<float>(fy + uvSpanH) * invH};
        atlas.frames.push_back(std::move(sf));
    }

    std::sort(atlas.frames.begin(), atlas.frames.end(), [](const SpriteFrame& a, const SpriteFrame& b) {
        return a.name < b.name;
    });

    if (loadGpuTexture) {
        atlas.textureLoaded = assets::LoadTextureFromFile(atlas.imagePath, atlas.texture);
    }

    FPS_LOG_INFO("Loaded SpriteAtlas '%s': %zu frames (%s)", jsonPath.c_str(), atlas.frames.size(), atlas.imagePath.c_str());
    outAtlas = std::move(atlas);
    return !outAtlas.frames.empty();
}

} // namespace fps::ui
