cmake_minimum_required(VERSION 3.22)

project(FPSSystem VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FPS_BUILD_EDITOR "Build PC MinimalEditor" ON)
option(FPS_BUILD_SERVER "Build Standalone Headless GameServer" ON)

if(ANDROID OR IOS)
    set(FPS_BUILD_EDITOR OFF CACHE BOOL "Editor is PC-only" FORCE)
    set(FPS_BUILD_SERVER OFF CACHE BOOL "Dedicated server is PC/Linux-only" FORCE)
endif()

add_subdirectory(ThirdParty)
add_subdirectory(EngineCore)
add_subdirectory(GameRuntime)

if(FPS_BUILD_EDITOR)
    add_subdirectory(MinimalEditor)
endif()

if(FPS_BUILD_SERVER)
    add_subdirectory(GameServer)
endif()
