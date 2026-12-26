#pragma once

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace JPH {
class PhysicsSystem;
class TempAllocator;
}

namespace fps::physics {

enum class SurfaceType : uint8_t {
    Generic  = 0,
    Concrete = 1,
    Metal    = 2,
    Wood     = 3,
    Flesh    = 4
};

inline const char* GetSurfaceTypeName(SurfaceType s) {
    switch (s) {
        case SurfaceType::Concrete: return "Concrete";
        case SurfaceType::Metal:    return "Metal";
        case SurfaceType::Wood:     return "Wood";
        case SurfaceType::Flesh:    return "Flesh";
        default:                    return "Generic";
    }
}

inline SurfaceType GuessSurfaceTypeFromName(const std::string& rawName) {
    std::string s = rawName;
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (s.find("metal") != std::string::npos || s.find("iron") != std::string::npos ||
        s.find("steel") != std::string::npos || s.find("fence") != std::string::npos ||
        s.find("pipe") != std::string::npos || s.find("barrel") != std::string::npos ||
        s.find("car") != std::string::npos || s.find("container") != std::string::npos ||
        s.find("hazard") != std::string::npos) {
        return SurfaceType::Metal;
    }
    if (s.find("wood") != std::string::npos || s.find("crate") != std::string::npos ||
        s.find("plank") != std::string::npos || s.find("door") != std::string::npos ||
        s.find("tree") != std::string::npos || s.find("box") != std::string::npos) {
        return SurfaceType::Wood;
    }
    if (s.find("concrete") != std::string::npos || s.find("brick") != std::string::npos ||
        s.find("stone") != std::string::npos || s.find("road") != std::string::npos ||
        s.find("floor") != std::string::npos || s.find("wall") != std::string::npos ||
        s.find("block") != std::string::npos || s.find("building") != std::string::npos ||
        s.find("trim") != std::string::npos) {
        return SurfaceType::Concrete;
    }
    return SurfaceType::Generic;
}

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
    SurfaceType surfaceType = SurfaceType::Generic;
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
                             const glm::vec3& rotationDeg = {0.0f, 0.0f, 0.0f},
                             SurfaceType surfaceType = SurfaceType::Concrete);

    // Creates a static triangle-mesh collider (e.g. from Blender COL_ / UCX_ mesh geometry)
    uint32_t CreateStaticMeshCollider(const std::vector<glm::vec3>& positions,
                                      const std::vector<uint32_t>& indices,
                                      const glm::mat4& worldTransform,
                                      SurfaceType surfaceType = SurfaceType::Concrete);

    // Creates a box collider on the dedicated Hitbox layer (non-blocking for movement, raycast-queryable)
    uint32_t CreateHitboxBox(const glm::vec3& center,
                             const glm::vec3& size,
                             uint32_t entityId,
                             HitboxZone zone,
                             float damageMultiplier = -1.0f);

    void MoveBodyPosition(uint32_t bodyId, const glm::vec3& newPosition);
    void MoveBodyTransform(uint32_t bodyId, const glm::vec3& newPosition, const glm::quat& newRotation);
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
