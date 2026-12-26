#include "Shooting/WeaponStateMachine.h"
#include "Core/Log.h"

#include <glm/common.hpp>
#include <algorithm>

namespace fps::shooting {

void WeaponStateMachine::ClearWeapons() {
    m_weapons.clear();
    m_activeSlot = -1;
    m_pendingSlot = -1;
    m_state = WeaponState::Idle;
    m_stateTimer = 0.0f;
    m_stateDuration = 0.0f;
    m_fireCooldown = 0.0f;
    m_adsAlpha = 0.0f;
    m_isEmptyReload = false;
    m_recoil.Reset();
    m_ballistics.Reset();
}

void WeaponStateMachine::AddWeapon(WeaponConfig config) {
    WeaponInstance inst;
    inst.ammoInMag = config.ammo.magSize;
    inst.reserveAmmo = config.ammo.magSize * 4;
    inst.config = std::move(config);
    m_weapons.push_back(std::move(inst));
    if (m_activeSlot < 0) {
        EquipSlot(0, true);
    }
}

void WeaponStateMachine::RefillAllAmmo() {
    for (auto& w : m_weapons) {
        w.reserveAmmo = w.config.ammo.magSize * 4;
        if (w.ammoInMag == 0) {
            w.ammoInMag = w.config.ammo.magSize;
        }
    }
}

void WeaponStateMachine::ResetAllWeaponsFull() {
    for (auto& w : m_weapons) {
        w.ammoInMag = w.config.ammo.magSize;
        w.reserveAmmo = w.config.ammo.magSize * 4;
    }
    m_state = WeaponState::Idle;
    m_stateTimer = 0.0f;
    m_stateDuration = 0.0f;
    m_fireCooldown = 0.0f;
    m_adsAlpha = 0.0f;
    m_isEmptyReload = false;
    m_recoil.Reset();
}

bool WeaponStateMachine::EquipSlot(int slotIndex, bool instant) {
    if (slotIndex < 0 || slotIndex >= static_cast<int>(m_weapons.size())) {
        return false;
    }
    if (slotIndex == m_activeSlot && m_pendingSlot < 0) {
        return false;
    }

    if (instant || m_activeSlot < 0) {
        m_activeSlot = slotIndex;
        m_pendingSlot = -1;
        m_state = WeaponState::Idle;
        m_stateTimer = 0.0f;
        m_stateDuration = 0.0f;
        m_fireCooldown = 0.0f;
        m_adsAlpha = 0.0f;
        m_isEmptyReload = false;
        m_recoil.Reset();
        return true;
    }

    m_pendingSlot = slotIndex;
    m_state = WeaponState::Unequipping;
    m_stateDuration = std::max(m_weapons[m_activeSlot].config.handling.unequipTimeSec, 0.05f);
    m_stateTimer = m_stateDuration;
    return true;
}

void WeaponStateMachine::BeginReload(WeaponInstance& weapon, WeaponStepOutput& out) {
    if (weapon.ammoInMag >= weapon.config.ammo.magSize || weapon.reserveAmmo <= 0) {
        return;
    }
    const bool isEmpty = (weapon.ammoInMag <= 0);
    m_isEmptyReload = isEmpty;
    m_state = WeaponState::Reloading;
    m_stateDuration = isEmpty ? weapon.config.ammo.emptyReloadSec : weapon.config.ammo.tacticalReloadSec;
    m_stateDuration = std::max(m_stateDuration, 0.1f);
    m_stateTimer = m_stateDuration;
    out.startedReload = true;
    FPS_LOG_INFO("[%s] Reloading (%s, %.2fs)...", weapon.config.name.c_str(), isEmpty ? "empty" : "tactical", m_stateDuration);
}

WeaponStepOutput WeaponStateMachine::FixedUpdate(float fixedDt,
                                                 const platform::InputState& input,
                                                 const physics::PhysicsWorld& physics,
                                                 const glm::vec3& muzzleOrigin,
                                                 const glm::vec3& aimForward,
                                                 const glm::vec3& aimRight,
                                                 const glm::vec3& aimUp,
                                                 float playerHorizSpeed,
                                                 bool playerGrounded) {
    WeaponStepOutput out{};

    // Always step active projectiles
    out.hitCount = m_ballistics.FixedUpdate(physics, fixedDt, out.hits.data(), WeaponStepOutput::kMaxHitsPerStep);

    if (!HasActiveWeapon()) {
        return out;
    }

    // Handle weapon switch request
    if (input.weaponSwitch >= 0 && input.weaponSwitch < static_cast<int>(m_weapons.size()) &&
        input.weaponSwitch != m_activeSlot && m_state != WeaponState::Unequipping) {
        EquipSlot(input.weaponSwitch, false);
    }

    WeaponInstance& active = m_weapons[m_activeSlot];
    const WeaponConfig& cfg = active.config;

    m_recoil.FixedUpdate(fixedDt, cfg.recoil);
    m_fireCooldown = std::max(0.0f, m_fireCooldown - fixedDt);

    // State timers
    if (m_state == WeaponState::Unequipping) {
        m_adsAlpha = std::max(0.0f, m_adsAlpha - fixedDt / std::max(cfg.handling.adsTimeSec, 0.05f));
        m_stateTimer -= fixedDt;
        if (m_stateTimer <= 0.0f && m_pendingSlot >= 0) {
            m_activeSlot = m_pendingSlot;
            m_pendingSlot = -1;
            m_state = WeaponState::Equipping;
            m_stateDuration = std::max(m_weapons[m_activeSlot].config.handling.equipTimeSec, 0.05f);
            m_stateTimer = m_stateDuration;
            m_fireCooldown = 0.0f;
            m_recoil.Reset();
            out.switchedWeapon = true;
            FPS_LOG_INFO("Switched to %s (%d/%d)",
                         m_weapons[m_activeSlot].config.name.c_str(),
                         m_weapons[m_activeSlot].ammoInMag,
                         m_weapons[m_activeSlot].config.ammo.magSize);
        }
        m_currentSpreadDeg = m_recoil.ComputeSpreadDegrees(m_weapons[m_activeSlot].config.recoil, m_adsAlpha, playerHorizSpeed, playerGrounded);
        return out;
    }

    if (m_state == WeaponState::Equipping) {
        m_adsAlpha = 0.0f;
        m_stateTimer -= fixedDt;
        if (m_stateTimer <= 0.0f) {
            m_state = WeaponState::Idle;
            m_stateTimer = 0.0f;
        }
        m_currentSpreadDeg = m_recoil.ComputeSpreadDegrees(cfg.recoil, m_adsAlpha, playerHorizSpeed, playerGrounded);
        return out;
    }

    if (m_state == WeaponState::Reloading) {
        m_adsAlpha = std::max(0.0f, m_adsAlpha - fixedDt / std::max(cfg.handling.adsTimeSec, 0.05f));
        m_stateTimer -= fixedDt;
        if (m_stateTimer <= 0.0f) {
            const int needed = cfg.ammo.magSize - active.ammoInMag;
            const int take = std::min(needed, active.reserveAmmo);
            active.ammoInMag += take;
            active.reserveAmmo -= take;
            m_state = WeaponState::Idle;
            m_stateTimer = 0.0f;
            m_isEmptyReload = false;
            out.finishedReload = true;
            FPS_LOG_INFO("[%s] Reload complete (%d / %d)", cfg.name.c_str(), active.ammoInMag, active.reserveAmmo);
        }
        m_currentSpreadDeg = m_recoil.ComputeSpreadDegrees(cfg.recoil, m_adsAlpha, playerHorizSpeed, playerGrounded);
        return out;
    }

    // Manual reload
    if (input.reloadPressed && active.ammoInMag < cfg.ammo.magSize) {
        BeginReload(active, out);
        return out;
    }

    // ADS transition
    const float adsRate = 1.0f / std::max(cfg.handling.adsTimeSec, 0.05f);
    if (input.adsHeld) {
        m_adsAlpha = std::min(1.0f, m_adsAlpha + adsRate * fixedDt);
    } else {
        m_adsAlpha = std::max(0.0f, m_adsAlpha - adsRate * fixedDt);
    }

    m_currentSpreadDeg = m_recoil.ComputeSpreadDegrees(cfg.recoil, m_adsAlpha, playerHorizSpeed, playerGrounded);

    // Firing gate (deterministic semi vs auto)
    const bool wantsFire = (cfg.fireMode == FireMode::Auto) ? input.fireHeld : input.firePressed;
    if (wantsFire && m_fireCooldown <= 0.0f) {
        if (active.ammoInMag <= 0) {
            if (active.reserveAmmo <= 0) {
                out.dryFired = true;
                m_fireCooldown = 0.25f;
            } else {
                BeginReload(active, out);
            }
            return out;
        }

        --active.ammoInMag;
        m_fireCooldown = 60.0f / std::max(cfg.ballistics.rpm, 1.0f);
        m_state = WeaponState::Firing;
        out.firedShot = true;

        const HitReport hit = m_ballistics.FireShot(
            physics,
            cfg.ballistics,
            muzzleOrigin,
            aimForward,
            aimRight,
            aimUp,
            m_currentSpreadDeg,
            m_recoil);

        if (hit.valid && out.hitCount < WeaponStepOutput::kMaxHitsPerStep) {
            out.hits[out.hitCount++] = hit;
        }

        m_recoil.ApplyShotKick(cfg.recoil, m_adsAlpha);

        // Auto-reload if magazine hit zero and trigger was just pulled again, or let player press R
        if (active.ammoInMag == 0) {
            FPS_LOG_INFO("[%s] Magazine empty (0/%d) - press R to reload", cfg.name.c_str(), cfg.ammo.magSize);
        }
    } else if (m_fireCooldown <= 0.0f) {
        m_state = (m_adsAlpha > 0.5f) ? WeaponState::ADS : WeaponState::Idle;
    }

    return out;
}

float WeaponStateMachine::GetStateProgress() const {
    if (m_stateDuration <= 0.0001f) {
        return 0.0f;
    }
    return std::clamp(1.0f - (m_stateTimer / m_stateDuration), 0.0f, 1.0f);
}

float WeaponStateMachine::GetCurrentFov(float baseFov) const {
    if (!HasActiveWeapon()) {
        return baseFov;
    }
    return glm::mix(baseFov, m_weapons[m_activeSlot].config.handling.adsFov, m_adsAlpha);
}

float WeaponStateMachine::GetMoveSpeedMultiplier() const {
    if (!HasActiveWeapon()) {
        return 1.0f;
    }
    const float baseMult = m_weapons[m_activeSlot].config.handling.moveSpeedMultiplier;
    return baseMult * glm::mix(1.0f, 0.72f, m_adsAlpha);
}

} // namespace fps::shooting
