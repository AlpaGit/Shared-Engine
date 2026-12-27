#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>
#include <vector>

namespace single_window::adapters::sessions::dofus {

namespace {

void* FindFieldInClassHierarchy(const SecondaryCompositorBindings& bindings, void* klass, const char* name) noexcept {
    if (klass == nullptr || name == nullptr || bindings.class_get_field_from_name == nullptr) {
        return nullptr;
    }
    for (void* cur = klass; cur != nullptr;
         cur = (bindings.class_get_parent != nullptr) ? bindings.class_get_parent(cur) : nullptr) {
        if (void* field = bindings.class_get_field_from_name(cur, name)) {
            return field;
        }
    }
    return nullptr;
}

const void* FindMethodInClassHierarchy(
    const SecondaryCompositorBindings& bindings,
    void* klass,
    const char* name,
    int args_count) noexcept {
    if (klass == nullptr || name == nullptr || bindings.class_get_method_from_name == nullptr) {
        return nullptr;
    }
    for (void* cur = klass; cur != nullptr;
         cur = (bindings.class_get_parent != nullptr) ? bindings.class_get_parent(cur) : nullptr) {
        if (const void* method = bindings.class_get_method_from_name(cur, name, args_count)) {
            return method;
        }
    }
    return nullptr;
}

}  // namespace

std::uintptr_t SecondaryCompositorBootstrap::AllocCallbackTrackingHandle(void* obj) noexcept {
    if (obj == nullptr) {
        return 0u;
    }
    if (bindings_.new_weak_handle != nullptr) {
        return bindings_.new_weak_handle(obj, false);
    }
    if (bindings_.gchandle_new != nullptr) {
        return bindings_.gchandle_new(obj, false);
    }
    return 0u;
}

void SecondaryCompositorBootstrap::PruneDeadTrackedDelegateCallbacks() noexcept {
    std::size_t live_total = 0u;
    for (auto it = tracked_delegate_callbacks_.begin(); it != tracked_delegate_callbacks_.end();) {
        void* key_list = it->first;
        auto& bucket = it->second;
        std::size_t write = 0u;
        for (std::size_t read = 0u; read < bucket.size(); ++read) {
            auto& entry = bucket[read];
            void* list_obj = ResolveHandle(entry.weak_list);
            void* action_obj = ResolveHandle(entry.weak_action);
            if (list_obj == key_list && action_obj != nullptr) {
                if (write != read) {
                    bucket[write] = entry;
                }
                ++write;
            } else {
                FreeHandle(entry.weak_list);
                FreeHandle(entry.weak_action);
            }
        }
        bucket.resize(write);
        if (bucket.empty()) {
            it = tracked_delegate_callbacks_.erase(it);
        } else {
            live_total += bucket.size();
            ++it;
        }
    }
    tracked_delegate_total_ = live_total;
    ++context_switch_profile_.delegate_prunes;
    delegate_prune_threshold_ = std::max<std::size_t>(256u, tracked_delegate_total_ * 2u);
}

void SecondaryCompositorBootstrap::ReleaseAllTrackedDelegateCallbacks() noexcept {
    for (auto& [raw_list, bucket] : tracked_delegate_callbacks_) {
        (void)raw_list;
        for (auto& entry : bucket) {
            FreeHandle(entry.weak_list);
            FreeHandle(entry.weak_action);
        }
    }
    tracked_delegate_callbacks_.clear();
    tracked_delegate_total_ = 0u;
    delegate_prune_threshold_ = 256u;
}

void SecondaryCompositorBootstrap::TrackDelegateListCallback(
    void* delegate_list,
    void* action_delegate,
    std::size_t owner_slot,
    std::uint64_t owner_generation) {
    if (delegate_list == nullptr || action_delegate == nullptr) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    if (tracked_delegate_total_ >= delegate_prune_threshold_) {
        PruneDeadTrackedDelegateCallbacks();
    }
    // Append one FIFO entry per Add (including slot 0) so duplicate subscriptions of the same
    // cached delegate object across sessions preserve each registration's individual owner.
    const std::uintptr_t weak_list = AllocCallbackTrackingHandle(delegate_list);
    const std::uintptr_t weak_action = AllocCallbackTrackingHandle(action_delegate);
    if (weak_list == 0u || weak_action == 0u) {
        std::uintptr_t h1 = weak_list;
        std::uintptr_t h2 = weak_action;
        FreeHandle(h1);
        FreeHandle(h2);
        return;
    }
    auto& bucket = tracked_delegate_callbacks_[delegate_list];
    if (!bucket.empty() && ResolveHandle(bucket.front().weak_list) != delegate_list) {
        // Prior DelegateList at this address was collected and reused; discard stale bucket.
        for (auto& stale : bucket) {
            FreeHandle(stale.weak_list);
            FreeHandle(stale.weak_action);
        }
        tracked_delegate_total_ =
            tracked_delegate_total_ >= bucket.size() ? (tracked_delegate_total_ - bucket.size()) : 0u;
        bucket.clear();
    }
    bucket.push_back({weak_list, weak_action, owner_slot, owner_generation});
    ++tracked_delegate_total_;
    if (tracked_delegate_total_ > context_switch_profile_.delegate_max_tracked) {
        context_switch_profile_.delegate_max_tracked = tracked_delegate_total_;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    context_switch_profile_.delegate_track_wall_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
}

void SecondaryCompositorBootstrap::UntrackDelegateListCallback(
    void* delegate_list,
    void* action_delegate) noexcept {
    if (delegate_list == nullptr || action_delegate == nullptr) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    auto it = tracked_delegate_callbacks_.find(delegate_list);
    if (it != tracked_delegate_callbacks_.end()) {
        auto& bucket = it->second;
        // Mirror LinkedList<T>.Remove(T): remove only the first matching FIFO registration.
        std::size_t write = 0u;
        std::size_t removed_count = 0u;
        bool removed_one = false;
        for (std::size_t read = 0u; read < bucket.size(); ++read) {
            auto& entry = bucket[read];
            void* list_obj = ResolveHandle(entry.weak_list);
            void* action_obj = ResolveHandle(entry.weak_action);
            const bool dead = (list_obj != delegate_list || action_obj == nullptr);
            const bool match = !removed_one && !dead && action_obj == action_delegate;
            if (match) {
                removed_one = true;
            }
            if (dead || match) {
                FreeHandle(entry.weak_list);
                FreeHandle(entry.weak_action);
                ++removed_count;
                continue;
            }
            if (write != read) {
                bucket[write] = entry;
            }
            ++write;
        }
        bucket.resize(write);
        tracked_delegate_total_ =
            tracked_delegate_total_ >= removed_count ? (tracked_delegate_total_ - removed_count) : 0u;
        if (bucket.empty()) {
            tracked_delegate_callbacks_.erase(it);
        }
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    context_switch_profile_.delegate_track_wall_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
}

void SecondaryCompositorBootstrap::UntrackDelegateListAll(void* delegate_list) noexcept {
    if (delegate_list == nullptr) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    auto it = tracked_delegate_callbacks_.find(delegate_list);
    if (it != tracked_delegate_callbacks_.end()) {
        const std::size_t count = it->second.size();
        for (auto& entry : it->second) {
            FreeHandle(entry.weak_list);
            FreeHandle(entry.weak_action);
        }
        tracked_delegate_total_ =
            tracked_delegate_total_ >= count ? (tracked_delegate_total_ - count) : 0u;
        tracked_delegate_callbacks_.erase(it);
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    context_switch_profile_.delegate_track_wall_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
}

SecondaryCompositorBootstrap::ResolvedCallbackOwner
SecondaryCompositorBootstrap::ResolveDelegateListCallbackOwnerAt(
    void* delegate_list,
    void* action_delegate,
    std::size_t occurrence_index) noexcept {
    ResolvedCallbackOwner out{};
    if (action_delegate == nullptr) {
        return out;
    }

    bool tracked_found = false;
    bool tracked_stale = false;
    std::size_t tracked_slot = 0u;
    std::uint64_t tracked_generation = 0u;
    std::size_t seen = 0u;
    if (const auto it = tracked_delegate_callbacks_.find(delegate_list);
        it != tracked_delegate_callbacks_.end()) {
        for (const auto& entry : it->second) {
            if (ResolveHandle(entry.weak_list) == delegate_list &&
                ResolveHandle(entry.weak_action) == action_delegate) {
                if (seen < occurrence_index) {
                    ++seen;
                    continue;
                }
                tracked_found = true;
                if (entry.owner_slot > 0u && entry.owner_slot < kMaxSlots) {
                    const auto& slot = slots_[entry.owner_slot];
                    if (slot.spawned && entry.owner_generation != 0u &&
                        slot.generation == entry.owner_generation) {
                        tracked_slot = entry.owner_slot;
                        tracked_generation = entry.owner_generation;
                    } else {
                        // Retired generation: never enter a closed or reopened slot.
                        tracked_stale = true;
                        tracked_slot = 0u;
                    }
                }
                break;
            }
        }
    }

    if (tracked_stale) {
        out.slot = 0u;
        out.stale_generation = true;
        out.tracked = true;
        return out;
    }

    // Inspect ViewHub closures to remap any stale primary Layer reference in-place
    // and catch UI callbacks registered outside DelegateList.Add.
    bool is_ui_loader = false;
    std::size_t ui_slot = 0u;
    if (ResolveDelegateSlotAndRemapLayer(action_delegate, is_ui_loader, ui_slot) && is_ui_loader) {
        out.slot = ui_slot;
        out.generation = (ui_slot > 0u && ui_slot < kMaxSlots && slots_[ui_slot].spawned)
            ? slots_[ui_slot].generation
            : 0u;
        out.tracked = tracked_found;
        return out;
    }

    out.slot = tracked_found ? tracked_slot : 0u;
    out.generation = tracked_found ? tracked_generation : 0u;
    out.tracked = tracked_found;
    return out;
}

bool SecondaryCompositorBootstrap::InvokeSingleDelegateListCallback(
    void* action_delegate,
    void* res_ptr) noexcept {
    if (action_delegate == nullptr || bindings_.object_get_class == nullptr ||
        bindings_.class_get_method_from_name == nullptr || bindings_.runtime_invoke == nullptr) {
        return false;
    }
    void* action_cls = bindings_.object_get_class(action_delegate);
    const void* invoke_mi = nullptr;
    if (action_cls != nullptr) {
        invoke_mi = async_reflection_cache_.GetOrCreateDelegateInvoke(action_cls, [&]() {
            return bindings_.class_get_method_from_name(action_cls, "Invoke", 1);
        });
    }
    if (invoke_mi == nullptr) {
        return false;
    }

    void* params[1]{res_ptr};
    void* exc = nullptr;
    bindings_.runtime_invoke(invoke_mi, action_delegate, params, &exc);
    if (exc != nullptr && bindings_.debug_log_exception != nullptr) {
        bindings_.debug_log_exception(exc, nullptr);
    }
    return true;
}

void SecondaryCompositorBootstrap::HandleDelegateListAdd(
    void* delegate_list,
    void* action_delegate,
    DelegateListCallback fallback,
    const void* method_info) {
    bool tracked = false;
    if (resolved_ && IsCurrentThreadMain() && delegate_list != nullptr && action_delegate != nullptr) {
        bool is_ui_loader = false;
        std::size_t ui_slot = 0u;
        std::size_t owner_slot = active_context_slot_;
        if (ResolveDelegateSlotAndRemapLayer(action_delegate, is_ui_loader, ui_slot) && is_ui_loader) {
            owner_slot = ui_slot;
        }
        std::uint64_t owner_generation = 0u;
        if (owner_slot > 0u && owner_slot < kMaxSlots && slots_[owner_slot].spawned) {
            owner_generation = slots_[owner_slot].generation;
        } else {
            owner_slot = 0u;
        }
        TrackDelegateListCallback(delegate_list, action_delegate, owner_slot, owner_generation);
        tracked = true;
    }
    try {
        if (fallback != nullptr) {
            fallback(delegate_list, action_delegate, method_info);
        }
    } catch (...) {
        if (tracked) {
            UntrackDelegateListCallback(delegate_list, action_delegate);
        }
        throw;
    }
}

void SecondaryCompositorBootstrap::HandleDelegateListRemove(
    void* delegate_list,
    void* action_delegate,
    DelegateListCallback fallback,
    const void* method_info) {
    if (fallback != nullptr) {
        fallback(delegate_list, action_delegate, method_info);
    }
    if (resolved_ && IsCurrentThreadMain() && delegate_list != nullptr && action_delegate != nullptr) {
        UntrackDelegateListCallback(delegate_list, action_delegate);
    }
}

void SecondaryCompositorBootstrap::HandleDelegateListClear(
    void* delegate_list,
    ServiceCallback fallback,
    const void* method_info) {
    if (fallback != nullptr) {
        fallback(delegate_list, method_info);
    }
    if (resolved_ && IsCurrentThreadMain() && delegate_list != nullptr) {
        UntrackDelegateListAll(delegate_list);
    }
}

void SecondaryCompositorBootstrap::HandleAsyncOpInvokeCompletionEvent(
    void* async_op,
    ServiceCallback fallback,
    const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain() || async_op == nullptr ||
        bindings_.object_get_class == nullptr || bindings_.class_get_field_from_name == nullptr ||
        bindings_.field_get_value == nullptr) {
        if (fallback != nullptr) {
            fallback(async_op, method_info);
        }
        return;
    }

    const auto resolve_start = std::chrono::steady_clock::now();
    auto record_resolve_time = [&]() noexcept {
        const auto elapsed = std::chrono::steady_clock::now() - resolve_start;
        context_switch_profile_.delegate_resolve_wall_ns += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
    };

    void* op_cls = bindings_.object_get_class(async_op);
    secondary_compositor::AsyncOpClassMeta* op_meta = nullptr;
    if (op_cls != nullptr) {
        op_meta = &async_reflection_cache_.GetOrCreateAsyncOp(op_cls, [&]() {
            secondary_compositor::AsyncOpClassMeta created{};
            created.completed_field = FindFieldInClassHierarchy(bindings_, op_cls, "m_CompletedActionT");
            return created;
        });
    }
    void* completed_field = op_meta ? op_meta->completed_field : nullptr;
    void* delegate_list = nullptr;
    if (completed_field != nullptr) {
        bindings_.field_get_value(async_op, completed_field, &delegate_list);
    }
    if (delegate_list == nullptr) {
        record_resolve_time();
        if (fallback != nullptr) {
            fallback(async_op, method_info);
        }
        return;
    }

    void* dl_cls = bindings_.object_get_class(delegate_list);
    secondary_compositor::DelegateListClassMeta* dl_meta = nullptr;
    if (dl_cls != nullptr) {
        dl_meta = &async_reflection_cache_.GetOrCreateDelegateList(dl_cls, [&]() {
            secondary_compositor::DelegateListClassMeta created{};
            created.cbs_field = bindings_.class_get_field_from_name(dl_cls, "m_callbacks");
            return created;
        });
    }
    void* cbs_field = dl_meta ? dl_meta->cbs_field : nullptr;
    void* linked_list = nullptr;
    if (cbs_field != nullptr) {
        bindings_.field_get_value(delegate_list, cbs_field, &linked_list);
    }
    if (linked_list == nullptr) {
        record_resolve_time();
        if (fallback != nullptr) {
            fallback(async_op, method_info);
        }
        return;
    }

    void* ll_cls = bindings_.object_get_class(linked_list);
    void* head_field = nullptr;
    void* count_field = nullptr;
    if (ll_cls != nullptr) {
        const auto& ll_meta = async_reflection_cache_.GetOrCreateLinkedList(ll_cls, [&]() {
            secondary_compositor::LinkedListClassMeta created{};
            created.head_field = bindings_.class_get_field_from_name(ll_cls, "head");
            created.count_field = bindings_.class_get_field_from_name(ll_cls, "count");
            return created;
        });
        head_field = ll_meta.head_field;
        count_field = ll_meta.count_field;
    }
    if (head_field == nullptr || count_field == nullptr) {
        record_resolve_time();
        if (fallback != nullptr) {
            fallback(async_op, method_info);
        }
        return;
    }

    auto resolve_node_meta = [&](void* node) noexcept -> secondary_compositor::LinkedListNodeClassMeta {
        void* node_cls = node ? bindings_.object_get_class(node) : nullptr;
        if (node_cls == nullptr) {
            return {};
        }
        return async_reflection_cache_.GetOrCreateLinkedListNode(node_cls, [&]() {
            secondary_compositor::LinkedListNodeClassMeta created{};
            created.item_field = bindings_.class_get_field_from_name(node_cls, "item");
            created.next_field = bindings_.class_get_field_from_name(node_cls, "next");
            return created;
        });
    };

    // Zero-allocation fast path for the overwhelmingly common single-callback completion.
    {
        void* initial_head = nullptr;
        std::int32_t initial_count = 0;
        bindings_.field_get_value(linked_list, head_field, &initial_head);
        bindings_.field_get_value(linked_list, count_field, &initial_count);
        if (initial_head == nullptr || initial_count <= 0) {
            record_resolve_time();
            if (fallback != nullptr) {
                fallback(async_op, method_info);
            }
            return;
        }
        if (initial_count == 1) {
            const auto node_meta = resolve_node_meta(initial_head);
            if (node_meta.item_field != nullptr) {
                void* item_delegate = nullptr;
                bindings_.field_get_value(initial_head, node_meta.item_field, &item_delegate);
                if (item_delegate == nullptr) {
                    record_resolve_time();
                    if (fallback != nullptr) {
                        fallback(async_op, method_info);
                    }
                    return;
                }
                const auto resolved_owner =
                    ResolveDelegateListCallbackOwnerAt(delegate_list, item_delegate, 0u);
                if (!resolved_owner.stale_generation) {
                    record_resolve_time();
                    const std::uintptr_t prev_token = EnterSlotContext(resolved_owner.slot);
                    ScopedContextGuard guard(this, prev_token);
                    if (fallback != nullptr) {
                        fallback(async_op, method_info);
                    }
                    return;
                }
            }
        }
    }

    struct SnapshotEntry {
        void* delegate_obj = nullptr;
        ResolvedCallbackOwner owner{};
    };

    enum class SnapshotStatus : std::uint8_t {
        Empty = 0,
        Populated = 1,
        ReadFailed = 2,
    };

    auto collect_snapshot = [&](std::vector<SnapshotEntry>& out_entries,
                                bool& out_heterogeneous,
                                bool& out_has_owner,
                                std::size_t& out_uniform_slot,
                                std::uint64_t& out_stale_seen) -> SnapshotStatus {
        out_entries.clear();
        out_heterogeneous = false;
        out_has_owner = false;
        out_uniform_slot = 0u;
        out_stale_seen = 0u;

        void* head = nullptr;
        std::int32_t count = 0;
        bindings_.field_get_value(linked_list, head_field, &head);
        bindings_.field_get_value(linked_list, count_field, &count);
        if (head == nullptr || count <= 0) {
            return SnapshotStatus::Empty;
        }

        out_entries.reserve(static_cast<std::size_t>(count));
        std::vector<std::pair<void*, std::size_t>> occurrence_counts;
        void* node = head;
        void* item_field = nullptr;
        void* next_field = nullptr;

        for (std::int32_t idx = 0; idx < count && node != nullptr; ++idx) {
            if (item_field == nullptr) {
                const auto node_meta = resolve_node_meta(node);
                item_field = node_meta.item_field;
                next_field = node_meta.next_field;
                if (item_field == nullptr || next_field == nullptr) {
                    return SnapshotStatus::ReadFailed;
                }
            }
            void* item_delegate = nullptr;
            bindings_.field_get_value(node, item_field, &item_delegate);
            if (item_delegate != nullptr) {
                std::size_t occ = 0u;
                bool found_occ = false;
                for (auto& kv : occurrence_counts) {
                    if (kv.first == item_delegate) {
                        occ = kv.second++;
                        found_occ = true;
                        break;
                    }
                }
                if (!found_occ) {
                    occurrence_counts.emplace_back(item_delegate, 1u);
                }

                const auto resolved_owner =
                    ResolveDelegateListCallbackOwnerAt(delegate_list, item_delegate, occ);
                if (resolved_owner.stale_generation) {
                    ++out_stale_seen;
                }
                if (!out_has_owner) {
                    out_has_owner = true;
                    out_uniform_slot = resolved_owner.slot;
                } else if (out_uniform_slot != resolved_owner.slot) {
                    out_heterogeneous = true;
                }
                out_entries.push_back({item_delegate, resolved_owner});
            }
            void* next_node = nullptr;
            bindings_.field_get_value(node, next_field, &next_node);
            node = next_node;
            if (node == head) {
                break;
            }
        }
        return out_entries.empty() ? SnapshotStatus::Empty : SnapshotStatus::Populated;
    };

    std::vector<SnapshotEntry> snapshot;
    bool heterogeneous = false;
    bool has_owner = false;
    std::size_t uniform_slot = 0u;
    std::uint64_t stale_seen = 0u;

    const SnapshotStatus initial_status =
        collect_snapshot(snapshot, heterogeneous, has_owner, uniform_slot, stale_seen);
    if (initial_status == SnapshotStatus::Empty) {
        record_resolve_time();
        if (fallback != nullptr) {
            fallback(async_op, method_info);
        }
        return;
    }
    if (initial_status == SnapshotStatus::ReadFailed) {
        record_resolve_time();
        ++async_callback_stats_.completion_drain_failures;
        // Refuse generic fallback when a non-empty delegate list cannot be inspected safely.
        return;
    }

    // Fast path: a single live callback cannot invalidate a subsequent callback in the same drain,
    // so Unity can invoke & clear natively. Multiple callbacks always drain one by one so each
    // entry re-validates (slot, generation) live in case an earlier callback closes/reopens a slot.
    if (!heterogeneous && stale_seen == 0u && snapshot.size() <= 1u) {
        record_resolve_time();
        const std::uintptr_t prev_token = has_owner ? EnterSlotContext(uniform_slot) : CurrentContextToken();
        ScopedContextGuard guard(this, prev_token);
        if (fallback != nullptr) {
            fallback(async_op, method_info);
        }
        return;
    }

    // Multi-session or retired-generation completion: capture AsyncOperationHandle<T> via
    // AsyncOperationBase<T>.get_Handle(), delegate list teardown/node pooling to Unity's own
    // DelegateList<T>.Clear(), invoke only live callbacks in their individual owner contexts,
    // then run Unity's original InvokeCompletionEvent to finish TaskCompletionSource and
    // m_InDeferredComplete cleanup.
    if (op_meta != nullptr && !op_meta->get_handle_resolved) {
        op_meta->get_handle_mi = FindMethodInClassHierarchy(bindings_, op_cls, "get_Handle", 0);
        op_meta->get_handle_resolved = true;
    }
    if (dl_meta != nullptr && !dl_meta->clear_resolved) {
        dl_meta->clear_mi = bindings_.class_get_method_from_name
            ? bindings_.class_get_method_from_name(dl_cls, "Clear", 0)
            : nullptr;
        dl_meta->clear_resolved = true;
    }
    const void* get_handle_mi = op_meta ? op_meta->get_handle_mi : nullptr;
    const void* clear_mi = dl_meta ? dl_meta->clear_mi : nullptr;
    record_resolve_time();

    auto abort_and_clear_unsafe_list = [&]() {
        async_callback_stats_.stale_callbacks += stale_seen;
        ++async_callback_stats_.completion_drain_failures;
        if (clear_mi == nullptr || bindings_.runtime_invoke == nullptr) {
            return;
        }
        void* clear_exc = nullptr;
        bindings_.runtime_invoke(clear_mi, delegate_list, nullptr, &clear_exc);
        if (clear_exc != nullptr && bindings_.debug_log_exception != nullptr) {
            bindings_.debug_log_exception(clear_exc, nullptr);
        }
        void* cleared_head = nullptr;
        std::int32_t cleared_count = 0;
        bindings_.field_get_value(linked_list, head_field, &cleared_head);
        bindings_.field_get_value(linked_list, count_field, &cleared_count);
        UntrackDelegateListAll(delegate_list);
        // Only run Unity's generic completion teardown once the delegate list is verified empty,
        // ensuring zero stale or wrong-context callbacks ever execute while still finalizing
        // TaskCompletionSource / m_InDeferredComplete state.
        if (clear_exc == nullptr && cleared_head == nullptr && cleared_count <= 0 &&
            fallback != nullptr) {
            fallback(async_op, method_info);
        }
    };

    if (get_handle_mi == nullptr || clear_mi == nullptr || bindings_.runtime_invoke == nullptr) {
        abort_and_clear_unsafe_list();
        return;
    }

    void* handle_exc = nullptr;
    void* boxed_handle = bindings_.runtime_invoke(get_handle_mi, async_op, nullptr, &handle_exc);
    if (handle_exc != nullptr || boxed_handle == nullptr) {
        if (handle_exc != nullptr && bindings_.debug_log_exception != nullptr) {
            bindings_.debug_log_exception(handle_exc, nullptr);
        }
        abort_and_clear_unsafe_list();
        return;
    }

    void* handle_arg = boxed_handle;
    if (bindings_.object_unbox != nullptr && bindings_.class_is_valuetype != nullptr) {
        void* handle_cls = bindings_.object_get_class(boxed_handle);
        if (handle_cls != nullptr && bindings_.class_is_valuetype(handle_cls)) {
            handle_arg = bindings_.object_unbox(boxed_handle);
        }
    }

    constexpr int kMaxReentrantDrainPasses = 8;
    bool list_drained_cleanly = false;
    bool read_failed_reentrantly = false;
    for (int pass = 0; pass < kMaxReentrantDrainPasses; ++pass) {
        if (pass > 0) {
            const SnapshotStatus pass_status =
                collect_snapshot(snapshot, heterogeneous, has_owner, uniform_slot, stale_seen);
            if (pass_status == SnapshotStatus::Empty) {
                list_drained_cleanly = true;
                break;
            }
            if (pass_status == SnapshotStatus::ReadFailed) {
                ++async_callback_stats_.completion_drain_failures;
                read_failed_reentrantly = true;
                break;
            }
        }
        async_callback_stats_.stale_callbacks += stale_seen;
        if (heterogeneous) {
            ++async_callback_stats_.split_invokes;
        }

        // Delegate node recycling and list reset to Unity's own DelegateList<T>.Clear().
        void* clear_exc = nullptr;
        bindings_.runtime_invoke(clear_mi, delegate_list, nullptr, &clear_exc);
        if (clear_exc != nullptr && bindings_.debug_log_exception != nullptr) {
            bindings_.debug_log_exception(clear_exc, nullptr);
        }
        void* cleared_head = nullptr;
        std::int32_t cleared_count = 0;
        bindings_.field_get_value(linked_list, head_field, &cleared_head);
        bindings_.field_get_value(linked_list, count_field, &cleared_count);
        const bool clear_failed = (clear_exc != nullptr || cleared_head != nullptr || cleared_count > 0);
        UntrackDelegateListAll(delegate_list);

        for (const auto& entry : snapshot) {
            if (entry.delegate_obj == nullptr || entry.owner.stale_generation) {
                continue;
            }
            // Re-validate (slot, generation) live immediately before invoking: an earlier
            // callback in the same completion drain may have destroyed and reopened this slot.
            if (entry.owner.slot > 0u && entry.owner.slot < kMaxSlots) {
                const auto& live_slot = slots_[entry.owner.slot];
                if (!live_slot.spawned ||
                    (entry.owner.generation != 0u && live_slot.generation != entry.owner.generation)) {
                    ++async_callback_stats_.stale_callbacks;
                    continue;
                }
            }
            const std::uintptr_t prev_token = EnterSlotContext(entry.owner.slot);
            ScopedContextGuard cb_guard(this, prev_token);
            InvokeSingleDelegateListCallback(entry.delegate_obj, handle_arg);
        }

        if (clear_failed) {
            ++async_callback_stats_.completion_drain_failures;
            // Never re-drain or fall through to Unity's InvokeCompletionEvent while the
            // uncleared list still holds already-invoked callbacks (would double-invoke in slot 0).
            return;
        }

        // Check whether any callback reentrantly added a new completion listener.
        void* post_head = nullptr;
        std::int32_t post_count = 0;
        bindings_.field_get_value(linked_list, head_field, &post_head);
        bindings_.field_get_value(linked_list, count_field, &post_count);
        if (post_head == nullptr || post_count <= 0) {
            list_drained_cleanly = true;
            break;
        }
    }

    if (!list_drained_cleanly && !read_failed_reentrantly) {
        ++async_callback_stats_.reentrant_drain_limit_exceeded;
        ++async_callback_stats_.completion_drain_failures;
    }

    // Finish AsyncOperationBase<T> internal completion (TaskCompletionSource + m_InDeferredComplete = false)
    // only when the delegate list is confirmed empty so callbacks are never invoked twice.
    if (list_drained_cleanly && fallback != nullptr) {
        fallback(async_op, method_info);
    }
}

void SecondaryCompositorBootstrap::PruneDeadTrackedTweens() noexcept {
    for (auto it = tracked_tweens_.begin(); it != tracked_tweens_.end();) {
        if (ResolveHandle(it->second.weak_tween) != it->first) {
            FreeHandle(it->second.weak_tween);
            it = tracked_tweens_.erase(it);
        } else {
            ++it;
        }
    }
    ++context_switch_profile_.tween_prunes;
    tween_prune_threshold_ = std::max<std::size_t>(256u, tracked_tweens_.size() * 2u);
}

void SecondaryCompositorBootstrap::ReleaseAllTrackedTweens() noexcept {
    for (auto& [raw, entry] : tracked_tweens_) {
        (void)raw;
        FreeHandle(entry.weak_tween);
    }
    tracked_tweens_.clear();
    tween_prune_threshold_ = 256u;
}

void SecondaryCompositorBootstrap::TrackTweenOwner(
    void* tween,
    std::size_t owner_slot,
    std::uint64_t owner_generation) {
    if (tween == nullptr) {
        return;
    }
    if (tracked_tweens_.size() >= tween_prune_threshold_) {
        PruneDeadTrackedTweens();
    }
    auto it = tracked_tweens_.find(tween);
    if (it != tracked_tweens_.end()) {
        if (owner_slot == 0u) {
            FreeHandle(it->second.weak_tween);
            tracked_tweens_.erase(it);
        } else if (ResolveHandle(it->second.weak_tween) == tween) {
            it->second.owner_slot = owner_slot;
            it->second.owner_generation = owner_generation;
        } else {
            FreeHandle(it->second.weak_tween);
            const std::uintptr_t weak = AllocCallbackTrackingHandle(tween);
            if (weak == 0u) {
                tracked_tweens_.erase(it);
            } else {
                it->second = {weak, owner_slot, owner_generation};
            }
        }
        return;
    }
    if (owner_slot == 0u) {
        return;
    }
    const std::uintptr_t weak = AllocCallbackTrackingHandle(tween);
    if (weak == 0u) {
        return;
    }
    tracked_tweens_.emplace(tween, TrackedTweenOwner{weak, owner_slot, owner_generation});
    if (tracked_tweens_.size() > context_switch_profile_.tween_max_tracked) {
        context_switch_profile_.tween_max_tracked = tracked_tweens_.size();
    }
}

void SecondaryCompositorBootstrap::UntrackTweenOwner(void* tween) noexcept {
    if (tween == nullptr) {
        return;
    }
    if (auto it = tracked_tweens_.find(tween); it != tracked_tweens_.end()) {
        FreeHandle(it->second.weak_tween);
        tracked_tweens_.erase(it);
    }
}

SecondaryCompositorBootstrap::ResolvedCallbackOwner
SecondaryCompositorBootstrap::ResolveTweenOwner(void* tween) const noexcept {
    ResolvedCallbackOwner out{};
    if (tween == nullptr) {
        return out;
    }
    const auto it = tracked_tweens_.find(tween);
    if (it != tracked_tweens_.end() && ResolveHandle(it->second.weak_tween) == tween) {
        const auto& entry = it->second;
        if (entry.owner_slot > 0u && entry.owner_slot < kMaxSlots) {
            const auto& slot = slots_[entry.owner_slot];
            if (slot.spawned && entry.owner_generation != 0u &&
                slot.generation == entry.owner_generation) {
                out.slot = entry.owner_slot;
            } else {
                out.slot = 0u;
                out.stale_generation = true;
            }
        }
    }
    return out;
}

void SecondaryCompositorBootstrap::HandleTweenAddActive(
    void* tween,
    void (*fallback)(void*, const void*),
    const void* method_info) {
    bool tracked = false;
    if (resolved_ && IsCurrentThreadMain() && tween != nullptr) {
        std::size_t owner_slot = active_context_slot_;
        std::uint64_t owner_generation = 0u;
        if (owner_slot > 0u && owner_slot < kMaxSlots && slots_[owner_slot].spawned) {
            owner_generation = slots_[owner_slot].generation;
        } else {
            owner_slot = 0u;
        }
        TrackTweenOwner(tween, owner_slot, owner_generation);
        tracked = true;
    }
    try {
        if (fallback != nullptr) {
            fallback(tween, method_info);
        }
    } catch (...) {
        if (tracked) {
            UntrackTweenOwner(tween);
        }
        throw;
    }
}

void SecondaryCompositorBootstrap::HandleTweenDespawn(
    void* tween,
    bool modify_active_lists,
    TweenDespawnCallback fallback,
    const void* method_info) {
    // Run Despawn first so onKill executes inside the tween's validated owner context
    // (or is skipped if retired) before the recycled Tween returns to DOTween's pool.
    if (fallback != nullptr) {
        fallback(tween, modify_active_lists, method_info);
    }
    if (resolved_ && IsCurrentThreadMain() && tween != nullptr) {
        UntrackTweenOwner(tween);
    }
}

bool SecondaryCompositorBootstrap::HandleTweenOnCallback(
    void* callback,
    void* tween,
    TweenOnCallbackFn fallback,
    const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && tween != nullptr) {
        const auto resolved_owner = ResolveTweenOwner(tween);
        if (resolved_owner.stale_generation) {
            ++async_callback_stats_.tween_stale_callbacks;
            // Skip retired-session user callbacks without faulting DOTween safe mode;
            // DOTween's own Update/Despawn lifecycle still recycles the Tween cleanly.
            return true;
        }
        if (resolved_owner.slot > 0u) {
            ++async_callback_stats_.tween_callbacks_routed;
        }
        prev_token = EnterSlotContext(resolved_owner.slot);
    }
    ScopedContextGuard guard(this, prev_token);
    return fallback != nullptr ? fallback(callback, tween, method_info) : false;
}

void SecondaryCompositorBootstrap::PruneDeadTrackedUniTaskRunnersLocked() noexcept {
    for (auto it = tracked_unitask_runners_.begin(); it != tracked_unitask_runners_.end();) {
        if (ResolveHandle(it->second.weak_runner) != it->first) {
            FreeHandle(it->second.weak_runner);
            it = tracked_unitask_runners_.erase(it);
        } else {
            ++it;
        }
    }
    ++context_switch_profile_.unitask_prunes;
    unitask_prune_threshold_ = std::max<std::size_t>(256u, tracked_unitask_runners_.size() * 2u);
}

void SecondaryCompositorBootstrap::ReleaseAllTrackedUniTaskRunners() noexcept {
    std::lock_guard<std::mutex> lock(unitask_mutex_);
    for (auto& [raw, entry] : tracked_unitask_runners_) {
        (void)raw;
        FreeHandle(entry.weak_runner);
    }
    tracked_unitask_runners_.clear();
    unitask_prune_threshold_ = 256u;
}

void SecondaryCompositorBootstrap::TrackUniTaskRunner(
    void* runner,
    std::size_t owner_slot,
    std::uint64_t owner_generation) {
    if (runner == nullptr) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(unitask_mutex_);
        if (tracked_unitask_runners_.size() >= unitask_prune_threshold_) {
            PruneDeadTrackedUniTaskRunnersLocked();
        }
        auto it = tracked_unitask_runners_.find(runner);
        if (it != tracked_unitask_runners_.end()) {
            if (owner_slot == 0u) {
                FreeHandle(it->second.weak_runner);
                tracked_unitask_runners_.erase(it);
            } else if (ResolveHandle(it->second.weak_runner) == runner) {
                it->second.owner_slot = owner_slot;
                it->second.owner_generation = owner_generation;
            } else {
                FreeHandle(it->second.weak_runner);
                const std::uintptr_t weak = AllocCallbackTrackingHandle(runner);
                if (weak == 0u) {
                    tracked_unitask_runners_.erase(it);
                } else {
                    it->second = {weak, owner_slot, owner_generation};
                }
            }
        } else if (owner_slot != 0u) {
            if (const std::uintptr_t weak = AllocCallbackTrackingHandle(runner); weak != 0u) {
                tracked_unitask_runners_.emplace(
                    runner, TrackedUniTaskRunner{weak, owner_slot, owner_generation});
            }
        }
        if (tracked_unitask_runners_.size() > context_switch_profile_.unitask_max_tracked) {
            context_switch_profile_.unitask_max_tracked = tracked_unitask_runners_.size();
        }
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    context_switch_profile_.unitask_track_wall_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
}

void SecondaryCompositorBootstrap::UntrackUniTaskRunner(void* runner) noexcept {
    if (runner == nullptr) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(unitask_mutex_);
        if (auto it = tracked_unitask_runners_.find(runner); it != tracked_unitask_runners_.end()) {
            FreeHandle(it->second.weak_runner);
            tracked_unitask_runners_.erase(it);
        }
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    context_switch_profile_.unitask_untrack_wall_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
}

SecondaryCompositorBootstrap::ResolvedCallbackOwner
SecondaryCompositorBootstrap::ResolveUniTaskRunnerOwner(void* runner) const noexcept {
    ResolvedCallbackOwner out{};
    if (runner == nullptr) {
        return out;
    }
    const auto start = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(unitask_mutex_);
        const auto it = tracked_unitask_runners_.find(runner);
        if (it != tracked_unitask_runners_.end() && ResolveHandle(it->second.weak_runner) == runner) {
            const auto& entry = it->second;
            out.tracked = true;
            if (entry.owner_slot > 0u && entry.owner_slot < kMaxSlots) {
                const auto& slot = slots_[entry.owner_slot];
                if (slot.spawned && entry.owner_generation != 0u &&
                    slot.generation == entry.owner_generation) {
                    out.slot = entry.owner_slot;
                } else {
                    out.slot = 0u;
                    out.stale_generation = true;
                }
            }
        }
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    context_switch_profile_.unitask_resolve_wall_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
    return out;
}

void* SecondaryCompositorBootstrap::CreateOperationCanceledException() noexcept {
    if (bindings_.operation_canceled_exception_class == nullptr ||
        bindings_.operation_canceled_exception_ctor == nullptr ||
        bindings_.object_new == nullptr || bindings_.runtime_invoke == nullptr) {
        return nullptr;
    }
    void* obj = bindings_.object_new(bindings_.operation_canceled_exception_class);
    if (obj == nullptr) {
        return nullptr;
    }
    void* exc = nullptr;
    bindings_.runtime_invoke(bindings_.operation_canceled_exception_ctor, obj, nullptr, &exc);
    return exc == nullptr ? obj : nullptr;
}

void SecondaryCompositorBootstrap::HandleUniTaskSetStateMachine(
    void* state_machine_ref,
    void** runner_field_ref,
    UniTaskSetStateMachineFn fallback,
    const void* method_info) {
    if (fallback != nullptr) {
        fallback(state_machine_ref, runner_field_ref, method_info);
    }
    if (!resolved_ || runner_field_ref == nullptr) {
        return;
    }
    void* runner = *runner_field_ref;
    if (runner == nullptr) {
        return;
    }
    if (!IsCurrentThreadMain()) {
        // Worker-thread tasks belong to the neutral host; clear any stale pooled entry.
        UntrackUniTaskRunner(runner);
        return;
    }
    std::size_t owner_slot = active_context_slot_;
    std::uint64_t owner_generation = 0u;
    if (owner_slot > 0u && owner_slot < kMaxSlots && slots_[owner_slot].spawned) {
        owner_generation = slots_[owner_slot].generation;
    } else {
        owner_slot = 0u;
    }
    TrackUniTaskRunner(runner, owner_slot, owner_generation);
}

void SecondaryCompositorBootstrap::HandleUniTaskRun(
    void* runner,
    void (*fallback)(void*, const void*),
    const void* method_info,
    std::size_t runner_kind) {
    if (!resolved_ || !IsCurrentThreadMain() || runner == nullptr) {
        if (fallback != nullptr) {
            fallback(runner, method_info);
        }
        return;
    }
    const auto resolved_owner = ResolveUniTaskRunnerOwner(runner);
    if (resolved_owner.stale_generation) {
        ++async_callback_stats_.unitask_stale_runs;
        UntrackUniTaskRunner(runner);

        // Retired session: never resume user MoveNext() against neutral or reopened state.
        // Return AsyncUniTaskVoid<T> runners cleanly to TaskPool, and cancel awaitable
        // AsyncUniTask<T> / AsyncUniTask<T, R> runners via SetException(OperationCanceledException)
        // so awaiters unblock and recycle the runner through GetResult -> TryReturn.
        if (bindings_.object_get_class != nullptr && bindings_.class_get_method_from_name != nullptr &&
            bindings_.runtime_invoke != nullptr) {
            void* runner_cls = bindings_.object_get_class(runner);
            if (runner_cls != nullptr) {
                if (runner_kind == 0u) {
                    if (const void* return_mi = bindings_.class_get_method_from_name(runner_cls, "Return", 0)) {
                        void* exc = nullptr;
                        bindings_.runtime_invoke(return_mi, runner, nullptr, &exc);
                        if (exc == nullptr) {
                            ++async_callback_stats_.unitask_stale_cleaned;
                        }
                    }
                } else {
                    const void* set_exc_mi = bindings_.class_get_method_from_name(runner_cls, "SetException", 1);
                    void* oce = set_exc_mi ? CreateOperationCanceledException() : nullptr;
                    if (set_exc_mi != nullptr && oce != nullptr) {
                        void* args[1]{oce};
                        void* exc = nullptr;
                        bindings_.runtime_invoke(set_exc_mi, runner, args, &exc);
                        if (exc == nullptr) {
                            ++async_callback_stats_.unitask_stale_cleaned;
                        }
                    }
                }
            }
        }
        return;
    }
    if (resolved_owner.slot > 0u) {
        ++async_callback_stats_.unitask_runs_routed;
    }
    const std::uintptr_t prev_token = EnterSlotContext(resolved_owner.slot);
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(runner, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleUniTaskReturn(
    void* runner,
    void (*fallback)(void*, const void*),
    const void* method_info) {
    // Clear ownership before TaskPool.TryPush so a concurrent pop cannot race with Untrack.
    if (resolved_ && runner != nullptr) {
        UntrackUniTaskRunner(runner);
    }
    if (fallback != nullptr) {
        fallback(runner, method_info);
    }
}

bool SecondaryCompositorBootstrap::HandleUniTaskTryReturn(
    void* runner,
    UniTaskTryReturnFn fallback,
    const void* method_info) {
    if (resolved_ && runner != nullptr) {
        UntrackUniTaskRunner(runner);
    }
    return fallback != nullptr ? fallback(runner, method_info) : false;
}

void SecondaryCompositorBootstrap::RecordStateMachineMismatch(
    StateMachineOwnerKind kind,
    void* owner_class) noexcept {
    ++async_callback_stats_.sm_context_mismatches;
    const auto kind_idx = static_cast<std::size_t>(kind);
    if (kind_idx < kStateMachineOwnerKindSlots) {
        ++async_callback_stats_.sm_mismatch_by_kind[kind_idx];
    }
    const char* name = (owner_class != nullptr && bindings_.class_get_name != nullptr)
        ? bindings_.class_get_name(owner_class)
        : nullptr;
    if (name == nullptr || name[0] == '\0') {
        return;
    }
    for (std::size_t i = 0u; i < async_callback_stats_.sm_mismatch_site_count; ++i) {
        auto& site = async_callback_stats_.sm_mismatch_sites[i];
        if (site.class_name != nullptr && std::strcmp(site.class_name, name) == 0) {
            ++site.count;
            return;
        }
    }
    if (async_callback_stats_.sm_mismatch_site_count < kMaxMismatchSites) {
        async_callback_stats_.sm_mismatch_sites[async_callback_stats_.sm_mismatch_site_count++] = {name, 1u};
    }
}

}  // namespace single_window::adapters::sessions::dofus
