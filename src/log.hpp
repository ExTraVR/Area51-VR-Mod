#pragma once

#include <string>

// Writes vr_mod.log next to A51.exe. Thread-safe; every line is flushed
// immediately so the log survives a crash.
namespace vr {

enum class LogLevel { Debug, Info, Warn, Error };

void LogWrite(LogLevel level, const char* format, ...);
void LogShutdown();

std::wstring ModuleDirectory();   // folder of this d3d9.dll
std::wstring ExeDirectory();      // folder of A51.exe (the "game directory")
std::string  Narrow(const std::wstring& text);

} // namespace vr

#define VR_LOG_DEBUG(...) ::vr::LogWrite(::vr::LogLevel::Debug, __VA_ARGS__)
#define VR_LOG_INFO(...)  ::vr::LogWrite(::vr::LogLevel::Info,  __VA_ARGS__)
#define VR_LOG_WARN(...)  ::vr::LogWrite(::vr::LogLevel::Warn,  __VA_ARGS__)
#define VR_LOG_ERROR(...) ::vr::LogWrite(::vr::LogLevel::Error, __VA_ARGS__)
