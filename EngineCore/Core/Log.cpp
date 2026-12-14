#include "Core/Log.h"

#include <SDL3/SDL_log.h>

namespace fps::core {

void LogMessage(LogLevel level, const char* fmt, ...) {
    SDL_LogPriority priority = SDL_LOG_PRIORITY_INFO;
    switch (level) {
        case LogLevel::Info:  priority = SDL_LOG_PRIORITY_INFO; break;
        case LogLevel::Warn:  priority = SDL_LOG_PRIORITY_WARN; break;
        case LogLevel::Error: priority = SDL_LOG_PRIORITY_ERROR; break;
    }

    va_list args;
    va_start(args, fmt);
    SDL_LogMessageV(SDL_LOG_CATEGORY_APPLICATION, priority, fmt, args);
    va_end(args);
}

} // namespace fps::core
