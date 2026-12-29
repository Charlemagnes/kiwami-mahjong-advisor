#pragma once

void LogInit(const char* log_file_path);
void LogInfo(const char* fmt, ...);
void LogWarn(const char* fmt, ...);
void LogError(const char* fmt, ...);
void LogShutdown();
