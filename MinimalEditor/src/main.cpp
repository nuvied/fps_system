#include "EditorApp.h"
#include "Core/Log.h"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_messagebox.h>

#include <csignal>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

namespace {

std::string g_crashLogPath = "editor_crash.log";

void WriteCrashAndNotify(const std::string& title, const std::string& details) {
    fps::core::LogRaw("=== CRASH / FATAL ERROR ===");
    fps::core::LogRaw(title);
    fps::core::LogRaw(details);
    fps::core::FlushLogFile();

    std::ofstream ofs(g_crashLogPath, std::ios::out | std::ios::trunc);
    if (ofs.is_open()) {
        ofs << title << "\n\n" << details << "\n\nFull session log: " << fps::core::GetLogFilePath() << "\n";
        ofs.flush();
    }

    const std::string msg = details +
        "\n\nCrash report saved to:\n" + g_crashLogPath +
        "\n\nSession log:\n" + fps::core::GetLogFilePath();
#if defined(_WIN32)
    MessageBoxA(nullptr, msg.c_str(), title.c_str(), MB_OK | MB_ICONERROR | MB_TOPMOST);
#else
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), msg.c_str(), nullptr);
#endif
}

#if defined(_WIN32)
const char* ExceptionCodeName(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:         return "EXCEPTION_ACCESS_VIOLATION";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_DATATYPE_MISALIGNMENT:    return "EXCEPTION_DATATYPE_MISALIGNMENT";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_ILLEGAL_INSTRUCTION:      return "EXCEPTION_ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR:            return "EXCEPTION_IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:       return "EXCEPTION_INT_DIVIDE_BY_ZERO";
        case EXCEPTION_STACK_OVERFLOW:           return "EXCEPTION_STACK_OVERFLOW";
        case 0xE06D7363:                         return "C++ EH Exception (uncaught throw)";
        default:                                 return "UNKNOWN_EXCEPTION";
    }
}

std::string CaptureStackTraceString(int skipFrames = 1) {
    std::ostringstream oss;
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(proc, nullptr, TRUE);

    void* frames[48] = {};
    const USHORT captured = CaptureStackBackTrace(static_cast<DWORD>(skipFrames), 48, frames, nullptr);
    char symBuf[sizeof(SYMBOL_INFO) + 256] = {};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;

    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);

    oss << "Stack Trace (" << captured << " frames):\n";
    for (USHORT i = 0; i < captured; ++i) {
        const DWORD64 addr = reinterpret_cast<DWORD64>(frames[i]);
        DWORD64 disp64 = 0;
        DWORD disp32 = 0;
        oss << "  [" << i << "] ";
        if (SymFromAddr(proc, addr, &disp64, sym)) {
            oss << sym->Name;
            if (SymGetLineFromAddr64(proc, addr, &disp32, &line)) {
                oss << " (" << line.FileName << ":" << line.LineNumber << ")";
            }
        } else {
            oss << "0x" << std::hex << addr << std::dec;
        }
        oss << "\n";
    }
    SymCleanup(proc);
    return oss.str();
}

LONG WINAPI UnhandledCrashFilter(EXCEPTION_POINTERS* ep) {
    std::ostringstream oss;
    if (ep && ep->ExceptionRecord) {
        const DWORD code = ep->ExceptionRecord->ExceptionCode;
        oss << "Exception: " << ExceptionCodeName(code) << " (0x" << std::hex << code << std::dec << ")\n";
        oss << "Fault Address: 0x" << std::hex << reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress) << std::dec << "\n";
        if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
            const char* op = (ep->ExceptionRecord->ExceptionInformation[0] == 0) ? "reading" : "writing";
            oss << "Access Violation " << op << " address: 0x"
                << std::hex << ep->ExceptionRecord->ExceptionInformation[1] << std::dec << "\n";
        }
    }
    oss << "\n" << CaptureStackTraceString(2);
    WriteCrashAndNotify("MinimalEditor Crashed", oss.str());
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

void TerminateHandler() {
    std::string reason = "std::terminate() called";
    if (auto eptr = std::current_exception()) {
        try {
            std::rethrow_exception(eptr);
        } catch (const std::exception& ex) {
            reason = std::string("Uncaught C++ exception: ") + ex.what();
        } catch (...) {
            reason = "Uncaught non-standard C++ exception";
        }
    }
#if defined(_WIN32)
    reason += "\n\n" + CaptureStackTraceString(1);
#endif
    WriteCrashAndNotify("MinimalEditor Fatal Error", reason);
    std::_Exit(1);
}

void AbortSignalHandler(int sig) {
    std::string reason = "Fatal signal received: " + std::to_string(sig);
#if defined(_WIN32)
    reason += "\n\n" + CaptureStackTraceString(1);
#endif
    WriteCrashAndNotify("MinimalEditor Aborted", reason);
    std::_Exit(1);
}

} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    // Place editor.log & editor_crash.log next to the executable
    std::filesystem::path logDir = std::filesystem::current_path();
    if (const char* base = SDL_GetBasePath()) {
        logDir = std::filesystem::path(base);
    }
    const std::string sessionLogPath = (logDir / "editor.log").generic_string();
    g_crashLogPath = (logDir / "editor_crash.log").generic_string();
    fps::core::InitLogFile(sessionLogPath);

#if defined(_WIN32)
    SetUnhandledExceptionFilter(UnhandledCrashFilter);
#endif
    std::set_terminate(TerminateHandler);
    std::signal(SIGABRT, AbortSignalHandler);

    int exitCode = 0;
    try {
        fps::editor::EditorApp editor;
        exitCode = editor.Run();
    } catch (const std::exception& ex) {
        std::string details = std::string("Unhandled C++ Exception: ") + ex.what();
#if defined(_WIN32)
        details += "\n\n" + CaptureStackTraceString(1);
#endif
        WriteCrashAndNotify("MinimalEditor Error", details);
        exitCode = 1;
    } catch (...) {
        WriteCrashAndNotify("MinimalEditor Error", "Unhandled unknown C++ exception.");
        exitCode = 1;
    }

    fps::core::ShutdownLogFile();
    return exitCode;
}
