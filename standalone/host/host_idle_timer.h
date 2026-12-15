#pragma once

#include <cstdint>
#include <optional>

namespace shared_engine {

class HostIdleTimer {
public:
    bool ShutdownDue(std::uint64_t nowMs, bool hasAccounts) noexcept {
        if (hasAccounts) {
            hadAccounts_ = true;
            idleSince_.reset();
            return false;
        }
        if (!idleSince_) idleSince_ = nowMs;
        return nowMs - *idleSince_ >= (hadAccounts_ ? closedGraceMs : startupGraceMs);
    }

    [[nodiscard]] bool HadAccounts() const noexcept { return hadAccounts_; }

private:
    // A cold host can still be waiting for its first account. After the last close,
    // keep the host briefly available for a launch that is already underway.
    static constexpr std::uint64_t startupGraceMs = 60000;
    static constexpr std::uint64_t closedGraceMs = 250;

    std::optional<std::uint64_t> idleSince_;
    bool hadAccounts_ = false;
};

} // namespace shared_engine
