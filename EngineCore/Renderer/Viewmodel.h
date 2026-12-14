#pragma once

#include "Assets/Animator.h"
#include "Renderer/Mesh.h"
#include "Renderer/Texture.h"
#include "Shooting/WeaponStateMachine.h"

#include <glm/vec3.hpp>
#include <string>

namespace fps::scene {
class ModelManager;
}

namespace fps::renderer {

class ForwardRenderer;
class MaterialManager;

class Viewmodel {
public:
    bool Initialize();
    void Destroy();

    // Advances custom FBX/glTF weapon skeleton animations (Idle / Fire / Reload / Equip)
    void Update(float dt,
                const shooting::WeaponStateMachine& weapons,
                scene::ModelManager& models);

    // Submits either the weapon's custom FBX/glTF rigged model (if configured) or procedural fallback cubes
    void SubmitDraws(ForwardRenderer& renderer,
                     const shooting::WeaponStateMachine& weapons,
                     scene::ModelManager* models = nullptr,
                     MaterialManager* materials = nullptr) const;

private:
    Texture m_metalTex;
    Texture m_armTex;

    Mesh m_armMesh;
    Mesh m_pistolSlide;
    Mesh m_pistolGrip;
    Mesh m_rifleReceiver;
    Mesh m_rifleBarrel;
    Mesh m_rifleMag;
    Mesh m_sniperBody;
    Mesh m_sniperBarrel;
    Mesh m_sniperScope;

    // Custom rigged FBX/glTF viewmodel animation state
    assets::Animator m_animator;
    std::string m_boundModelKey;
    int m_lastSlot = -1;
    int m_lastAmmoInMag = -1;
    shooting::WeaponState m_lastState = shooting::WeaponState::Idle;
    float m_oneShotTimer = 0.0f;
};

} // namespace fps::renderer
