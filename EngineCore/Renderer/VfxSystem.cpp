#include "Renderer/VfxSystem.h"
#include "Core/EventBus.h"
#include "Core/Events.h"
#include "Renderer/ForwardRenderer.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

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

} // namespace

VfxSystem::VfxSystem()
    : m_tracers(64)
    , m_muzzleFlashes(16)
    , m_casings(64)
    , m_decals(96) {}

float VfxSystem::NextRandom(float minVal, float maxVal) {
    uint32_t x = m_rngState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rngState = x;
    const float u = static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    return minVal + (maxVal - minVal) * u;
}

bool VfxSystem::Initialize() {
    Destroy();
    const uint8_t whitePx[4] = {255, 255, 255, 255};
    m_whiteTex.CreateRGBA8(1, 1, whitePx, false);
    m_boxMesh = Mesh::CreateBox({1.0f, 1.0f, 1.0f}, 1.0f);
    return true;
}

void VfxSystem::Destroy() {
    Reset();
    m_boxMesh.Destroy();
    m_whiteTex.Destroy();
}

void VfxSystem::Reset() {
    m_tracers.Clear();
    m_muzzleFlashes.Clear();
    m_casings.Clear();
    m_decals.Clear();
}

void VfxSystem::BindEvents(core::EventBus& bus) {
    bus.Subscribe<core::WeaponFiredEvent>([this](const core::WeaponFiredEvent& e) {
        const glm::vec3 endPt = e.hasHitPoint ? e.hitPoint : (e.origin + e.direction * 45.0f);
        if (e.isPlayer) {
            const glm::vec3 worldUp = (std::abs(e.direction.y) > 0.95f) ? glm::vec3{1.0f, 0.0f, 0.0f} : glm::vec3{0.0f, 1.0f, 0.0f};
            const glm::vec3 right = glm::normalize(glm::cross(e.direction, worldUp));
            const glm::vec3 up = glm::cross(right, e.direction);
            const glm::vec3 muzzleStart = e.origin + right * 0.14f - up * 0.09f + e.direction * 0.45f;
            SpawnTracer(muzzleStart, endPt, false);
            SpawnMuzzleFlash({0.10f, -0.09f, -0.52f}, true);
            SpawnShellCasing(e.origin + right * 0.22f - up * 0.12f + e.direction * 0.25f, right, up);
        } else {
            SpawnTracer(e.origin, endPt, true);
            SpawnMuzzleFlash(e.origin, false);
        }
    });

    bus.Subscribe<core::HitConfirmedEvent>([this](const core::HitConfirmedEvent& e) {
        SpawnImpactDecal(e.hitPoint, e.hitNormal, e.isHitbox, e.isHeadshot);
    });
}

void VfxSystem::SpawnTracer(const glm::vec3& start, const glm::vec3& end, bool isEnemy) {
    if (TracerVfx* t = m_tracers.Acquire()) {
        t->start = start;
        t->end = end;
        t->color = isEnemy ? glm::vec4{1.0f, 0.35f, 0.2f, 1.0f} : glm::vec4{1.0f, 0.92f, 0.45f, 1.0f};
        t->maxLifetime = isEnemy ? 0.10f : 0.06f;
        t->lifetime = t->maxLifetime;
    }
}

void VfxSystem::SpawnMuzzleFlash(const glm::vec3& pos, bool isViewmodel) {
    if (MuzzleFlashVfx* f = m_muzzleFlashes.Acquire()) {
        f->position = pos;
        f->scale = isViewmodel ? NextRandom(0.065f, 0.095f) : NextRandom(0.18f, 0.26f);
        f->lifetime = 0.035f;
        f->isViewmodel = isViewmodel;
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

void VfxSystem::SpawnImpactDecal(const glm::vec3& pos, const glm::vec3& normal, bool isHitbox, bool isHeadshot) {
    if (ImpactDecalVfx* d = m_decals.Acquire()) {
        d->position = pos + normal * 0.015f;
        d->normal = normal;
        if (isHeadshot) {
            d->color = {0.95f, 0.12f, 0.12f, 1.0f};
            d->scale = 0.12f;
        } else if (isHitbox) {
            d->color = {0.95f, 0.45f, 0.12f, 1.0f};
            d->scale = 0.10f;
        } else {
            d->color = {0.14f, 0.15f, 0.17f, 1.0f};
            d->scale = 0.11f;
        }
        d->lifetime = isHitbox ? 2.5f : 10.0f;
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
}

void VfxSystem::SubmitDraws(ForwardRenderer& renderer) const {
    m_tracers.ForEachActiveConst([&](const TracerVfx& t) {
        const glm::vec3 diff = t.end - t.start;
        const float len = glm::length(diff);
        if (len < 0.05f) return;
        const glm::vec3 mid = (t.start + t.end) * 0.5f;
        const float thickness = 0.018f * (t.lifetime / t.maxLifetime);
        renderer.Submit({
            .mesh = &m_boxMesh,
            .texture = &m_whiteTex,
            .model = BuildOrientedTransform(mid, diff / len, {thickness, thickness, len}),
            .tint = t.color
        });
    });

    m_muzzleFlashes.ForEachActiveConst([&](const MuzzleFlashVfx& f) {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), f.position);
        m = glm::rotate(m, f.lifetime * 90.0f, glm::vec3{0.0f, 0.0f, 1.0f});
        m = glm::scale(m, glm::vec3{f.scale});
        const DrawCommand cmd{
            .mesh = &m_boxMesh,
            .texture = &m_whiteTex,
            .model = m,
            .tint = {1.0f, 0.82f, 0.30f, 1.0f}
        };
        if (f.isViewmodel) {
            renderer.SubmitViewmodel(cmd);
        } else {
            renderer.Submit(cmd);
        }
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

    m_decals.ForEachActiveConst([&](const ImpactDecalVfx& d) {
        renderer.Submit({
            .mesh = &m_boxMesh,
            .texture = &m_whiteTex,
            .model = BuildOrientedTransform(d.position, d.normal, {d.scale, d.scale, 0.01f}),
            .tint = d.color
        });
    });
}

} // namespace fps::renderer
