#pragma once

#include "Core/FixedTimestep.h"
#include "Platform/InputSystem.h"
#include "Platform/Window.h"

#include <string>

namespace fps::core {

struct ApplicationConfig {
    std::string title = "FPS Engine";
    int width = 1280;
    int height = 720;
    double fixedHz = 120.0;
    bool vsync = true;
};

class Application {
public:
    explicit Application(ApplicationConfig config = {});
    virtual ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    int Run();
    void RequestQuit() { m_running = false; }

protected:
    virtual bool OnInit() = 0;
    virtual void OnFixedUpdate(float fixedDt) = 0;
    virtual void OnRender(float alpha) = 0;
    virtual void OnResize(int width, int height) {}
    virtual void OnShutdown() {}

    platform::Window& GetWindow() { return m_window; }
    const platform::Window& GetWindow() const { return m_window; }
    platform::InputSystem& GetInput() { return m_input; }
    const platform::InputSystem& GetInput() const { return m_input; }
    float GetCurrentFps() const { return m_fps; }
    float GetFrameTimeMs() const { return m_frameMs; }

private:
    ApplicationConfig m_config;
    platform::Window m_window;
    platform::InputSystem m_input;
    FixedTimestep m_timestep;
    bool m_running = false;
    float m_fps = 0.0f;
    float m_frameMs = 0.0f;
};

} // namespace fps::core
