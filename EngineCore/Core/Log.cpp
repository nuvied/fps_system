#include "Core/Log.h"

#include <SDL3/SDL_log.h>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <vector>

namespace fps::core {

namespace {

std::mutex g_logMutex;
std::ofstream g_logFile;
std::string g_logFilePath;

const char* LevelTag(LogLevel level) {
    switch (level) {
        case LogLevel::Info:  return "INFO";
        case LogLevel::Warn:  return "WARN";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO";
}

void FormatTimestamp(char* buf, size_t bufSize) {
    const std::time_t now = std::time(nullptr);
    std::tm localTm{};
#if defined(_WIN32)
    localtime_s(&localTm, &now);
#else
    localtime_r(&now, &localTm);
#endif
    std::snprintf(buf, bufSize, "%02d:%02d:%02d", localTm.tm_hour, localTm.tm_min, localTm.tm_sec);
}

} // namespace

void InitLogFile(const std::string& filePath) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile.is_open()) {
        g_logFile.close();
    }
    g_logFilePath = filePath;
    g_logFile.open(filePath, std::ios::out | std::ios::trunc);
    if (g_logFile.is_open()) {
        char ts[32] = {};
        FormatTimestamp(ts, sizeof(ts));
        g_logFile << "[" << ts << "] [INFO] === Log started: " << filePath << " ===\n";
        g_logFile.flush();
    }
}

void ShutdownLogFile() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile.is_open()) {
        g_logFile.flush();
        g_logFile.close();
    }
}

void FlushLogFile() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile.is_open()) {
        g_logFile.flush();
    }
}

std::string GetLogFilePath() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    return g_logFilePath;
}

void LogRaw(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile.is_open()) {
        g_logFile << text << "\n";
        g_logFile.flush();
    }
}

void LogMessage(LogLevel level, const char* fmt, ...) {
    SDL_LogPriority priority = SDL_LOG_PRIORITY_INFO;
    switch (level) {
        case LogLevel::Info:  priority = SDL_LOG_PRIORITY_INFO; break;
        case LogLevel::Warn:  priority = SDL_LOG_PRIORITY_WARN; break;
        case LogLevel::Error: priority = SDL_LOG_PRIORITY_ERROR; break;
    }

    char stackBuf[1024];
    va_list args;
    va_start(args, fmt);
    va_list argsCopy;
    va_copy(argsCopy, args);
    const int needed = std::vsnprintf(stackBuf, sizeof(stackBuf), fmt, args);
    va_end(args);

    std::string formatted;
    if (needed >= 0 && static_cast<size_t>(needed) < sizeof(stackBuf)) {
        formatted.assign(stackBuf, static_cast<size_t>(needed));
    } else if (needed > 0) {
        std::vector<char> dynBuf(static_cast<size_t>(needed) + 1u);
        std::vsnprintf(dynBuf.data(), dynBuf.size(), fmt, argsCopy);
        formatted.assign(dynBuf.data(), static_cast<size_t>(needed));
    }
    va_end(argsCopy);

    SDL_LogMessage(SDL_LOG_CATEGORY_APPLICATION, priority, "%s", formatted.c_str());

    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile.is_open()) {
        char ts[32] = {};
        FormatTimestamp(ts, sizeof(ts));
        g_logFile << "[" << ts << "] [" << LevelTag(level) << "] " << formatted << "\n";
        if (level != LogLevel::Info) {
            g_logFile.flush();
        }
    }
}

} // namespace fps::core
