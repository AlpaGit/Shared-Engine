#pragma once
// A local Thrift endpoint lets the accountless host initialize GameCompositor
// without consuming a launcher instance or account token.
#include <cstdint>
#include <string>

namespace shared_engine::neutral_zaap {

struct DisplaySettings {
    std::string language;
    std::uint16_t connectionPort;
    bool hd;
    bool ultraHd;
};

// Writes 32 random hexadecimal characters and a null terminator.
bool GenerateRandomHexHash(char outHex[33]);

// Binds and starts the no-account endpoint on loopback. Zero indicates failure.
std::uint16_t Start(std::string expectedHash, const DisplaySettings& settings);

void Stop();

} // namespace shared_engine::neutral_zaap
