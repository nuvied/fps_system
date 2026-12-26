#pragma once

#include "Core/ObjectPool.h"
#include "Physics/PhysicsWorld.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <string>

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
    glm::vec3 worldPos{0.0f};
    float scale = 0.15f;
    float rollRad = 0.0f;
    float lifetime = 0.0f;
    float maxLifetime = 0.045f;
    int variant = 0;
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
    glm::vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    float scale = 0.12f;
    float rollRad = 0.0f;
    float lifetime = 0.0f;
    float maxLifetime = 12.0f;
    int tileIndex = 0; // 0..3 index into 2x2 bullet-hole sprite sheet
    physics::SurfaceType surfaceType = physics::SurfaceType::Concrete;
};

struct BillboardParticleVfx {
    const Texture* texture = nullptr;
    glm::vec3 position{0.0f};
    glm::vec3 velocity{0.0f};
    float gravity = 0.0f;
    float drag = 0.0f;
    float startSize = 0.15f;
    float endSize = 0.35f;
    float rollRad = 0.0f;
    float rollSpeed = 0.0f;
    glm::vec4 startColor{1.0f};
    glm::vec4 endColor{1.0f, 1.0f, 1.0f, 0.0f};
    float lifetime = 0.0f;
    float maxLifetime = 0.35f;
    int flipCols = 1;
    int flipRows = 1;
    bool additive = false;
};

struct FlashLightVfx {
    glm::vec3 position{0.0f};
    glm::vec3 color{1.0f, 0.72f, 0.32f};
    float intensity = 4.0f;
    float range = 8.0f;
    float lifetime = 0.0f;
    float maxLifetime = 0.05f;
};

class VfxSystem {
public:
    VfxSystem();

    bool Initialize();
    void SetAssetsRoot(const std::string& assetsRoot);
    void Destroy();
    void Reset();

    void BindEvents(core::EventBus& bus);
    void FixedUpdate(float fixedDt);
    void SubmitDraws(ForwardRenderer& renderer) const;

    void SpawnTracer(const glm::vec3& start, const glm::vec3& end, bool isEnemy = false);
    void SpawnMuzzleFlash(const glm::vec3& pos, const glm::vec3& worldPos, bool isViewmodel);
    void SpawnShellCasing(const glm::vec3& origin, const glm::vec3& right, const glm::vec3& up);
    void SpawnImpactDecal(const glm::vec3& pos,
                          const glm::vec3& normal,
                          bool isHitbox,
                          bool isHeadshot,
                          physics::SurfaceType surfaceType = physics::SurfaceType::Concrete);
    void SpawnExplosion(const glm::vec3& pos);

    [[nodiscard]] size_t GetActiveTracerCount() const { return m_tracers.GetActiveCount(); }
    [[nodiscard]] size_t GetActiveFlashCount() const { return m_muzzleFlashes.GetActiveCount(); }
    [[nodiscard]] size_t GetActiveCasingCount() const { return m_casings.GetActiveCount(); }
    [[nodiscard]] size_t GetActiveDecalCount() const { return m_decals.GetActiveCount(); }
    [[nodiscard]] size_t GetActiveParticleCount() const { return m_particles.GetActiveCount(); }
    [[nodiscard]] size_t GetTotalActiveCount() const {
        return m_tracers.GetActiveCount() + m_muzzleFlashes.GetActiveCount() +
               m_casings.GetActiveCount() + m_decals.GetActiveCount() + m_particles.GetActiveCount();
    }
    [[nodiscard]] size_t GetTotalCapacity() const {
        return m_tracers.GetCapacity() + m_muzzleFlashes.GetCapacity() +
               m_casings.GetCapacity() + m_decals.GetCapacity() + m_particles.GetCapacity();
    }

private:
    void LoadVfxTextures();
    bool LoadVfxTex(const char* relFromAssets, Texture& outTex) const;
    void SpawnParticle(const BillboardParticleVfx& p);

    std::string m_assetsRoot = "Assets";
    Texture m_whiteTex;
    Mesh m_boxMesh;

    // WarFX Mobile + Blood flipbook textures
    Texture m_mfFrontTex[3];
    Texture m_mfSideTex[3];
    Texture m_mfSparksTex[3];
    Texture m_decalConcreteTex;
    Texture m_decalMetalTex;
    Texture m_decalWoodTex;
    Texture m_decalGenericTex;
    Texture m_sparksMetalTex;
    Texture m_glowCircleTex;
    Texture m_debrisGenericTex;
    Texture m_debrisWoodTex;
    Texture m_smokeNoiseTex;
    Texture m_flamesBigTex;
    Texture m_starFlamesTex;
    Texture m_bloodSheetTex;

    core::ObjectPool<TracerVfx> m_tracers;
    core::ObjectPool<MuzzleFlashVfx> m_muzzleFlashes;
    core::ObjectPool<ShellCasingVfx> m_casings;
    core::ObjectPool<ImpactDecalVfx> m_decals;
    core::ObjectPool<BillboardParticleVfx> m_particles;
    core::ObjectPool<FlashLightVfx> m_flashLights;

    uint32_t m_rngState = 0xCAFEBABEu;
    float NextRandom(float minVal, float maxVal);
};

} // namespace fps::renderer
