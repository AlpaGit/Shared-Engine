#pragma once

#include <string>
#include <string_view>
#include <windows.h>

namespace shared_engine {

struct HostConfig;

std::wstring LogModulePath(HMODULE module) noexcept;
std::wstring LogPathInDirectory(std::wstring_view directory, std::wstring_view name) noexcept;
std::wstring CreateLogDirectory(std::wstring_view parent, std::wstring_view name) noexcept;
std::wstring OpenLogDirectory(HMODULE module, const wchar_t* directoryName) noexcept;
std::wstring FormatProcessLogPath(std::wstring_view directory, const wchar_t* filenameFormat) noexcept;
HANDLE OpenProcessLogInDirectory(std::wstring_view directory, const wchar_t* filenameFormat) noexcept;
HANDLE OpenProcessLog(HMODULE module, const HostConfig& config, const wchar_t* filenameFormat) noexcept;
void WriteLogLine(HANDLE log, const char* message, bool timestamp) noexcept;
// All lines of a single periodic sample share one timestamp and one disk write.
class LogSample {
public:
    LogSample(HANDLE log, bool timestamp) noexcept;
    void Append(const char* line) noexcept;
    void Flush() noexcept;

private:
    HANDLE log_;
    char ending_[48];
    char bytes_[6 * (768 + sizeof(ending_))];
    std::size_t endingLength_;
    std::size_t size_ = 0;
};

} // namespace shared_engine
