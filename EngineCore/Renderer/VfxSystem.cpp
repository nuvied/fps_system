#include "Renderer/VfxSystem.h"
#include "Assets/ModelLoader.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Renderer/ForwardRenderer.h"

#include <SDL3/SDL_filesystem.h>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace fps::renderer {

namespace {

glm::mat4 BuildOrientedTransform(const glm::vec3& pos, const glm::vec3& forwardDir, const glm::vec3& scale) {
    glm::vec3 fwd = forwardDir;
    const float len = glm::length(fwd);
    if (len < 0.0001f) {
        fwd = {0.0f, 0.0f, -1.0f};
    } else {
        fwd /= len;
    }

    const glm::vec3 worldUp = (std::abs(fwd.y) > 0.95f) ? glm::vec3{1.0f, 0.0f, 0.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
    const glm::vec3 right = glm::normalize(glm::cross(worldUp, fwd));
    const glm::vec3 up = glm::cross(fwd, right);

    glm::mat4 m(1.0f);
    m[0] = glm::vec4(right * scale.x, 0.0f);
    m[1] = glm::vec4(up * scale.y, 0.0f);
    m[2] = glm::vec4(fwd * scale.z, 0.0f);
    m[3] = glm::vec4(pos, 1.0f);
    return m;
}

void BuildTangentBasis(const glm::vec3& normal, float rollRad, glm::vec3& outRight, glm::vec3& outUp) {
    glm::vec3 n = normal;
    const float len = glm::length(n);
    n = (len > 1e-4f) ? (n / len) : glm::vec3{0.0f, 1.0f, 0.0f};
    const glm::vec3 ref = (std::abs(n.y) > 0.95f) ? glm::vec3{1.0f, 0.0f, 0.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
    const glm::vec3 r0 = glm::normalize(glm::cross(ref, n));
    const glm::vec3 u0 = glm::cross(n, r0);
    const float cs = std::cos(rollRad);
    const float sn = std::sin(rollRad);
    outRight = r0 * cs + u0 * sn;
    outUp = -r0 * sn + u0 * cs;
}

} // namespace

VfxSystem::VfxSystem()
    : m_tracers(64)
    , m_muzzleFlashes(16)
    , m_casings(64)
    , m_decals(96)
    , m_particles(256)
    , m_flashLights(12) {}

float VfxSystem::NextRandom(float minVal, float maxVal) {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    const float u = static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    return minVal + (maxVal - minVal) * u;
}

bool VfxSystem::LoadVfxTex(const char* relFromAssets, Texture& outTex) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto tryLoad = [&](const fs::path& p) -> bool {
        if (fs::exists(p, ec)) {
            return assets::LoadTextureFromFile(p.generic_string(), outTex);
        }
        return false;
    };
    if (!m_assetsRoot.empty()) {
        if (tryLoad(fs::path(m_assetsRoot) / relFromAssets)) return true;
    }
    if (tryLoad(fs::path("Assets") / relFromAssets)) return true;
    if (const char* base = SDL_GetBasePath()) {
        if (tryLoad(fs::path(base) / "Assets" / relFromAssets)) return true;
        if (tryLoad(fs::path(base) / ".." / ".." / ".." / "Assets" / relFromAssets)) return true;
    }
    if (tryLoad(fs::path("..") / ".." / ".." / "Assets" / relFromAssets)) return true;
    return false;
}

void VfxSystem::LoadVfxTextures() {
    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF FrontRear RIFLE1 A8.png", m_mfFrontTex[0]);
    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF FrontRear RIFLE2 A8.png", m_mfFrontTex[1]);
    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF FrontRear RIFLE3 A8.png", m_mfFrontTex[2]);

    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF Side RIFLE1 A8.png", m_mfSideTex[0]);
    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF Side RIFLE2 A8.png", m_mfSideTex[1]);
    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF Side RIFLE3 A8.png", m_mfSideTex[2]);

    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF Sparks RIFLE1 A8.tga", m_mfSparksTex[0]);
    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF Sparks RIFLE2 A8.tga", m_mfSparksTex[1]);
    LoadVfxTex("Textures/VFX/MuzzleFlashes/WFXM_T_MF Sparks RIFLE3 A8.tga", m_mfSparksTex[2]);

    LoadVfxTex("Textures/VFX/Bullet Holes/WFXM_T_BulletHoles Concrete.tga", m_decalConcreteTex);
    LoadVfxTex("Textures/VFX/Bullet Holes/WFXM_T_BulletHoles Metal.tga", m_decalMetalTex);
    LoadVfxTex("Textures/VFX/Bullet Holes/WFXM_T_BulletHoles Wood.tga", m_decalWoodTex);
    LoadVfxTex("Textures/VFX/Bullet Holes/WFXM_T_BulletHoles Generic.tga", m_decalGenericTex);

    LoadVfxTex("Textures/VFX/Misc/WFXM_T_Sparks Metal A8.png", m_sparksMetalTex);
    LoadVfxTex("Textures/VFX/Misc/WFXM_T_GlowCircle A8.png", m_glowCircleTex);
    LoadVfxTex("Textures/VFX/Misc/WFXM_T_Debris Generic.tga", m_debrisGenericTex);
    LoadVfxTex("Textures/VFX/Misc/WFXM_T_Debris Wood.tga", m_debrisWoodTex);

    LoadVfxTex("Textures/VFX/Smoke/WFXM_T_SmokeNoise.tga", m_smokeNoiseTex);
    LoadVfxTex("Textures/VFX/Flames/WFXM_T_FlamesBig.tga", m_flamesBigTex);
    LoadVfxTex("Textures/VFX/Flames/WFXM_T_StarFlames A8.tga", m_starFlamesTex);
    LoadVfxTex("Textures/VFX/blood/Blood.png", m_bloodSheetTex);
}

void VfxSystem::SetAssetsRoot(const std::string& assetsRoot) {
    if (assetsRoot.empty()) return;
    m_assetsRoot = assetsRoot;
    if (m_whiteTex.GetId() != 0) {
        LoadVfxTextures();
    }
}

bool VfxSystem::Initialize() {
    Destroy();
    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_whiteTex.CreateRGBA8(1, 1, whitePx, false);
    m_boxMesh = Mesh::CreateBox({1.0f, 1.0f, 1.0f}, 1.0f);
    LoadVfxTextures();
    return true;
}

void VfxSystem::Destroy() {
    Reset();
    for (int i = 0; i < 3; ++i) {
        m_mfFrontTex[i].Destroy();
        m_mfSideTex[i].Destroy();
        m_mfSparksTex[i].Destroy();
    }
    m_decalConcreteTex.Destroy();
    m_decalMetalTex.Destroy();
    m_decalWoodTex.Destroy();
    m_decalGenericTex.Destroy();
    m_sparksMetalTex.Destroy();
    m_glowCircleTex.Destroy();
    m_debrisGenericTex.Destroy();
    m_debrisWoodTex.Destroy();
    m_smokeNoiseTex.Destroy();
    m_flamesBigTex.Destroy();
    m_starFlamesTex.Destroy();
    m_bloodSheetTex.Destroy();
    m_boxMesh.Destroy();
    m_whiteTex.Destroy();
}

void VfxSystem::Reset() {
    m_tracers.Clear();
    m_muzzleFlashes.Clear();
    m_casings.Clear();
    m_decals.Clear();
    m_particles.Clear();
    m_flashLights.Clear();
}

void VfxSystem::BindEvents(core::EventBus& bus) {
    bus.Subscribe<core::WeaponFiredEvent>([this](const core::WeaponFiredEvent& e) {
        const glm::vec3 endPt = e.hasHitPoint ? e.hitPoint : (e.origin + e.direction * 45.0f);
        if (e.isPlayer) {
            const glm::vec3 worldUp = (std::abs(e.direction.y) > 0.95f) ? glm::vec3{1.0f, 0.0f, 0.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
            const glm::vec3 right = glm::normalize(glm::cross(e.direction, worldUp));
            const glm::vec3 up = glm::cross(right, e.direction);
            const glm::vec3 muzzleStart = e.hasCustomMuzzle
                ? e.muzzleWorldPos
                : (e.origin + right * 0.14f - up * 0.09f + e.direction * 0.45f);
            const glm::vec3 muzzleView = e.hasCustomMuzzle
                ? e.muzzleViewPos
                : glm::vec3{0.10f, -0.09f, -0.52f};
            SpawnTracer(muzzleStart, endPt, false);
            SpawnMuzzleFlash(muzzleView, muzzleStart, true);
            if (e.hasCustomShellEject) {
                const float dirLen = glm::length(e.shellEjectWorldDir);
                const glm::vec3 ejectDir = (dirLen > 1e-4f) ? (e.shellEjectWorldDir / dirLen) : right;
                SpawnShellCasing(e.shellEjectWorldPos, ejectDir, up * 0.35f);
            } else {
                SpawnShellCasing(e.origin + right * 0.22f - up * 0.12f + e.direction * 0.25f, right, up);
            }
        } else {
            SpawnTracer(e.origin, endPt, true);
            SpawnMuzzleFlash(e.origin, e.origin, false);
        }
    });

    bus.Subscribe<core::HitConfirmedEvent>([this](const core::HitConfirmedEvent& e) {
        const physics::SurfaceType st = e.isHitbox ? physics::SurfaceType::Flesh : e.surfaceType;
        SpawnImpactDecal(e.hitPoint, e.hitNormal, e.isHitbox, e.isHeadshot, st);
    });
}

void VfxSystem::SpawnParticle(const BillboardParticleVfx& p) {
    if (BillboardParticleVfx* dst = m_particles.Acquire()) {
        *dst = p;
    }
}

void VfxSystem::SpawnTracer(const glm::vec3& start, const glm::vec3& end, bool isEnemy) {
    if (TracerVfx* t = m_tracers.Acquire()) {
        t->start = start;
        t->end = end;
        t->color = isEnemy ? glm::vec4{1.0f, 0.35f, 0.2f, 1.0f} : glm::vec4{1.0f, 0.92f, 0.45f, 1.0f};
        t->maxLifetime = isEnemy ? 0.10f : 0.055f;
        t->lifetime = t->maxLifetime;
    }
}

void VfxSystem::SpawnMuzzleFlash(const glm::vec3& pos, const glm::vec3& worldPos, bool isViewmodel) {
    if (MuzzleFlashVfx* f = m_muzzleFlashes.Acquire()) {
        f->position = pos;
        f->worldPos = worldPos;
        f->scale = isViewmodel ? NextRandom(0.18f, 0.26f) : NextRandom(0.32f, 0.46f);
        f->rollRad = NextRandom(0.0f, 6.283185f);
        f->maxLifetime = 0.045f;
        f->lifetime = f->maxLifetime;
        f->variant = static_cast<int>(NextRandom(0.0f, 2.999f)) % 3;
        f->isViewmodel = isViewmodel;
    }

    // Dynamic muzzle flash light (lights gun, hands, and nearby walls/floors!)
    if (FlashLightVfx* fl = m_flashLights.Acquire()) {
        fl->position = worldPos;
        fl->color = {1.0f, 0.74f, 0.32f};
        fl->intensity = isViewmodel ? 3.8f : 2.6f;
        fl->range = isViewmodel ? 7.5f : 6.0f;
        fl->maxLifetime = 0.045f;
        fl->lifetime = fl->maxLifetime;
    }

    // Subtle wisp of barrel smoke in world space
    if (m_smokeNoiseTex.GetId() != 0) {
        BillboardParticleVfx smoke{};
        smoke.texture = &m_smokeNoiseTex;
        smoke.position = worldPos;
        smoke.velocity = {NextRandom(-0.25f, 0.25f), NextRandom(0.45f, 0.85f), NextRandom(-0.25f, 0.25f)};
        smoke.drag = 2.0f;
        smoke.startSize = isViewmodel ? 0.12f : 0.20f;
        smoke.endSize = isViewmodel ? 0.42f : 0.60f;
        smoke.rollRad = NextRandom(0.0f, 6.283185f);
        smoke.rollSpeed = NextRandom(-1.5f, 1.5f);
        smoke.startColor = {0.72f, 0.72f, 0.74f, 0.28f};
        smoke.endColor = {0.55f, 0.55f, 0.58f, 0.0f};
        smoke.maxLifetime = 0.38f;
        smoke.lifetime = smoke.maxLifetime;
        smoke.additive = false;
        SpawnParticle(smoke);
    }
}

void VfxSystem::SpawnShellCasing(const glm::vec3& origin, const glm::vec3& right, const glm::vec3& up) {
    if (ShellCasingVfx* c = m_casings.Acquire()) {
        c->position = origin;
        c->velocity = right * NextRandom(1.8f, 2.8f) + up * NextRandom(1.2f, 2.0f);
        c->spin = NextRandom(8.0f, 18.0f);
        c->lifetime = 1.6f;
    }
}

void VfxSystem::SpawnImpactDecal(const glm::vec3& pos,
                                 const glm::vec3& normal,
                                 bool isHitbox,
                                 bool isHeadshot,
                                 physics::SurfaceType surfaceType) {
    glm::vec3 n = normal;
    const float nLen = glm::length(n);
    n = (nLen > 1e-4f) ? (n / nLen) : glm::vec3{0.0f, 1.0f, 0.0f};
    glm::vec3 tangentR, tangentU;
    BuildTangentBasis(n, 0.0f, tangentR, tangentU);

    auto randConeDir = [&](float spread) -> glm::vec3 {
        return glm::normalize(n + tangentR * NextRandom(-spread, spread) + tangentU * NextRandom(-spread, spread));
    };

    if (isHitbox || surfaceType == physics::SurfaceType::Flesh) {
        // Animated 3x3 Blood Splash Flipbook!
        const int bursts = isHeadshot ? 2 : 1;
        for (int b = 0; b < bursts; ++b) {
            if (m_bloodSheetTex.GetId() != 0) {
                BillboardParticleVfx blood{};
                blood.texture = &m_bloodSheetTex;
                blood.position = pos + n * 0.04f + tangentR * NextRandom(-0.05f, 0.05f) + tangentU * NextRandom(-0.05f, 0.05f);
                blood.velocity = randConeDir(0.55f) * NextRandom(0.4f, 1.2f);
                blood.gravity = 1.8f;
                blood.drag = 2.5f;
                blood.startSize = isHeadshot ? 0.34f : 0.24f;
                blood.endSize = isHeadshot ? 0.72f : 0.50f;
                blood.rollRad = NextRandom(0.0f, 6.283185f);
                blood.rollSpeed = NextRandom(-0.8f, 0.8f);
                blood.startColor = {0.95f, 0.14f, 0.14f, 0.96f};
                blood.endColor = {0.55f, 0.04f, 0.04f, 0.0f};
                blood.maxLifetime = isHeadshot ? 0.42f : 0.32f;
                blood.lifetime = blood.maxLifetime;
                blood.flipCols = 3;
                blood.flipRows = 3;
                blood.additive = false;
                SpawnParticle(blood);
            }
        }
        // Fine crimson mist puff
        if (m_smokeNoiseTex.GetId() != 0) {
            BillboardParticleVfx mist{};
            mist.texture = &m_smokeNoiseTex;
            mist.position = pos + n * 0.03f;
            mist.velocity = randConeDir(0.6f) * NextRandom(0.6f, 1.4f);
            mist.drag = 3.2f;
            mist.startSize = 0.16f;
            mist.endSize = isHeadshot ? 0.58f : 0.42f;
            mist.rollRad = NextRandom(0.0f, 6.283185f);
            mist.startColor = {0.65f, 0.05f, 0.05f, 0.55f};
            mist.endColor = {0.35f, 0.02f, 0.02f, 0.0f};
            mist.maxLifetime = 0.35f;
            mist.lifetime = mist.maxLifetime;
            SpawnParticle(mist);
        }
        return;
    }

    // Persistent surface-aligned Bullet-Hole Decal on world geometry (2x2 sheet -> pick 1 of 4 tiles)
    if (ImpactDecalVfx* d = m_decals.Acquire()) {
        d->position = pos + n * 0.008f;
        d->normal = n;
        d->surfaceType = surfaceType;
        d->rollRad = NextRandom(0.0f, 6.283185f);
        d->scale = NextRandom(0.11f, 0.16f);
        d->color = {1.0f, 1.0f, 1.0f, 0.95f};
        d->maxLifetime = 16.0f;
        d->lifetime = d->maxLifetime;
        d->tileIndex = static_cast<int>(NextRandom(0.0f, 3.999f)) & 3;
    }

    // Impact Flash + Surface-Specific Particles
    if (surfaceType == physics::SurfaceType::Metal) {
        // Hot additive glow + flying orange/yellow sparks
        if (m_glowCircleTex.GetId() != 0) {
            BillboardParticleVfx flash{};
            flash.texture = &m_glowCircleTex;
            flash.position = pos + n * 0.02f;
            flash.startSize = 0.22f;
            flash.endSize = 0.04f;
            flash.startColor = {1.0f, 0.85f, 0.45f, 1.0f};
            flash.endColor = {1.0f, 0.45f, 0.10f, 0.0f};
            flash.maxLifetime = 0.08f;
            flash.lifetime = flash.maxLifetime;
            flash.additive = true;
            SpawnParticle(flash);
        }
        const Texture* sparkTex = (m_sparksMetalTex.GetId() != 0) ? &m_sparksMetalTex : &m_glowCircleTex;
        if (sparkTex->GetId() != 0) {
            for (int i = 0; i < 6; ++i) {
                BillboardParticleVfx sp{};
                sp.texture = sparkTex;
                sp.position = pos + n * 0.02f;
                sp.velocity = randConeDir(0.85f) * NextRandom(2.4f, 5.5f);
                sp.gravity = 11.0f;
                sp.drag = 1.2f;
                sp.startSize = NextRandom(0.06f, 0.11f);
                sp.endSize = 0.02f;
                sp.rollRad = NextRandom(0.0f, 6.283185f);
                sp.rollSpeed = NextRandom(-6.0f, 6.0f);
                sp.startColor = {1.0f, 0.82f, 0.35f, 1.0f};
                sp.endColor = {1.0f, 0.35f, 0.08f, 0.0f};
                sp.maxLifetime = NextRandom(0.16f, 0.30f);
                sp.lifetime = sp.maxLifetime;
                sp.additive = true;
                SpawnParticle(sp);
            }
        }
    } else if (surfaceType == physics::SurfaceType::Wood) {
        // Wood splinters + warm sawdust puff
        if (m_debrisWoodTex.GetId() != 0) {
            for (int i = 0; i < 4; ++i) {
                BillboardParticleVfx chip{};
                chip.texture = &m_debrisWoodTex;
                chip.position = pos + n * 0.02f;
                chip.velocity = randConeDir(0.75f) * NextRandom(1.6f, 3.6f);
                chip.gravity = 9.5f;
                chip.drag = 1.0f;
                chip.startSize = NextRandom(0.07f, 0.12f);
                chip.endSize = 0.06f;
                chip.rollRad = NextRandom(0.0f, 6.283185f);
                chip.rollSpeed = NextRandom(-8.0f, 8.0f);
                chip.startColor = {0.85f, 0.72f, 0.55f, 0.95f};
                chip.endColor = {0.75f, 0.62f, 0.45f, 0.0f};
                chip.maxLifetime = NextRandom(0.28f, 0.45f);
                chip.lifetime = chip.maxLifetime;
                SpawnParticle(chip);
            }
        }
        if (m_smokeNoiseTex.GetId() != 0) {
            for (int i = 0; i < 2; ++i) {
                BillboardParticleVfx dust{};
                dust.texture = &m_smokeNoiseTex;
                dust.position = pos + n * 0.03f;
                dust.velocity = randConeDir(0.55f) * NextRandom(0.5f, 1.3f);
                dust.drag = 2.6f;
                dust.startSize = 0.14f;
                dust.endSize = 0.44f;
                dust.rollRad = NextRandom(0.0f, 6.283185f);
                dust.rollSpeed = NextRandom(-1.5f, 1.5f);
                dust.startColor = {0.76f, 0.66f, 0.52f, 0.45f};
                dust.endColor = {0.65f, 0.58f, 0.48f, 0.0f};
                dust.maxLifetime = NextRandom(0.32f, 0.50f);
                dust.lifetime = dust.maxLifetime;
                SpawnParticle(dust);
            }
        }
    } else {
        // Concrete / Generic: dust puffs + flying stone chips + tiny spark
        if (m_smokeNoiseTex.GetId() != 0) {
            for (int i = 0; i < 3; ++i) {
                BillboardParticleVfx dust{};
                dust.texture = &m_smokeNoiseTex;
                dust.position = pos + n * 0.03f;
                dust.velocity = randConeDir(0.65f) * NextRandom(0.5f, 1.6f) + glm::vec3{0.0f, 0.25f, 0.0f};
                dust.drag = 2.5f;
                dust.startSize = 0.14f;
                dust.endSize = NextRandom(0.45f, 0.68f);
                dust.rollRad = NextRandom(0.0f, 6.283185f);
                dust.rollSpeed = NextRandom(-1.8f, 1.8f);
                dust.startColor = {0.78f, 0.76f, 0.72f, 0.52f};
                dust.endColor = {0.62f, 0.60f, 0.58f, 0.0f};
                dust.maxLifetime = NextRandom(0.35f, 0.58f);
                dust.lifetime = dust.maxLifetime;
                SpawnParticle(dust);
            }
        }
        if (m_debrisGenericTex.GetId() != 0) {
            for (int i = 0; i < 3; ++i) {
                BillboardParticleVfx deb{};
                deb.texture = &m_debrisGenericTex;
                deb.position = pos + n * 0.02f;
                deb.velocity = randConeDir(0.80f) * NextRandom(1.8f, 4.0f);
                deb.gravity = 10.5f;
                deb.drag = 0.8f;
                deb.startSize = NextRandom(0.06f, 0.10f);
                deb.endSize = 0.05f;
                deb.rollRad = NextRandom(0.0f, 6.283185f);
                deb.rollSpeed = NextRandom(-9.0f, 9.0f);
                deb.startColor = {0.68f, 0.66f, 0.62f, 0.95f};
                deb.endColor = {0.55f, 0.53f, 0.50f, 0.0f};
                deb.maxLifetime = NextRandom(0.28f, 0.48f);
                deb.lifetime = deb.maxLifetime;
                SpawnParticle(deb);
            }
        }
        if (m_glowCircleTex.GetId() != 0) {
            BillboardParticleVfx flash{};
            flash.texture = &m_glowCircleTex;
            flash.position = pos + n * 0.02f;
            flash.startSize = 0.15f;
            flash.endSize = 0.03f;
            flash.startColor = {1.0f, 0.85f, 0.55f, 0.85f};
            flash.endColor = {1.0f, 0.55f, 0.20f, 0.0f};
            flash.maxLifetime = 0.06f;
            flash.lifetime = flash.maxLifetime;
            flash.additive = true;
            SpawnParticle(flash);
        }
    }
}

void VfxSystem::SpawnExplosion(const glm::vec3& pos) {
    // Bright explosion flash light
    if (FlashLightVfx* fl = m_flashLights.Acquire()) {
        fl->position = pos + glm::vec3{0.0f, 0.5f, 0.0f};
        fl->color = {1.0f, 0.62f, 0.20f};
        fl->intensity = 10.0f;
        fl->range = 18.0f;
        fl->maxLifetime = 0.22f;
        fl->lifetime = fl->maxLifetime;
    }

    // Core star flash
    if (m_starFlamesTex.GetId() != 0) {
        BillboardParticleVfx star{};
        star.texture = &m_starFlamesTex;
        star.position = pos + glm::vec3{0.0f, 0.35f, 0.0f};
        star.startSize = 0.8f;
        star.endSize = 3.2f;
        star.rollRad = NextRandom(0.0f, 6.283185f);
        star.startColor = {1.0f, 0.85f, 0.45f, 1.0f};
        star.endColor = {1.0f, 0.35f, 0.05f, 0.0f};
        star.maxLifetime = 0.24f;
        star.lifetime = star.maxLifetime;
        star.additive = true;
        SpawnParticle(star);
    }

    // Fireballs
    if (m_flamesBigTex.GetId() != 0) {
        for (int i = 0; i < 6; ++i) {
            BillboardParticleVfx fire{};
            fire.texture = &m_flamesBigTex;
            fire.position = pos + glm::vec3{NextRandom(-0.4f, 0.4f), NextRandom(0.1f, 0.5f), NextRandom(-0.4f, 0.4f)};
            fire.velocity = {NextRandom(-2.5f, 2.5f), NextRandom(1.5f, 4.0f), NextRandom(-2.5f, 2.5f)};
            fire.drag = 2.8f;
            fire.startSize = 0.75f;
            fire.endSize = NextRandom(2.0f, 2.8f);
            fire.rollRad = NextRandom(0.0f, 6.283185f);
            fire.rollSpeed = NextRandom(-1.5f, 1.5f);
            fire.startColor = {1.0f, 0.72f, 0.28f, 0.95f};
            fire.endColor = {0.85f, 0.22f, 0.04f, 0.0f};
            fire.maxLifetime = NextRandom(0.32f, 0.52f);
            fire.lifetime = fire.maxLifetime;
            fire.additive = true;
            SpawnParticle(fire);
        }
    }

    // Rising dark smoke cloud
    if (m_smokeNoiseTex.GetId() != 0) {
        for (int i = 0; i < 8; ++i) {
            BillboardParticleVfx sm{};
            sm.texture = &m_smokeNoiseTex;
            sm.position = pos + glm::vec3{NextRandom(-0.6f, 0.6f), NextRandom(0.2f, 0.8f), NextRandom(-0.6f, 0.6f)};
            sm.velocity = {NextRandom(-1.8f, 1.8f), NextRandom(1.8f, 3.8f), NextRandom(-1.8f, 1.8f)};
            sm.drag = 1.6f;
            sm.startSize = 0.9f;
            sm.endSize = NextRandom(2.8f, 4.2f);
            sm.rollRad = NextRandom(0.0f, 6.283185f);
            sm.rollSpeed = NextRandom(-1.0f, 1.0f);
            sm.startColor = {0.22f, 0.20f, 0.19f, 0.78f};
            sm.endColor = {0.18f, 0.18f, 0.18f, 0.0f};
            sm.maxLifetime = NextRandom(0.85f, 1.45f);
            sm.lifetime = sm.maxLifetime;
            SpawnParticle(sm);
        }
    }

    // Flying sparks
    const Texture* spTex = (m_sparksMetalTex.GetId() != 0) ? &m_sparksMetalTex : &m_glowCircleTex;
    if (spTex->GetId() != 0) {
        for (int i = 0; i < 10; ++i) {
            BillboardParticleVfx sp{};
            sp.texture = spTex;
            sp.position = pos + glm::vec3{0.0f, 0.25f, 0.0f};
            sp.velocity = {NextRandom(-6.0f, 6.0f), NextRandom(3.0f, 8.5f), NextRandom(-6.0f, 6.0f)};
            sp.gravity = 12.0f;
            sp.drag = 0.8f;
            sp.startSize = NextRandom(0.10f, 0.18f);
            sp.endSize = 0.03f;
            sp.rollRad = NextRandom(0.0f, 6.283185f);
            sp.rollSpeed = NextRandom(-8.0f, 8.0f);
            sp.startColor = {1.0f, 0.82f, 0.30f, 1.0f};
            sp.endColor = {1.0f, 0.30f, 0.05f, 0.0f};
            sp.maxLifetime = NextRandom(0.35f, 0.65f);
            sp.lifetime = sp.maxLifetime;
            sp.additive = true;
            SpawnParticle(sp);
        }
    }
}

void VfxSystem::FixedUpdate(float fixedDt) {
    m_tracers.ForEachActive([fixedDt](TracerVfx& t) {
        t.lifetime -= fixedDt;
        return t.lifetime > 0.0f;
    });

    m_muzzleFlashes.ForEachActive([fixedDt](MuzzleFlashVfx& f) {
        f.lifetime -= fixedDt;
        return f.lifetime > 0.0f;
    });

    m_casings.ForEachActive([fixedDt](ShellCasingVfx& c) {
        c.velocity.y -= 18.0f * fixedDt;
        c.position += c.velocity * fixedDt;
        if (c.position.y < 0.02f) {
            c.position.y = 0.02f;
            c.velocity.y = -c.velocity.y * 0.35f;
            c.velocity.x *= 0.65f;
            c.velocity.z *= 0.65f;
        }
        c.spin += 12.0f * fixedDt;
        c.lifetime -= fixedDt;
        return c.lifetime > 0.0f;
    });

    m_decals.ForEachActive([fixedDt](ImpactDecalVfx& d) {
        d.lifetime -= fixedDt;
        return d.lifetime > 0.0f;
    });

    m_particles.ForEachActive([fixedDt](BillboardParticleVfx& p) {
        p.velocity.y -= p.gravity * fixedDt;
        if (p.drag > 0.0f) {
            p.velocity *= std::max(0.0f, 1.0f - p.drag * fixedDt);
        }
        p.position += p.velocity * fixedDt;
        p.rollRad += p.rollSpeed * fixedDt;
        p.lifetime -= fixedDt;
        return p.lifetime > 0.0f;
    });

    m_flashLights.ForEachActive([fixedDt](FlashLightVfx& fl) {
        fl.lifetime -= fixedDt;
        return fl.lifetime > 0.0f;
    });
}

void VfxSystem::SubmitDraws(ForwardRenderer& renderer) const {
    // 1. Dynamic muzzle & explosion flash lights (fast vertex lights!)
    m_flashLights.ForEachActiveConst([&](const FlashLightVfx& fl) {
        const float frac = std::clamp(fl.lifetime / std::max(fl.maxLifetime, 0.001f), 0.0f, 1.0f);
        SceneLight sl{};
        sl.position = fl.position;
        sl.color = fl.color;
        sl.intensity = fl.intensity * frac;
        sl.range = fl.range;
        sl.vertexOnly = true;
        renderer.SubmitLight(sl);
    });

    // 2. Tracers & tumbling brass shell casings
    m_tracers.ForEachActiveConst([&](const TracerVfx& t) {
        const glm::vec3 diff = t.end - t.start;
        const float len = glm::length(diff);
        if (len < 0.05f) return;
        const glm::vec3 mid = (t.start + t.end) * 0.5f;
        const float thickness = 0.015f * (t.lifetime / t.maxLifetime);
        renderer.Submit({
            .mesh = &m_boxMesh,
            .texture = &m_whiteTex,
            .model = BuildOrientedTransform(mid, diff / len, {thickness, thickness, len}),
            .tint = t.color
        });
    });

    m_casings.ForEachActiveConst([&](const ShellCasingVfx& c) {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), c.position);
        m = glm::rotate(m, c.spin, glm::vec3{1.0f, 0.6f, 0.3f});
        m = glm::scale(m, glm::vec3{0.014f, 0.014f, 0.042f});
        renderer.Submit({
            .mesh = &m_boxMesh,
            .texture = &m_whiteTex,
            .model = m,
            .tint = {0.86f, 0.70f, 0.25f, 1.0f}
        });
    });

    // 3. Textured Additive Muzzle Flashes (2-Plane: Center FrontRear + Slightly Larger Sparks)
    m_muzzleFlashes.ForEachActiveConst([&](const MuzzleFlashVfx& f) {
        const float frac = std::clamp(f.lifetime / std::max(f.maxLifetime, 0.001f), 0.0f, 1.0f);
        const int v = std::clamp(f.variant, 0, 2);
        const Texture* frontTex = (m_mfFrontTex[v].GetId() != 0) ? &m_mfFrontTex[v] : &m_whiteTex;
        const Texture* sparkTex = (m_mfSparksTex[v].GetId() != 0) ? &m_mfSparksTex[v] : nullptr;

        const float baseSize = f.scale * (0.78f + 0.32f * frac);

        // Plane 1: Center starburst (WFXM_T_MF FrontRear RIFLE1..3)
        VfxDrawCommand frontCmd{};
        frontCmd.texture = frontTex;
        frontCmd.position = f.position;
        frontCmd.size = {baseSize, baseSize};
        frontCmd.rollRad = f.rollRad;
        frontCmd.tint = {1.0f, 0.82f, 0.40f, frac};
        frontCmd.billboard = true;
        frontCmd.additive = true;
        frontCmd.isViewmodel = f.isViewmodel;
        renderer.SubmitVfx(frontCmd);

        // Plane 2: Slightly larger outer sparks plane (WFXM_T_MF Sparks RIFLE1..3)
        if (sparkTex) {
            const float sparkSize = baseSize * 1.42f;
            VfxDrawCommand spCmd{};
            spCmd.texture = sparkTex;
            spCmd.position = f.position + (f.isViewmodel ? glm::vec3{0.0f, 0.0f, -0.015f} : glm::vec3{0.0f});
            spCmd.size = {sparkSize, sparkSize};
            spCmd.rollRad = f.rollRad + 0.65f;
            spCmd.tint = {1.0f, 0.88f, 0.55f, frac * 0.90f};
            spCmd.billboard = true;
            spCmd.additive = true;
            spCmd.isViewmodel = f.isViewmodel;
            renderer.SubmitVfx(spCmd);
        }
    });

    // 4. Per-Material Surface-Aligned Bullet-Hole Decals (2x2 sprite sheet -> 1 tile per hole)
    m_decals.ForEachActiveConst([&](const ImpactDecalVfx& d) {
        const Texture* decalTex = &m_decalGenericTex;
        switch (d.surfaceType) {
            case physics::SurfaceType::Concrete: decalTex = &m_decalConcreteTex; break;
            case physics::SurfaceType::Metal:    decalTex = &m_decalMetalTex; break;
            case physics::SurfaceType::Wood:     decalTex = &m_decalWoodTex; break;
            default:                             decalTex = &m_decalGenericTex; break;
        }
        const bool hasSheet = (decalTex->GetId() != 0);
        if (!hasSheet) decalTex = &m_whiteTex;

        glm::vec3 rAxis, uAxis;
        BuildTangentBasis(d.normal, d.rollRad, rAxis, uAxis);
        const float fade = std::clamp(d.lifetime / 1.5f, 0.0f, 1.0f);
        VfxDrawCommand dc{};
        dc.texture = decalTex;
        dc.position = d.position;
        dc.right = rAxis;
        dc.up = uAxis;
        dc.size = {d.scale, d.scale};
        dc.tint = {d.color.r, d.color.g, d.color.b, d.color.a * fade};
        if (hasSheet) {
            const int tile = d.tileIndex & 3;
            dc.uvRect = {static_cast<float>(tile & 1) * 0.5f, static_cast<float>((tile >> 1) & 1) * 0.5f, 0.5f, 0.5f};
        }
        dc.billboard = false;
        dc.additive = false;
        dc.isViewmodel = false;
        renderer.SubmitVfx(dc);
    });

    // 5. Pooled Billboard & Flipbook Particles (Blood 3x3, Sparks, Smoke, Debris, Explosions)
    m_particles.ForEachActiveConst([&](const BillboardParticleVfx& p) {
        if (!p.texture || p.texture->GetId() == 0) return;
        const float ageFrac = 1.0f - std::clamp(p.lifetime / std::max(p.maxLifetime, 0.001f), 0.0f, 1.0f);
        const float sz = glm::mix(p.startSize, p.endSize, ageFrac);
        const glm::vec4 col = glm::mix(p.startColor, p.endColor, ageFrac);

        glm::vec4 uvRect{0.0f, 0.0f, 1.0f, 1.0f};
        if (p.flipCols > 1 || p.flipRows > 1) {
            const int totalFrames = p.flipCols * p.flipRows;
            const int frame = std::clamp(static_cast<int>(ageFrac * static_cast<float>(totalFrames)), 0, totalFrames - 1);
            const int colIdx = frame % p.flipCols;
            const int rowIdx = frame / p.flipCols;
            const float cw = 1.0f / static_cast<float>(p.flipCols);
            const float ch = 1.0f / static_cast<float>(p.flipRows);
            uvRect = {static_cast<float>(colIdx) * cw, static_cast<float>(rowIdx) * ch, cw, ch};
        }

        VfxDrawCommand pc{};
        pc.texture = p.texture;
        pc.position = p.position;
        pc.size = {sz, sz};
        pc.rollRad = p.rollRad;
        pc.tint = col;
        pc.uvRect = uvRect;
        pc.billboard = true;
        pc.additive = p.additive;
        pc.isViewmodel = false;
        renderer.SubmitVfx(pc);
    });
}

} // namespace fps::renderer
