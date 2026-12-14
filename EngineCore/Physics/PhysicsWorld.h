#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace JPH {
class PhysicsSystem;
class TempAllocator;
}

namespace fps::physics {

enum class HitboxZone : uint8_t {
    None  = 0,
    Head  = 1,
    Torso = 2,
    Limb  = 3
};

inline float GetDefaultZoneMultiplier(HitboxZone zone) {
    switch (zone) {
        case HitboxZone::Head:  return 2.0f;
        case HitboxZone::Torso: return 1.0f;
        case HitboxZone::Limb:  return 0.75f;
        default:                return 1.0f;
    }
}

inline const char* GetHitboxZoneName(HitboxZone zone) {
    switch (zone) {
        case HitboxZone::Head:  return "Head";
        case HitboxZone::Torso: return "Torso";
        case HitboxZone::Limb:  return "Limb";
        default:                return "World";
    }
}

struct RaycastHit {
    bool hit = false;
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float distance = 0.0f;
    uint32_t bodyId = 0;

    bool isHitbox = false;
    uint32_t entityId = 0;
    HitboxZone zone = HitboxZone::None;
    float damageMultiplier = 1.0f;
};

class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    bool Initialize();
    void Shutdown();

    void Step(float fixedDt);
    void OptimizeBroadPhase();

    // Creates a static box collider centered at `center` with Euler rotation (degrees) and full dimensions `size`
    uint32_t CreateStaticBox(const glm::vec3& center,
                             const glm::vec3& size,
                             const glm::vec3& rotationDeg = {0.0f, 0.0f, 0.0f});

    // Creates a static triangle-mesh collider (e.g. from Blender COL_ / UCX_ mesh geometry)
    uint32_t CreateStaticMeshCollider(const std::vector<glm::vec3>& positions,
                                      const std::vector<uint32_t>& indices,
                                      const glm::mat4& worldTransform);

    // Creates a box collider on the dedicated Hitbox layer (non-blocking for movement, raycast-queryable)
    uint32_t CreateHitboxBox(const glm::vec3& center,
                             const glm::vec3& size,
                             uint32_t entityId,
                             HitboxZone zone,
                             float damageMultiplier = -1.0f);

    void MoveBodyPosition(uint32_t bodyId, const glm::vec3& newPosition);
    void SetBodyEnabled(uint32_t bodyId, bool enabled);

    // Raycasts against StaticWorld (and Hitbox layer when includeHitboxes is true)
    [[nodiscard]] RaycastHit Raycast(const glm::vec3& origin,
                                     const glm::vec3& direction,
                                     float maxDistance,
                                     bool includeHitboxes = true) const;

    [[nodiscard]] JPH::PhysicsSystem* GetJoltSystem();
    [[nodiscard]] JPH::TempAllocator* GetTempAllocator();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace fps::physics
