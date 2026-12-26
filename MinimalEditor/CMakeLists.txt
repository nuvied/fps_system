add_library(ImGuiEditorLib STATIC
    ${FPS_IMGUI_DIR}/imgui.cpp
    ${FPS_IMGUI_DIR}/imgui_draw.cpp
    ${FPS_IMGUI_DIR}/imgui_tables.cpp
    ${FPS_IMGUI_DIR}/imgui_widgets.cpp
    ${FPS_IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${FPS_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    ${FPS_IMGUIZMO_DIR}/src/ImGuizmo.cpp
)

target_include_directories(ImGuiEditorLib
    PUBLIC
        ${FPS_IMGUI_DIR}
        ${FPS_IMGUI_DIR}/backends
        ${FPS_IMGUIZMO_DIR}/src
)

target_link_libraries(ImGuiEditorLib
    PUBLIC
        SDL3::SDL3-static
)

add_executable(MinimalEditor
    src/EditorApp.h
    src/EditorApp.cpp
    src/main.cpp
)

target_link_libraries(MinimalEditor
    PRIVATE
        EngineCore
        ImGuiEditorLib
)

if(WIN32)
    target_sources(MinimalEditor PRIVATE res/app.rc)
    target_link_libraries(MinimalEditor PRIVATE dbghelp)
endif()

add_custom_command(TARGET MinimalEditor POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/Assets
        $<TARGET_FILE_DIR:MinimalEditor>/Assets
)
