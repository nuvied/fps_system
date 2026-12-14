#include "Core/Application.h"
#include "Core/Log.h"
#include "Renderer/GLApi.h"

#include <SDL3/SDL.h>

namespace fps::core {

Application::Application(ApplicationConfig config)
    : m_config(std::move(config))
    , m_timestep(m_config.fixedHz) {}

Application::~Application() = default;

int Application::Run() {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD | SDL_INIT_SENSOR)) {
        FPS_LOG_ERROR("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }

    if (!m_window.Create(m_config.title.c_str(), m_config.width, m_config.height, m_config.vsync)) {
        FPS_LOG_ERROR("Failed to create SDL window / GL context");
        SDL_Quit();
        return 1;
    }

    if (!renderer::LoadGLFunctions()) {
        FPS_LOG_ERROR("Failed to load OpenGL functions");
        m_window.Destroy();
        SDL_Quit();
        return 1;
    }

    m_window.SetRelativeMouseMode(true);
    m_input.InitializeSensors();

    if (!OnInit()) {
        FPS_LOG_ERROR("Application OnInit failed");
        OnShutdown();
        m_window.Destroy();
        SDL_Quit();
        return 1;
    }

    m_running = true;
    uint64_t prevTicks = SDL_GetPerformanceCounter();
    const double perfFreq = static_cast<double>(SDL_GetPerformanceFrequency());

    double fpsTimer = 0.0;
    int fpsFrames = 0;

    while (m_running) {
        const uint64_t nowTicks = SDL_GetPerformanceCounter();
        const double frameDt = static_cast<double>(nowTicks - prevTicks) / perfFreq;
        prevTicks = nowTicks;
        m_frameMs = m_frameMs * 0.9f + static_cast<float>(frameDt * 1000.0) * 0.1f;

        fpsTimer += frameDt;
        ++fpsFrames;
        if (fpsTimer >= 1.0) {
            m_fps = static_cast<float>(static_cast<double>(fpsFrames) / fpsTimer);
            fpsTimer = 0.0;
            fpsFrames = 0;
        }

        m_input.BeginFrame();

        SDL_Event evt;
        while (SDL_PollEvent(&evt)) {
            if (evt.type == SDL_EVENT_QUIT) {
                m_running = false;
            } else if (evt.type == SDL_EVENT_WINDOW_RESIZED ||
                       evt.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                int w = 0;
                int h = 0;
                m_window.GetDrawableSize(w, h);
                OnResize(w, h);
            } else {
                m_input.ProcessEvent(evt, m_window);
            }
        }

        m_input.EndFramePoll();

        if (m_input.GetState().pausePressed) {
            const bool captured = !m_window.IsRelativeMouseMode();
            m_window.SetRelativeMouseMode(captured);
        }

        m_timestep.AddFrameTime(frameDt);
        const float fixedDt = m_timestep.GetFixedDt();
        while (m_timestep.ShouldStep()) {
            OnFixedUpdate(fixedDt);
            m_input.ConsumeFixedStepActions();
        }

        OnRender(m_timestep.GetAlpha());
        m_window.SwapBuffers();
    }

    OnShutdown();
    m_input.ShutdownSensors();
    m_window.Destroy();
    SDL_Quit();
    return 0;
}

} // namespace fps::core
