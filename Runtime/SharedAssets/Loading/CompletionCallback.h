#pragma once

#include "Runtime/SharedAssets/Loading/SharedLoad.h"

namespace single_window::shared_assets::loading {

// Isolates consumer completion callbacks so an exception in one session's callback
// never aborts delivery to sibling consumers, leaves dispatch pins stuck, or leaks handles.
inline void InvokeCallbackSafely(
    const AssetCompletionCallback& cb,
    const AssetCompletion& completion) noexcept {
    if (!cb) {
        return;
    }
    try {
        cb(completion);
    } catch (...) {
    }
}

}  // namespace single_window::shared_assets::loading
