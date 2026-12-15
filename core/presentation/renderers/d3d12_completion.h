#pragma once

#include <cstdint>

namespace shared_engine {

// Accessed under the presenter's lock. A submission can outlive a failed
// Present or Signal. Only a completed fence or device removal retires it.
class D3D12Completion {
public:
    void BeginSubmission() noexcept { needsSignal_ = true; }
    std::uint64_t LastSignal() const noexcept { return lastSignal_; }

    template<class Queue, class Fence>
    bool Signal(Queue& queue, Fence& fence) noexcept {
        if (queue.Signal(&fence, lastSignal_ + 1) < 0) return false;
        ++lastSignal_;
        needsSignal_ = false;
        return true;
    }

    template<class Queue, class Fence>
    bool CanRelease(Queue& queue, Fence& fence) noexcept {
        const auto completed = fence.GetCompletedValue();
        if (completed == UINT64_MAX) return true;
        if (needsSignal_ && !Signal(queue, fence)) return false;
        return completed >= lastSignal_;
    }

private:
    std::uint64_t lastSignal_ = 0;
    bool needsSignal_ = false;
};

} // namespace shared_engine
