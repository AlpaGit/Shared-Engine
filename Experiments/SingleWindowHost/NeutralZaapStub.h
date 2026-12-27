#pragma once

// Loopback-only Thrift endpoint allowing the accountless technical host (slot 0)
// to initialize GameCompositor without consuming any launcher instance or account token.
#include <cstdint>
#include <string>

namespace single_window::experiments::host::neutral_zaap {

struct DisplaySettings {
    std::string language = "fr";
    std::uint16_t connection_port = 5555u;
    bool hd = false;
    bool ultra_hd = false;
};

// Writes 32 random hexadecimal characters and a null terminator.
bool GenerateRandomHexHash(char out_hex[33]) noexcept;

// Binds and starts the loopback endpoint on an ephemeral port. Returns 0 on failure.
std::uint16_t Start(std::string expected_hash, const DisplaySettings& settings);

// Returns true once a local client authenticated with the per-session hash.
bool HasAuthenticatedClient() noexcept;

void Stop() noexcept;

}  // namespace single_window::experiments::host::neutral_zaap
