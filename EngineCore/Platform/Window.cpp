#include "Platform/Window.h"
#include "Core/Log.h"

#include <SDL3/SDL.h>

namespace fps::platform {

Window::~Window() {
    Destroy();
}

bool Window::Create(const char* title, int width, int height, bool vsync) {
#if defined(FPS_USE_GLES3)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#if defined(FPS_PLATFORM_ANDROID) || defined(FPS_PLATFORM_IOS)
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    flags |= SDL_WINDOW_FULLSCREEN;
#else
    flags |= SDL_WINDOW_RESIZABLE;
#endif

    m_window = SDL_CreateWindow(title, width, height, flags);
    if (!m_window) {
        FPS_LOG_ERROR("SDL_CreateWindow failed: %s", SDL_GetError());
        return false;
    }

    m_glContext = SDL_GL_CreateContext(m_window);
    if (!m_glContext) {
        FPS_LOG_ERROR("SDL_GL_CreateContext failed: %s", SDL_GetError());
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
        return false;
    }

    SDL_GL_MakeCurrent(m_window, m_glContext);
    SDL_GL_SetSwapInterval(vsync ? 1 : 0);

    int dw = 0;
    int dh = 0;
    GetDrawableSize(dw, dh);
    FPS_LOG_INFO("Created window (%dx%d drawable)", dw, dh);
    return true;
}

void Window::Destroy() {
    if (m_glContext) {
        SDL_GL_DestroyContext(m_glContext);
        m_glContext = nullptr;
    }
    if (m_window) {
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
    }
}

void Window::SwapBuffers() {
    if (m_window) {
        SDL_GL_SwapWindow(m_window);
    }
}

void Window::GetDrawableSize(int& outWidth, int& outHeight) const {
    if (m_window) {
        SDL_GetWindowSizeInPixels(m_window, &outWidth, &outHeight);
    } else {
        outWidth = 0;
        outHeight = 0;
    }
}

void Window::SetRelativeMouseMode(bool enabled) {
#if defined(FPS_PLATFORM_ANDROID) || defined(FPS_PLATFORM_IOS)
    (void)enabled;
    m_relativeMouse = false;
#else
    if (m_window) {
        SDL_SetWindowRelativeMouseMode(m_window, enabled);
        m_relativeMouse = enabled;
    }
#endif
}

} // namespace fps::platform
