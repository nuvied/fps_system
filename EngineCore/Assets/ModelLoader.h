#pragma once

#include "Assets/ModelData.h"

#include <string>

namespace fps::renderer {
class Texture;
}

namespace fps::assets {

// Unified model loader supporting .gltf, .glb (via cgltf) and .fbx (via ufbx) with skeletons & animations
bool LoadModelFromFile(const std::string& path, ModelAsset& outModel);

// Loads PNG/JPG/BMP/TGA texture from disk or memory into an EngineCore Texture (via stb_image)
bool LoadTextureFromFile(const std::string& path, renderer::Texture& outTexture);
bool LoadTextureFromMemory(const uint8_t* bytes, size_t byteSize, renderer::Texture& outTexture);

} // namespace fps::assets
