#pragma once

#include <array>
#include <cstddef>

namespace single_window::adapters::sessions::dofus::secondary_compositor {

// Fixed-capacity cache of non-secondary UI panels (e.g. primary/host panels) so
// hot-path panel event routing avoids repeated managed root-element/panel queries.
class PanelLookupCache final {
public:
    static constexpr std::size_t kCapacity = 4u;

    void Clear() noexcept { count_ = 0u; }

    bool Contains(const void* panel) const noexcept {
        if (panel == nullptr) {
            return false;
        }
        for (std::size_t i = 0u; i < count_; ++i) {
            if (panels_[i] == panel) {
                return true;
            }
        }
        return false;
    }

    bool TryRemember(void* panel) noexcept {
        if (panel == nullptr || Contains(panel)) {
            return true;
        }
        if (count_ >= kCapacity) {
            return false;
        }
        panels_[count_++] = panel;
        return true;
    }

    std::size_t Count() const noexcept { return count_; }

private:
    std::array<void*, kCapacity> panels_{};
    std::size_t count_ = 0u;
};

}  // namespace single_window::adapters::sessions::dofus::secondary_compositor
