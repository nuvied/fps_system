add_executable(GameServer
    src/main.cpp
)

target_link_libraries(GameServer PRIVATE EngineCore)
