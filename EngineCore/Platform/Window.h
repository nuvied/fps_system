#pragma once

struct SDL_Window;
struct SDL_GLContextState;
using SDL_GLContext = SDL_GLContextState*;

namespace fps::platform {

class Window {
public:
    Window() = default;
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool Create(const char* title, int width, int height, bool vsync);
    void Destroy();

    void SwapBuffers();
    void GetDrawableSize(int& outWidth, int& outHeight) const;
    void SetRelativeMouseMode(bool enabled);
    [[nodiscard]] bool IsRelativeMouseMode() const { return m_relativeMouse; }
    [[nodiscard]] SDL_Window* GetHandle() const { return m_window; }
    [[nodiscard]] SDL_GLContext GetGLContext() const { return m_glContext; }

private:
    SDL_Window* m_window = nullptr;
    SDL_GLContext m_glContext = nullptr;
    bool m_relativeMouse = false;
};

} // namespace fps::platform
