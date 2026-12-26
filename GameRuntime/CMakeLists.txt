if(ANDROID)
    add_library(main SHARED
        src/main.cpp
    )
    target_link_libraries(main PRIVATE EngineCore)
else()
    add_executable(GameRuntime
        src/main.cpp
    )
    target_link_libraries(GameRuntime PRIVATE EngineCore)
    if(WIN32)
        target_sources(GameRuntime PRIVATE res/app.rc)
        target_link_libraries(GameRuntime PRIVATE dbghelp)
    endif()

    # Keep Assets/ synced alongside the executable so weapon JSONs load regardless of working directory
    add_custom_command(TARGET GameRuntime POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_SOURCE_DIR}/Assets
            $<TARGET_FILE_DIR:GameRuntime>/Assets
    )
endif()
