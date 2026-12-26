#pragma once

#include <cstdarg>
#include <string>

namespace fps::core {

enum class LogLevel {
    Info,
    Warn,
    Error
};

void InitLogFile(const std::string& filePath);
void ShutdownLogFile();
void FlushLogFile();
std::string GetLogFilePath();
void LogRaw(const std::string& text);
void LogMessage(LogLevel level, const char* fmt, ...);

} // namespace fps::core

#define FPS_LOG_INFO(fmt, ...)  ::fps::core::LogMessage(::fps::core::LogLevel::Info,  fmt, ##__VA_ARGS__)
#define FPS_LOG_WARN(fmt, ...)  ::fps::core::LogMessage(::fps::core::LogLevel::Warn,  fmt, ##__VA_ARGS__)
#define FPS_LOG_ERROR(fmt, ...) ::fps::core::LogMessage(::fps::core::LogLevel::Error, fmt, ##__VA_ARGS__)
