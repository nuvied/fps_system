include(FetchContent)

set(FETCHCONTENT_QUIET OFF)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "Allow older FetchContent CMakeLists on CMake 4+" FORCE)

# ------------------------------------------------------------------------------
# SDL3
# ------------------------------------------------------------------------------
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
if(ANDROID)
    # On Android, SDLActivity loads libSDL3.so or links statically into libmain.so.
    # Building SDL3 as SHARED on Android matches SDLActivity's default System.loadLibrary("SDL3").
    set(SDL_SHARED ON CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
endif()

FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.2.10
    GIT_SHALLOW    TRUE
)

# ------------------------------------------------------------------------------
# GLM
# ------------------------------------------------------------------------------
set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE
)

# ------------------------------------------------------------------------------
# Jolt Physics
# ------------------------------------------------------------------------------
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(USE_DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "" FORCE)
set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.2.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  Build
)

# ------------------------------------------------------------------------------
# nlohmann/json
# ------------------------------------------------------------------------------
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)

# ------------------------------------------------------------------------------
# Custom Asset Loaders: cgltf (glTF 2.0), ufbx (FBX), stb_image (PNG/JPG)
# ------------------------------------------------------------------------------
FetchContent_Declare(
    cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG        v1.14
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    ufbx
    GIT_REPOSITORY https://github.com/ufbx/ufbx.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)

# ------------------------------------------------------------------------------
# Recast & Detour (NavMesh Baking & Runtime Pathfinding)
# ------------------------------------------------------------------------------
set(RECASTNAVIGATION_DEMO OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_TESTS OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_STATIC ON CACHE BOOL "" FORCE)

FetchContent_Declare(
    recastnavigation
    GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
    GIT_TAG        v1.6.0
    GIT_SHALLOW    TRUE
)

# ------------------------------------------------------------------------------
# ENet (Lightweight Reliable/Unreliable UDP Networking — PC + Android NDK)
# ------------------------------------------------------------------------------
FetchContent_Declare(
    enet
    GIT_REPOSITORY https://github.com/lsalzman/enet.git
    GIT_TAG        v1.3.18
    GIT_SHALLOW    TRUE
)

# ------------------------------------------------------------------------------
# xatlas (Lightmap UV2 Unwrapping & Atlas Packing — vendored single-source)
# Source: https://github.com/jpcy/xatlas (MIT License)
# ------------------------------------------------------------------------------
set(FPS_XATLAS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/xatlas" CACHE PATH "xatlas source dir" FORCE)

FetchContent_MakeAvailable(SDL3 glm JoltPhysics nlohmann_json cgltf ufbx stb recastnavigation enet)
set(FPS_CGLTF_DIR "${cgltf_SOURCE_DIR}" CACHE PATH "cgltf source dir" FORCE)
set(FPS_UFBX_DIR "${ufbx_SOURCE_DIR}" CACHE PATH "ufbx source dir" FORCE)
set(FPS_STB_DIR "${stb_SOURCE_DIR}" CACHE PATH "stb source dir" FORCE)
set(FPS_ENET_DIR "${enet_SOURCE_DIR}" CACHE PATH "enet source dir" FORCE)

# ------------------------------------------------------------------------------
# PC Editor-Only Dependencies (NEVER linked by EngineCore or GameRuntime)
# ------------------------------------------------------------------------------
if(FPS_BUILD_EDITOR)
    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG        docking
        GIT_SHALLOW    TRUE
    )

    FetchContent_Declare(
        imguizmo
        GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
        GIT_TAG        master
        GIT_SHALLOW    TRUE
    )

    FetchContent_MakeAvailable(imgui imguizmo)
    set(FPS_IMGUI_DIR "${imgui_SOURCE_DIR}" CACHE PATH "Dear ImGui source dir" FORCE)
    set(FPS_IMGUIZMO_DIR "${imguizmo_SOURCE_DIR}" CACHE PATH "ImGuizmo source dir" FORCE)
endif()
