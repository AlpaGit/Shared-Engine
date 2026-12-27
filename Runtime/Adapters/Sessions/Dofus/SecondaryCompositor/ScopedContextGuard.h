#pragma once

#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"

namespace single_window::adapters::sessions::dofus {

struct ScopedContextGuard {
    SecondaryCompositorBootstrap* owner = nullptr;
    std::uintptr_t token = 0u;

    ScopedContextGuard(SecondaryCompositorBootstrap* o, std::uintptr_t t) noexcept
        : owner(o), token(t) {}
    ~ScopedContextGuard() {
        if (owner != nullptr) {
            owner->LeaveContext(token);
        }
    }
    ScopedContextGuard(const ScopedContextGuard&) = delete;
    ScopedContextGuard& operator=(const ScopedContextGuard&) = delete;
};

}  // namespace single_window::adapters::sessions::dofus
