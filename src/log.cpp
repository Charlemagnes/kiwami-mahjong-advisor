#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace {

std::mutex g_log_mutex;
FILE* g_log_file = nullptr;

void WriteLogLine(const char* level, const char* fmt, va_list args) {
    if (!fmt) {
        return;
    }

    char stack_buf[1024];
    va_list args_copy;
    va_copy(args_copy, args);
    const int needed = std::vsnprintf(stack_buf, sizeof(stack_buf), fmt, args_copy);
    va_end(args_copy);

    if (needed < 0) {
        return;
    }

    std::string heap_buf;
    const char* msg = stack_buf;
    if (static_cast<size_t>(needed) >= sizeof(stack_buf)) {
        heap_buf.resize(static_cast<size_t>(needed) + 1);
        va_copy(args_copy, args);
        std::vsnprintf(heap_buf.data(), heap_buf.size(), fmt, args_copy);
        va_end(args_copy);
        msg = heap_buf.c_str();
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (!g_log_file) {
        return;
    }

    std::fprintf(g_log_file, "[%02u:%02u:%02u.%03u] [%s] %s\n",
                 static_cast<unsigned>(st.wHour),
                 static_cast<unsigned>(st.wMinute),
                 static_cast<unsigned>(st.wSecond),
                 static_cast<unsigned>(st.wMilliseconds),
                 level,
                 msg);
    std::fflush(g_log_file);
}

} // namespace

void LogInit(const char* log_file_path) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file) {
        std::fclose(g_log_file);
        g_log_file = nullptr;
    }
    if (!log_file_path || log_file_path[0] == '\0') {
        return;
    }
    g_log_file = std::fopen(log_file_path, "w");
}

void LogInfo(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteLogLine("INFO", fmt, args);
    va_end(args);
}

void LogWarn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteLogLine("WARN", fmt, args);
    va_end(args);
}

void LogError(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteLogLine("ERROR", fmt, args);
    va_end(args);
}

void LogShutdown() {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (g_log_file) {
        std::fflush(g_log_file);
        std::fclose(g_log_file);
        g_log_file = nullptr;
    }
}
