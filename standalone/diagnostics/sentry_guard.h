#pragma once

#include "windows_api.h"
#include <cstddef>
#include <cstdint>

namespace shared_engine::standalone {

// Returns true when CreateProcessW targets Unity's or Sentry's out-of-process crash helpers.
bool ShouldBlockCrashHelperProcess(const wchar_t* applicationName, const wchar_t* commandLine) noexcept;

// The descriptor must be writable and its current target non-null.
// When provided, image bounds also constrain the current target.
bool NeutralizeIl2CppMethodPointer(void* methodInfo, std::uintptr_t imageBase,
                                   std::size_t imageSize, void* replacement) noexcept;

// Runs before Unity's BeforeSceneLoad phase.
void NeutralizeSentry(HMODULE gameAssembly) noexcept;

} // namespace shared_engine::standalone
