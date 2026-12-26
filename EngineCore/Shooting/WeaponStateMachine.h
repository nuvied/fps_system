#pragma once

#include "Platform/InputState.h"
#include "Shooting/Ballistics.h"
#include "Shooting/RecoilSpring.h"
#include "Shooting/WeaponConfig.h"

#include <glm/vec3.hpp>
#include <array>
#include <vector>

namespace fps::shooting {

enum class WeaponState {
    Idle,
    Firing,
    Reloading,
    Equipping,
    Unequipping,
    ADS
};

inline const char* GetWeaponStateName(WeaponState s) {
    switch (s) {
        case WeaponState::Idle:        return "Idle";
        case WeaponState::Firing:      return "Firing";
        case WeaponState::Reloading:   return "Reloading";
        case WeaponState::Equipping:   return "Equipping";
        case WeaponState::Unequipping: return "Unequipping";
        case WeaponState::ADS:         return "ADS";
    }
    return "Unknown";
}

struct WeaponInstance {
    WeaponConfig config{};
    int ammoInMag = 0;
    int reserveAmmo = 0;
};

struct WeaponStepOutput {
    static constexpr int kMaxHitsPerStep = 8;
    bool firedShot = false;
    bool dryFired = false;
    bool switchedWeapon = false;
    bool startedReload = false;
    bool finishedReload = false;
    int hitCount = 0;
    std::array<HitReport, kMaxHitsPerStep> hits{};
};

class WeaponStateMachine {
public:
    void ClearWeapons();
    void AddWeapon(WeaponConfig config);
    void RefillAllAmmo();
    void ResetAllWeaponsFull();
    bool EquipSlot(int slotIndex, bool instant = false);

    WeaponStepOutput FixedUpdate(float fixedDt,
                                 const platform::InputState& input,
                                 const physics::PhysicsWorld& physics,
                                 const glm::vec3& muzzleOrigin,
                                 const glm::vec3& aimForward,
                                 const glm::vec3& aimRight,
                                 const glm::vec3& aimUp,
                                 float playerHorizSpeed,
                                 bool playerGrounded);

    [[nodiscard]] bool HasActiveWeapon() const {
        return m_activeSlot >= 0 && m_activeSlot < static_cast<int>(m_weapons.size());
    }
    [[nodiscard]] const WeaponInstance& GetActiveWeapon() const { return m_weapons[m_activeSlot]; }
    [[nodiscard]] int GetWeaponCount() const { return static_cast<int>(m_weapons.size()); }
    [[nodiscard]] WeaponConfig* GetMutableWeaponConfig(int slotIndex) {
        if (slotIndex < 0 || slotIndex >= static_cast<int>(m_weapons.size())) return nullptr;
        return &m_weapons[slotIndex].config;
    }
    [[nodiscard]] int GetActiveSlot() const { return m_activeSlot; }
    [[nodiscard]] WeaponState GetState() const { return m_state; }
    [[nodiscard]] bool IsEmptyReload() const { return m_isEmptyReload; }
    [[nodiscard]] float GetAdsAlpha() const { return m_adsAlpha; }
    [[nodiscard]] float GetStateProgress() const;
    [[nodiscard]] float GetCurrentFov(float baseFov) const;
    [[nodiscard]] float GetMoveSpeedMultiplier() const;
    [[nodiscard]] float GetCurrentSpreadDegrees() const { return m_currentSpreadDeg; }
    [[nodiscard]] glm::vec2 GetRecoilRadians() const { return m_recoil.GetRecoilRadians(); }
    [[nodiscard]] float GetViewmodelKick() const { return m_recoil.GetViewmodelKick(); }
    [[nodiscard]] const BallisticsSystem& GetBallistics() const { return m_ballistics; }

private:
    void BeginReload(WeaponInstance& weapon, WeaponStepOutput& out);

    std::vector<WeaponInstance> m_weapons;
    int m_activeSlot = -1;
    int m_pendingSlot = -1;

    WeaponState m_state = WeaponState::Idle;
    float m_stateTimer = 0.0f;
    float m_stateDuration = 0.0f;
    float m_fireCooldown = 0.0f;
    float m_adsAlpha = 0.0f;
    float m_currentSpreadDeg = 1.0f;
    bool m_isEmptyReload = false;

    RecoilSpring m_recoil;
    BallisticsSystem m_ballistics;
};

} // namespace fps::shooting
