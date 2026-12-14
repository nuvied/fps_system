#include "Scene/ProjectData.h"
#include "Core/Log.h"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>

namespace fps::scene {

ProjectData CreateDefaultProject(const std::string& projectDir, const std::string& projectName) {
    namespace fs = std::filesystem;
    const fs::path root = projectDir.empty() ? fs::path(".") : fs::path(projectDir);
    std::error_code ec;
    fs::create_directories(root / "Assets" / "Levels", ec);
    fs::create_directories(root / "Assets" / "Packed", ec);
    fs::create_directories(root / "Assets" / "Materials", ec);
    fs::create_directories(root / "Assets" / "Textures", ec);
    fs::create_directories(root / "Assets" / "Models", ec);
    fs::create_directories(root / "Assets" / "UI", ec);
    fs::create_directories(root / "Assets" / "Weapons", ec);

    ProjectData proj;
    proj.name = projectName.empty() ? "New FPS Project" : projectName;
    proj.projectFilePath = (root / "project.fpsproj.json").string();
    proj.assetsDir = (root / "Assets").string();
    proj.hudUiPath = (root / "Assets" / "UI" / "hud.ui.json").string();
    proj.startSceneIndex = 0;
    proj.scenes.push_back({
        "FiringRange",
        (root / "Assets" / "Levels" / "firing_range.json").string(),
        (root / "Assets" / "Packed" / "firing_range.fpsbin").string()
    });
    return proj;
}

bool SaveProjectJson(const std::string& path, const ProjectData& project) {
    namespace fs = std::filesystem;
    const fs::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }

    nlohmann::json root;
    root["name"] = project.name;
    root["assets_dir"] = project.assetsDir;
    root["hud_ui_path"] = project.hudUiPath;
    root["start_scene_index"] = project.startSceneIndex;
    root["scenes"] = nlohmann::json::array();
    for (const auto& s : project.scenes) {
        root["scenes"].push_back({
            {"name", s.name},
            {"json_path", s.jsonPath},
            {"packed_path", s.packedPath}
        });
    }

    std::ofstream os(path);
    if (!os.is_open()) {
        FPS_LOG_ERROR("Failed to save project file: %s", path.c_str());
        return false;
    }
    os << root.dump(2);
    FPS_LOG_INFO("Saved project '%s' (%zu scenes) to %s", project.name.c_str(), project.scenes.size(), path.c_str());
    return true;
}

bool LoadProjectJson(const std::string& path, ProjectData& outProject) {
    std::ifstream is(path);
    if (!is.is_open()) {
        return false;
    }

    nlohmann::json root;
    try {
        is >> root;
    } catch (const std::exception& e) {
        FPS_LOG_ERROR("Project JSON parse error in %s: %s", path.c_str(), e.what());
        return false;
    }

    ProjectData proj;
    proj.projectFilePath = path;
    proj.name = root.value("name", "FPS Project");
    proj.assetsDir = root.value("assets_dir", "Assets");
    proj.hudUiPath = root.value("hud_ui_path", "Assets/UI/hud.ui.json");
    proj.startSceneIndex = root.value("start_scene_index", 0);

    if (root.contains("scenes") && root["scenes"].is_array()) {
        for (const auto& js : root["scenes"]) {
            SceneEntry s;
            s.name = js.value("name", "Scene");
            s.jsonPath = js.value("json_path", "");
            s.packedPath = js.value("packed_path", "");
            proj.scenes.push_back(std::move(s));
        }
    }

    if (!proj.scenes.empty()) {
        proj.startSceneIndex = std::clamp(proj.startSceneIndex, 0, static_cast<int>(proj.scenes.size()) - 1);
    } else {
        proj.startSceneIndex = 0;
    }

    outProject = std::move(proj);
    FPS_LOG_INFO("Opened project '%s' (%zu scenes) from %s", outProject.name.c_str(), outProject.scenes.size(), path.c_str());
    return true;
}

} // namespace fps::scene
