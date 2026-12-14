#pragma once

#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"
#include "Scene/LevelData.h"

#include <glm/vec3.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fps::renderer {
class ForwardRenderer;
}

namespace fps::scene {

struct PickupNode {
    uint32_t entityId = 0;
    glm::vec3 position{0.0f};
    bool available = true;
    float respawnTimer = 0.0f;
    float animPhase = 0.0f;
};

struct TriggerZone {
    uint32_t entityId = 0;
    std::string name;
    std::string targetSceneName;
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{1.0f};
    bool triggeredOnce = false;
    bool playerInside = false;
};

struct GameplayStepEvents {
    bool pickedUpSupply = false;
    bool enteredTrigger = false;
    const char* triggeredName = nullptr;
    const char* targetSceneName = nullptr;
};

class GameplaySystem {
public:
    bool InitializeResources();
    void DestroyResources();

    void BuildFromLevel(const LevelData& level);
    void Reset();

    GameplayStepEvents FixedUpdate(float fixedDt, const glm::vec3& playerPos);
    void SubmitDraws(renderer::ForwardRenderer& renderer) const;

private:
    renderer::Mesh m_crateMesh;
    renderer::Texture m_crateTex;

    std::vector<PickupNode> m_pickups;
    std::vector<TriggerZone> m_triggers;
};

} // namespace fps::scene
