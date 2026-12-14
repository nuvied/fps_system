#pragma once

#include "Core/ObjectPool.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace fps::core {
class EventBus;
}

namespace fps::renderer {

class ForwardRenderer;

struct TracerVfx {
    glm::vec3 start{0.0f};
    glm::vec3 end{0.0f};
    glm::vec4 color{1.0f, 0.9f, 0.45f, 1.0f};
    float lifetime = 0.0f;
    float maxLifetime = 0.06f;
};

struct MuzzleFlashVfx {
    glm::vec3 position{0.0f};
    float scale = 0.15f;
    float lifetime = 0.0f;
    bool isViewmodel = false;
};

struct ShellCasingVfx {
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float spin = 0.0f;
    float lifetime = 0.0f;
};

struct ImpactDecalVfx {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec4 color{0.12f, 0.12f, 0.14f, 1.0f};
    float scale = 0.10f;
    float lifetime = 0.0f;
};

class VfxSystem {
public:
    VfxSystem();

    bool Initialize();
    void Destroy();
    void Reset();

    void BindEvents(core::EventBus& bus);
    void FixedUpdate(float fixedDt);
    void SubmitDraws(ForwardRenderer& renderer) const;

    void SpawnTracer(const glm::vec3& start, const glm::vec3& end, bool isEnemy = false);
    void SpawnMuzzleFlash(const glm::vec3& pos, bool isViewmodel);
    void SpawnShellCasing(const glm::vec3& origin, const glm::vec3& right, const glm::vec3& up);
    void SpawnImpactDecal(const glm::vec3& pos, const glm::vec3& normal, bool isHitbox, bool isHeadshot);

    [[nodiscard]] size_t GetActiveTracerCount() const { return m_tracers.GetActiveCount(); }
    [[nodiscard]] size_t GetActiveFlashCount() const { return m_muzzleFlashes.GetActiveCount(); }
    [[nodiscard]] size_t GetActiveCasingCount() const { return m_casings.GetActiveCount(); }
    [[nodiscard]] size_t GetActiveDecalCount() const { return m_decals.GetActiveCount(); }
    [[nodiscard]] size_t GetTotalActiveCount() const {
        return m_tracers.GetActiveCount() + m_muzzleFlashes.GetActiveCount() +
               m_casings.GetActiveCount() + m_decals.GetActiveCount();
    }
    [[nodiscard]] size_t GetTotalCapacity() const {
        return m_tracers.GetCapacity() + m_muzzleFlashes.GetCapacity() +
               m_casings.GetCapacity() + m_decals.GetCapacity();
    }

private:
    Texture m_whiteTex;
    Mesh m_boxMesh;

    core::ObjectPool<TracerVfx> m_tracers;
    core::ObjectPool<MuzzleFlashVfx> m_muzzleFlashes;
    core::ObjectPool<ShellCasingVfx> m_casings;
    core::ObjectPool<ImpactDecalVfx> m_decals;

    uint32_t m_rngState = 0xCAFEBABEu;
    float NextRandom(float minVal, float maxVal);
};

} // namespace fps::renderer
