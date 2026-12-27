#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <utility>

namespace single_window::adapters::compatibility::dofus {

namespace {

// Standard FIPS 180-4 SHA-256 algorithm constants (mathematical invariants).
constexpr std::array<std::uint32_t, 64> kSha256RoundConstants = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

constexpr std::uint32_t RotateRight(std::uint32_t value, std::uint32_t bits) noexcept {
    return (value >> bits) | (value << (32u - bits));
}

class Sha256Hasher {
public:
    void Update(const std::uint8_t* data, std::size_t length) noexcept {
        for (std::size_t i = 0; i < length; ++i) {
            block_[block_len_++] = data[i];
            if (block_len_ == 64u) {
                Compress(block_.data());
                total_bits_ += 512u;
                block_len_ = 0u;
            }
        }
    }

    std::string FinalizeHex() noexcept {
        total_bits_ += static_cast<std::uint64_t>(block_len_) * 8u;
        block_[block_len_++] = 0x80u;
        if (block_len_ > 56u) {
            while (block_len_ < 64u) {
                block_[block_len_++] = 0u;
            }
            Compress(block_.data());
            block_len_ = 0u;
        }
        while (block_len_ < 56u) {
            block_[block_len_++] = 0u;
        }
        for (int shift = 56; shift >= 0; shift -= 8) {
            block_[block_len_++] = static_cast<std::uint8_t>((total_bits_ >> shift) & 0xFFu);
        }
        Compress(block_.data());

        static constexpr char kHex[] = "0123456789abcdef";
        std::string out(64u, '0');
        for (std::size_t i = 0; i < 8u; ++i) {
            const std::uint32_t word = state_[i];
            for (std::size_t nibble = 0; nibble < 8u; ++nibble) {
                const std::uint32_t shift = static_cast<std::uint32_t>((7u - nibble) * 4u);
                out[i * 8u + nibble] = kHex[(word >> shift) & 0xFu];
            }
        }
        return out;
    }

private:
    void Compress(const std::uint8_t* block) noexcept {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16u; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4u]) << 24u) |
                   (static_cast<std::uint32_t>(block[i * 4u + 1u]) << 16u) |
                   (static_cast<std::uint32_t>(block[i * 4u + 2u]) << 8u) |
                   static_cast<std::uint32_t>(block[i * 4u + 3u]);
        }
        for (std::size_t i = 16u; i < 64u; ++i) {
            const std::uint32_t s0 =
                RotateRight(w[i - 15u], 7u) ^ RotateRight(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
            const std::uint32_t s1 =
                RotateRight(w[i - 2u], 17u) ^ RotateRight(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }

        std::uint32_t a = state_[0];
        std::uint32_t b = state_[1];
        std::uint32_t c = state_[2];
        std::uint32_t d = state_[3];
        std::uint32_t e = state_[4];
        std::uint32_t f = state_[5];
        std::uint32_t g = state_[6];
        std::uint32_t h = state_[7];

        for (std::size_t i = 0; i < 64u; ++i) {
            const std::uint32_t s1 =
                RotateRight(e, 6u) ^ RotateRight(e, 11u) ^ RotateRight(e, 25u);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + s1 + ch + kSha256RoundConstants[i] + w[i];
            const std::uint32_t s0 =
                RotateRight(a, 2u) ^ RotateRight(a, 13u) ^ RotateRight(a, 22u);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::array<std::uint32_t, 8> state_ = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    std::array<std::uint8_t, 64> block_{};
    std::size_t block_len_ = 0u;
    std::uint64_t total_bits_ = 0u;
};

}  // namespace

ValidatedSymbolCatalog::ValidatedSymbolCatalog(
    std::array<SymbolBinding, kSemanticSymbolCount> bindings) noexcept
    : bindings_(std::move(bindings)) {
    bound_count_ = 0u;
    for (const auto& binding : bindings_) {
        if (binding.present) {
            ++bound_count_;
        }
    }
}

ValidatedCompatibilityProfile::ValidatedCompatibilityProfile(ValidatedProfileData data) noexcept
    : data_(std::move(data)) {}

ClientFingerprint ValidatedCompatibilityProfile::ToClientFingerprint() const {
    ClientFingerprint fp{};
    fp.client_version = data_.client_version;
    fp.engine_version = data_.engine_version;
    fp.assembly_sha256 = data_.assembly_sha256;
    fp.metadata_sha256 = data_.metadata_sha256;
    fp.player_sha256 = data_.unity_player_sha256;
    fp.profile_provenance = data_.provenance;
    fp.catalog_revision = data_.catalog_revision;
    return fp;
}

CatalogCandidate ValidatedCompatibilityProfile::ToCatalogCandidate() const {
    CatalogCandidate candidate{};
    candidate.provenance = data_.provenance;
    candidate.catalog_revision = data_.catalog_revision;
    candidate.assembly_sha256 = data_.assembly_sha256;
    candidate.metadata_sha256 = data_.metadata_sha256;
    candidate.symbols_digest = data_.symbols_sha256;
    return candidate;
}

core::diagnostics::CapabilityCheckResult ValidatedCompatibilityProfile::ToReadinessResult() const {
    core::diagnostics::CapabilityCheckResult out{};
    out.precheck_admitted = true;
    out.runtime_playability_verified = false;
    out.reason = core::diagnostics::ReadinessReason::Admitted;
    out.declared_mask = data_.declared_capabilities_mask;
    out.static_compatible_mask = data_.effective_capabilities_mask;
    out.available_mask = 0u;
    out.missing_mandatory_mask = 0u;
    out.unavailable_optional_mask = data_.unavailable_optional_mask;
    out.detail = "Static client compatibility precheck admitted; operational availability awaits live providers.";
    return out;
}

std::string ValidatedCompatibilityProfile::MakeProviderRevision(
    std::string_view adapter_role) const {
    std::string out;
    out.reserve(adapter_role.size() + data_.provenance.size() + data_.catalog_revision.size() + 2u);
    out.append(adapter_role);
    out.push_back('@');
    out.append(data_.provenance);
    out.push_back(':');
    out.append(data_.catalog_revision);
    return out;
}

std::string ComputeSha256Hex(std::string_view bytes) {
    Sha256Hasher hasher;
    if (!bytes.empty()) {
        hasher.Update(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    }
    return hasher.FinalizeHex();
}

std::optional<std::string> ComputeFileSha256Hex(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return std::nullopt;
    }
    Sha256Hasher hasher;
    std::array<char, 65536> buffer{};
    while (file.good()) {
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = file.gcount();
        if (count > 0) {
            hasher.Update(
                reinterpret_cast<const std::uint8_t*>(buffer.data()),
                static_cast<std::size_t>(count));
        }
    }
    if (file.bad()) {
        return std::nullopt;
    }
    return hasher.FinalizeHex();
}

bool IsValidLowercaseSha256Hex(std::string_view text) noexcept {
    if (text.size() != 64u) {
        return false;
    }
    for (char ch : text) {
        const bool is_digit = (ch >= '0' && ch <= '9');
        const bool is_lower_hex = (ch >= 'a' && ch <= 'f');
        if (!is_digit && !is_lower_hex) {
            return false;
        }
    }
    return true;
}

}  // namespace single_window::adapters::compatibility::dofus
