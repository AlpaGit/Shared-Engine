#pragma once

#include <atomic>

namespace shared_engine {

inline std::atomic<bool> verboseLogging{false};

void Log(const char* message);
void TryLog(const char* message) noexcept;
void OpenJournal();

inline void LogVerbose(const char* message) {
    if (verboseLogging.load(std::memory_order_relaxed)) Log(message);
}

} // namespace shared_engine
