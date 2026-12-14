#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>

#include "Physics/PhysicsWorld.h"
#include "Physics/PhysicsLayers.h"
#include "Core/Log.h"

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <algorithm>
#include <cstdarg>
#include <thread>
#include <unordered_map>

namespace fps::physics {

namespace {

void JoltTraceImpl(const char* inFmt, ...) {
    va_list args;
    va_start(args, inFmt);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), inFmt, args);
    va_end(args);
    FPS_LOG_INFO("[Jolt] %s", buf);
}

#ifdef JPH_ENABLE_ASSERTS
bool JoltAssertFailedImpl(const char* inExpression, const char* inMessage, const char* inFile, JPH::uint inLine) {
    FPS_LOG_ERROR("[Jolt Assert] %s:%u: (%s) %s", inFile, inLine, inExpression, inMessage ? inMessage : "");
    return true;
}
#endif

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override {
        switch (inObject1) {
            case ObjectLayers::kStaticWorld:
                return inObject2 == ObjectLayers::kDynamic || inObject2 == ObjectLayers::kPlayer;
            case ObjectLayers::kDynamic:
                return inObject2 != ObjectLayers::kHitbox;
            case ObjectLayers::kPlayer:
                return inObject2 == ObjectLayers::kStaticWorld || inObject2 == ObjectLayers::kDynamic;
            case ObjectLayers::kHitbox:
                return false; // Hitboxes are queried via dedicated raycasts/sweeps, not physical collisions
            default:
                return false;
        }
    }
};

class BroadPhaseLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    BroadPhaseLayerInterfaceImpl() {
        m_objectToBroadPhase[ObjectLayers::kStaticWorld] = JPH::BroadPhaseLayer(BroadPhaseLayers::kNonMoving);
        m_objectToBroadPhase[ObjectLayers::kDynamic]     = JPH::BroadPhaseLayer(BroadPhaseLayers::kMoving);
        m_objectToBroadPhase[ObjectLayers::kPlayer]      = JPH::BroadPhaseLayer(BroadPhaseLayers::kMoving);
        m_objectToBroadPhase[ObjectLayers::kHitbox]      = JPH::BroadPhaseLayer(BroadPhaseLayers::kHitbox);
    }

    JPH::uint GetNumBroadPhaseLayers() const override {
        return BroadPhaseLayers::kNumLayers;
    }

    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override {
        return m_objectToBroadPhase[inLayer];
    }

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override {
        switch (static_cast<JPH::BroadPhaseLayer::Type>(inLayer)) {
            case BroadPhaseLayers::kNonMoving: return "NON_MOVING";
            case BroadPhaseLayers::kMoving:    return "MOVING";
            case BroadPhaseLayers::kHitbox:    return "HITBOX";
            default:                           return "UNKNOWN";
        }
    }
#endif

private:
    JPH::BroadPhaseLayer m_objectToBroadPhase[ObjectLayers::kNumLayers];
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override {
        const auto bp = static_cast<uint8_t>(inLayer2.GetValue());
        switch (inLayer1) {
            case ObjectLayers::kStaticWorld:
                return bp == BroadPhaseLayers::kMoving;
            case ObjectLayers::kDynamic:
                return bp == BroadPhaseLayers::kNonMoving || bp == BroadPhaseLayers::kMoving;
            case ObjectLayers::kPlayer:
                return bp == BroadPhaseLayers::kNonMoving || bp == BroadPhaseLayers::kMoving;
            case ObjectLayers::kHitbox:
                return false;
            default:
                return false;
        }
    }
};

class ShootBroadPhaseFilter final : public JPH::BroadPhaseLayerFilter {
public:
    explicit ShootBroadPhaseFilter(bool includeHitboxes) : m_includeHitboxes(includeHitboxes) {}

    bool ShouldCollide(JPH::BroadPhaseLayer inLayer) const override {
        const auto bp = static_cast<uint8_t>(inLayer.GetValue());
        if (bp == BroadPhaseLayers::kNonMoving) return true;
        if (m_includeHitboxes && bp == BroadPhaseLayers::kHitbox) return true;
        return false;
    }

private:
    bool m_includeHitboxes = true;
};

class ShootObjectLayerFilter final : public JPH::ObjectLayerFilter {
public:
    explicit ShootObjectLayerFilter(bool includeHitboxes) : m_includeHitboxes(includeHitboxes) {}

    bool ShouldCollide(JPH::ObjectLayer inLayer) const override {
        if (inLayer == ObjectLayers::kStaticWorld) return true;
        if (m_includeHitboxes && inLayer == ObjectLayers::kHitbox) return true;
        return false;
    }

private:
    bool m_includeHitboxes = true;
};

struct HitboxRecord {
    uint32_t entityId = 0;
    HitboxZone zone = HitboxZone::Torso;
    float damageMultiplier = 1.0f;
};

} // namespace

struct PhysicsWorld::Impl {
    std::unique_ptr<JPH::TempAllocatorImpl> tempAllocator;
    std::unique_ptr<JPH::JobSystemThreadPool> jobSystem;
    BroadPhaseLayerInterfaceImpl broadPhaseLayerInterface;
    ObjectVsBroadPhaseLayerFilterImpl objectVsBroadPhaseLayerFilter;
    ObjectLayerPairFilterImpl objectLayerPairFilter;
    JPH::PhysicsSystem physicsSystem;
    std::unordered_map<uint32_t, HitboxRecord> hitboxes;
    bool initialized = false;
};

PhysicsWorld::PhysicsWorld() : m_impl(std::make_unique<Impl>()) {}

PhysicsWorld::~PhysicsWorld() {
    Shutdown();
}

bool PhysicsWorld::Initialize() {
    if (m_impl->initialized) {
        return true;
    }

    JPH::RegisterDefaultAllocator();
    JPH::Trace = JoltTraceImpl;
    JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = JoltAssertFailedImpl;)

    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();

    m_impl->tempAllocator = std::make_unique<JPH::TempAllocatorImpl>(10 * 1024 * 1024);

    const int numThreads = std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1);
    m_impl->jobSystem = std::make_unique<JPH::JobSystemThreadPool>(
        JPH::cMaxPhysicsJobs,
        JPH::cMaxPhysicsBarriers,
        numThreads);

    constexpr JPH::uint cMaxBodies = 4096;
    constexpr JPH::uint cNumBodyMutexes = 0;
    constexpr JPH::uint cMaxBodyPairs = 4096;
    constexpr JPH::uint cMaxContactConstraints = 2048;

    m_impl->physicsSystem.Init(
        cMaxBodies,
        cNumBodyMutexes,
        cMaxBodyPairs,
        cMaxContactConstraints,
        m_impl->broadPhaseLayerInterface,
        m_impl->objectVsBroadPhaseLayerFilter,
        m_impl->objectLayerPairFilter);

    m_impl->physicsSystem.SetGravity(JPH::Vec3(0.0f, -20.0f, 0.0f));
    m_impl->hitboxes.reserve(256);
    m_impl->initialized = true;
    FPS_LOG_INFO("Jolt Physics initialized (%d worker threads)", numThreads);
    return true;
}

void PhysicsWorld::Shutdown() {
    if (!m_impl || !m_impl->initialized) {
        return;
    }

    m_impl->hitboxes.clear();
    m_impl->jobSystem.reset();
    m_impl->tempAllocator.reset();

    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;

    m_impl->initialized = false;
}

void PhysicsWorld::Step(float fixedDt) {
    if (!m_impl->initialized) {
        return;
    }
    constexpr int cCollisionSteps = 1;
    m_impl->physicsSystem.Update(fixedDt, cCollisionSteps, m_impl->tempAllocator.get(), m_impl->jobSystem.get());
}

void PhysicsWorld::OptimizeBroadPhase() {
    if (m_impl->initialized) {
        m_impl->physicsSystem.OptimizeBroadPhase();
    }
}

uint32_t PhysicsWorld::CreateStaticBox(const glm::vec3& center,
                                       const glm::vec3& size,
                                       const glm::vec3& rotationDeg) {
    JPH::BodyInterface& bodyInterface = m_impl->physicsSystem.GetBodyInterface();
    const glm::vec3 safeSize{
        std::max(size.x, 0.05f),
        std::max(size.y, 0.05f),
        std::max(size.z, 0.05f)
    };
    JPH::BoxShapeSettings shapeSettings(JPH::Vec3(safeSize.x * 0.5f, safeSize.y * 0.5f, safeSize.z * 0.5f));
    JPH::ShapeSettings::ShapeResult shapeResult = shapeSettings.Create();

    const JPH::Quat rot = JPH::Quat::sEulerAngles(JPH::Vec3(
        glm::radians(rotationDeg.x),
        glm::radians(rotationDeg.y),
        glm::radians(rotationDeg.z)));

    JPH::BodyCreationSettings bodySettings(
        shapeResult.Get(),
        JPH::RVec3(center.x, center.y, center.z),
        rot,
        JPH::EMotionType::Static,
        ObjectLayers::kStaticWorld);

    JPH::Body* body = bodyInterface.CreateBody(bodySettings);
    bodyInterface.AddBody(body->GetID(), JPH::EActivation::DontActivate);
    return body->GetID().GetIndexAndSequenceNumber();
}

uint32_t PhysicsWorld::CreateStaticMeshCollider(const std::vector<glm::vec3>& positions,
                                                const std::vector<uint32_t>& indices,
                                                const glm::mat4& worldTransform) {
    if (!m_impl->initialized || positions.empty() || indices.size() < 3) {
        return 0;
    }

    JPH::VertexList joltVerts;
    joltVerts.reserve(positions.size());
    for (const glm::vec3& p : positions) {
        const glm::vec4 wp = worldTransform * glm::vec4(p, 1.0f);
        joltVerts.emplace_back(wp.x, wp.y, wp.z);
    }

    JPH::IndexedTriangleList joltTris;
    joltTris.reserve(indices.size() / 3);
    const size_t vCount = positions.size();
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t i0 = indices[i + 0];
        const uint32_t i1 = indices[i + 1];
        const uint32_t i2 = indices[i + 2];
        if (i0 < vCount && i1 < vCount && i2 < vCount && i0 != i1 && i1 != i2 && i0 != i2) {
            joltTris.emplace_back(i0, i1, i2);
        }
    }
    if (joltTris.empty()) {
        return 0;
    }

    JPH::MeshShapeSettings shapeSettings(joltVerts, joltTris);
    JPH::ShapeSettings::ShapeResult shapeResult = shapeSettings.Create();
    if (shapeResult.HasError()) {
        FPS_LOG_WARN("Failed to create Jolt MeshShape: %s", shapeResult.GetError().c_str());
        return 0;
    }

    JPH::BodyInterface& bodyInterface = m_impl->physicsSystem.GetBodyInterface();
    JPH::BodyCreationSettings bodySettings(
        shapeResult.Get(),
        JPH::RVec3::sZero(),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Static,
        ObjectLayers::kStaticWorld);

    JPH::Body* body = bodyInterface.CreateBody(bodySettings);
    if (!body) {
        return 0;
    }
    bodyInterface.AddBody(body->GetID(), JPH::EActivation::DontActivate);
    return body->GetID().GetIndexAndSequenceNumber();
}

uint32_t PhysicsWorld::CreateHitboxBox(const glm::vec3& center,
                                       const glm::vec3& size,
                                       uint32_t entityId,
                                       HitboxZone zone,
                                       float damageMultiplier) {
    JPH::BodyInterface& bodyInterface = m_impl->physicsSystem.GetBodyInterface();
    JPH::BoxShapeSettings shapeSettings(JPH::Vec3(size.x * 0.5f, size.y * 0.5f, size.z * 0.5f));
    JPH::ShapeSettings::ShapeResult shapeResult = shapeSettings.Create();

    JPH::BodyCreationSettings bodySettings(
        shapeResult.Get(),
        JPH::RVec3(center.x, center.y, center.z),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Static,
        ObjectLayers::kHitbox);
    bodySettings.mIsSensor = true;

    JPH::Body* body = bodyInterface.CreateBody(bodySettings);
    bodyInterface.AddBody(body->GetID(), JPH::EActivation::DontActivate);

    const uint32_t id = body->GetID().GetIndexAndSequenceNumber();
    const float mult = (damageMultiplier > 0.0f) ? damageMultiplier : GetDefaultZoneMultiplier(zone);
    m_impl->hitboxes[id] = HitboxRecord{entityId, zone, mult};
    return id;
}

void PhysicsWorld::MoveBodyPosition(uint32_t bodyId, const glm::vec3& newPosition) {
    if (!m_impl->initialized || bodyId == 0) {
        return;
    }
    const JPH::BodyID jid(bodyId);
    JPH::BodyInterface& bi = m_impl->physicsSystem.GetBodyInterface();
    if (bi.IsAdded(jid)) {
        bi.SetPosition(jid, JPH::RVec3(newPosition.x, newPosition.y, newPosition.z), JPH::EActivation::DontActivate);
    }
}

void PhysicsWorld::SetBodyEnabled(uint32_t bodyId, bool enabled) {
    if (!m_impl->initialized || bodyId == 0) {
        return;
    }
    const JPH::BodyID jid(bodyId);
    JPH::BodyInterface& bi = m_impl->physicsSystem.GetBodyInterface();
    if (enabled) {
        if (!bi.IsAdded(jid)) {
            bi.AddBody(jid, JPH::EActivation::DontActivate);
        }
    } else {
        if (bi.IsAdded(jid)) {
            bi.RemoveBody(jid);
        }
    }
}

RaycastHit PhysicsWorld::Raycast(const glm::vec3& origin,
                                 const glm::vec3& direction,
                                 float maxDistance,
                                 bool includeHitboxes) const {
    RaycastHit out{};
    if (!m_impl->initialized || maxDistance <= 0.0f) {
        return out;
    }

    const glm::vec3 dir = glm::normalize(direction);
    const JPH::RRayCast ray(
        JPH::RVec3(origin.x, origin.y, origin.z),
        JPH::Vec3(dir.x * maxDistance, dir.y * maxDistance, dir.z * maxDistance));

    JPH::RayCastResult result;
    const ShootBroadPhaseFilter bpFilter(includeHitboxes);
    const ShootObjectLayerFilter objFilter(includeHitboxes);

    if (!m_impl->physicsSystem.GetNarrowPhaseQuery().CastRay(ray, result, bpFilter, objFilter)) {
        return out;
    }

    out.hit = true;
    out.distance = result.mFraction * maxDistance;
    out.point = origin + dir * out.distance;
    out.bodyId = result.mBodyID.GetIndexAndSequenceNumber();

    {
        JPH::BodyLockRead lock(m_impl->physicsSystem.GetBodyLockInterface(), result.mBodyID);
        if (lock.Succeeded()) {
            const JPH::Body& body = lock.GetBody();
            const JPH::RVec3 hitPos = ray.GetPointOnRay(result.mFraction);
            const JPH::Vec3 n = body.GetWorldSpaceSurfaceNormal(result.mSubShapeID2, hitPos);
            out.normal = {n.GetX(), n.GetY(), n.GetZ()};
        }
    }

    const auto it = m_impl->hitboxes.find(out.bodyId);
    if (it != m_impl->hitboxes.end()) {
        out.isHitbox = true;
        out.entityId = it->second.entityId;
        out.zone = it->second.zone;
        out.damageMultiplier = it->second.damageMultiplier;
    }

    return out;
}

JPH::PhysicsSystem* PhysicsWorld::GetJoltSystem() {
    return &m_impl->physicsSystem;
}

JPH::TempAllocator* PhysicsWorld::GetTempAllocator() {
    return m_impl->tempAllocator.get();
}

} // namespace fps::physics
