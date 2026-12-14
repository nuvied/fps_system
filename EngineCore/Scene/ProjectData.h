#pragma once

#include <string>
#include <vector>

namespace fps::scene {

struct SceneEntry {
    std::string name = "MainScene";
    std::string jsonPath = "Assets/Levels/main_scene.json";
    std::string packedPath = "Assets/Packed/main_scene.fpsbin";
};

struct ProjectData {
    std::string name = "FPS Project";
    std::string projectFilePath = "project.fpsproj.json";
    std::string assetsDir = "Assets";
    std::string hudUiPath = "Assets/UI/hud.ui.json";
    int startSceneIndex = 0;
    std::vector<SceneEntry> scenes;
};

ProjectData CreateDefaultProject(const std::string& projectDir, const std::string& projectName);
bool SaveProjectJson(const std::string& path, const ProjectData& project);
bool LoadProjectJson(const std::string& path, ProjectData& outProject);

} // namespace fps::scene
