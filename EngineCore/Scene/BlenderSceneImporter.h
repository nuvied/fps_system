#pragma once

#include "Scene/LevelData.h"

#include <string>

namespace fps::scene {

class ModelManager;

struct BlenderImportOptions {
    bool extractMaterials = true;       // Extract all mesh materials to Assets/Materials/<modelStem>/
    bool autoCollideVisuals = false;    // If true, visual LOD0/non-LOD meshes also get MeshTriangles collider when no COL_ nodes exist
    bool replaceExistingImport = true;  // Non-destructive re-import: replaces previous children of <ModelStem>_BlenderImport
    float lod0MaxDist = 30.0f;          // Camera distance to switch LOD0 -> LOD1
    float lod1MaxDist = 75.0f;          // Camera distance to switch LOD1 -> LOD2
};

struct BlenderImportReport {
    bool success = false;
    uint32_t rootEntityId = 0;
    int visualMeshes = 0;
    int lodMeshes = 0;
    int colliders = 0;
    int triggers = 0;
    int spawns = 0;
    int coverNodes = 0;
    int pickups = 0;
    int extractedMaterials = 0;
};

// Imports or Re-Imports a Blender-exported .gltf / .glb / .fbx scene into LevelData using naming conventions:
//   COL_* / *_COL / UCX_* -> Invisible Jolt MeshTriangles collider
//   UBX_*                 -> Invisible Jolt Box collider
//   TRG_<SceneName>       -> TriggerVolume (with targetSceneName)
//   SPAWN_PLAYER*         -> PlayerSpawn
//   SPAWN_ENEMY*          -> EnemySpawn
//   COVER_*               -> CoverNode
//   PICKUP_AMMO*          -> AmmoPickup
//   *_LOD0 / _LOD1 / _LOD2 -> Distance-switched LOD meshes
BlenderImportReport ImportBlenderScene(LevelData& level,
                                       ModelManager& models,
                                       const std::string& modelRelPath,
                                       const std::string& textureSearchDir,
                                       const std::string& assetsRoot,
                                       const BlenderImportOptions& options = {});

} // namespace fps::scene
