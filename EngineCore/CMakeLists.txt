add_library(EngineCore STATIC
    Core/Log.h
    Core/Log.cpp
    Core/FixedTimestep.h
    Core/ObjectPool.h
    Core/EventBus.h
    Core/Events.h
    Core/ScreenEffects.h
    Core/Application.h
    Core/Application.cpp

    Audio/AudioSystem.h
    Audio/AudioSystem.cpp

    Assets/Skeleton.h
    Assets/AnimationBlender.h
    Assets/AnimationBlender.cpp
    Assets/AnimStateMachine.h
    Assets/AnimStateMachine.cpp
    Assets/AnimationRetargeter.h
    Assets/AnimationRetargeter.cpp
    Assets/Animator.h
    Assets/Animator.cpp
    Assets/ModelData.h
    Assets/ModelLoader.h
    Assets/ModelLoader.cpp
    ${FPS_UFBX_DIR}/ufbx.c

    Platform/Window.h
    Platform/Window.cpp
    Platform/InputState.h
    Platform/InputSystem.h
    Platform/InputSystem.cpp
    Platform/AimAssist.h
    Platform/AimAssist.cpp

    Renderer/GLApi.h
    Renderer/GLApi.cpp
    Renderer/Frustum.h
    Renderer/CompressedTexture.h
    Renderer/CompressedTexture.cpp
    Renderer/Shader.h
    Renderer/Shader.cpp
    Renderer/Texture.h
    Renderer/Texture.cpp
    Renderer/Material.h
    Renderer/Material.cpp
    Renderer/MaterialManager.h
    Renderer/MaterialManager.cpp
    Renderer/Mesh.h
    Renderer/Mesh.cpp
    Renderer/SkinnedMesh.h
    Renderer/SkinnedMesh.cpp
    Renderer/Model.h
    Renderer/Model.cpp
    Renderer/Camera.h
    Renderer/Camera.cpp
    Renderer/LightmapBaker.h
    Renderer/LightmapBaker.cpp
    ${FPS_XATLAS_DIR}/xatlas.cpp
    Renderer/ForwardRenderer.h
    Renderer/ForwardRenderer.cpp
    Renderer/Framebuffer.h
    Renderer/Framebuffer.cpp
    Renderer/Viewmodel.h
    Renderer/Viewmodel.cpp
    Renderer/VfxSystem.h
    Renderer/VfxSystem.cpp

    Physics/PhysicsLayers.h
    Physics/PhysicsWorld.h
    Physics/PhysicsWorld.cpp
    Physics/CharacterController.h
    Physics/CharacterController.cpp

    Shooting/WeaponConfig.h
    Shooting/WeaponConfig.cpp
    Shooting/RecoilSpring.h
    Shooting/RecoilSpring.cpp
    Shooting/Ballistics.h
    Shooting/Ballistics.cpp
    Shooting/WeaponStateMachine.h
    Shooting/WeaponStateMachine.cpp
    Shooting/GrenadeSystem.h
    Shooting/GrenadeSystem.cpp
    Shooting/WeaponAttachment.h
    Shooting/WeaponAttachment.cpp

    Gameplay/GameMode.h
    Gameplay/GameMode.cpp
    Gameplay/CampaignProgress.h
    Gameplay/CampaignProgress.cpp
    Gameplay/CampaignDataManager.h
    Gameplay/CampaignDataManager.cpp

    Scene/GrayboxScene.h
    Scene/GrayboxScene.cpp
    Scene/LevelData.h
    Scene/LevelData.cpp
    Scene/ProjectData.h
    Scene/ProjectData.cpp
    Scene/LevelScene.h
    Scene/LevelScene.cpp
    Scene/ModelManager.h
    Scene/ModelManager.cpp
    Scene/BlenderSceneImporter.h
    Scene/BlenderSceneImporter.cpp
    Scene/CombatSystem.h
    Scene/CombatSystem.cpp
    Scene/GameplaySystem.h
    Scene/GameplaySystem.cpp

    UI/UILayout.h
    UI/UILayout.cpp
    UI/SpriteAtlas.h
    UI/SpriteAtlas.cpp
    UI/UIRenderer.h
    UI/UIRenderer.cpp

    Navigation/NavMesh.h
    Navigation/NavMesh.cpp

    Network/NetProtocol.h
    Network/NetTransport.h
    Network/NetTransport.cpp
    Network/NetSession.h
    Network/NetSession.cpp
)

target_include_directories(EngineCore
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE
        ${FPS_CGLTF_DIR}
        ${FPS_UFBX_DIR}
        ${FPS_STB_DIR}
        ${FPS_XATLAS_DIR}
        ${FPS_ENET_DIR}/include
)

if(ANDROID)
    target_link_libraries(EngineCore
        PUBLIC
            SDL3::SDL3-shared
            glm::glm
            Jolt
            nlohmann_json::nlohmann_json
            RecastNavigation::Recast
            RecastNavigation::Detour
            enet
            GLESv3
            log
            android
    )
    target_compile_definitions(EngineCore PUBLIC FPS_PLATFORM_ANDROID=1 FPS_USE_GLES3=1)
elseif(IOS)
    target_link_libraries(EngineCore
        PUBLIC
            SDL3::SDL3-static
            glm::glm
            Jolt
            nlohmann_json::nlohmann_json
            RecastNavigation::Recast
            RecastNavigation::Detour
    )
    target_compile_definitions(EngineCore PUBLIC FPS_PLATFORM_IOS=1 FPS_USE_GLES3=1)
else()
    target_link_libraries(EngineCore
        PUBLIC
            SDL3::SDL3-static
            glm::glm
            Jolt
            nlohmann_json::nlohmann_json
            RecastNavigation::Recast
            RecastNavigation::Detour
            enet
    )
    if(WIN32)
        target_link_libraries(EngineCore PUBLIC opengl32 mfplat mfreadwrite mfuuid ws2_32 winmm)
        target_compile_definitions(EngineCore PUBLIC FPS_PLATFORM_WINDOWS=1 NOMINMAX WIN32_LEAN_AND_MEAN)
    else()
        find_package(OpenGL REQUIRED)
        target_link_libraries(EngineCore PUBLIC OpenGL::GL)
        target_compile_definitions(EngineCore PUBLIC FPS_PLATFORM_LINUX=1)
    endif()
endif()
