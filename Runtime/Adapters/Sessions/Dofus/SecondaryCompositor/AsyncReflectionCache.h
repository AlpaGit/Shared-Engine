#pragma once

#include <unordered_map>

namespace single_window::adapters::sessions::dofus::secondary_compositor {

struct AsyncOpClassMeta {
    void* completed_field = nullptr;
    const void* get_handle_mi = nullptr;
    bool get_handle_resolved = false;
};

struct DelegateListClassMeta {
    void* cbs_field = nullptr;
    const void* clear_mi = nullptr;
    bool clear_resolved = false;
};

struct LinkedListClassMeta {
    void* head_field = nullptr;
    void* count_field = nullptr;
};

struct LinkedListNodeClassMeta {
    void* item_field = nullptr;
    void* next_field = nullptr;
};

// Owns per-class IL2CPP reflection metadata caches for Addressables AsyncOperation /
// DelegateList / LinkedList / Action.Invoke hot paths (populated lazily once per class).
class AsyncReflectionCache final {
public:
    template <typename Factory>
    AsyncOpClassMeta& GetOrCreateAsyncOp(void* klass, Factory&& factory) {
        auto it = async_op_meta_.find(klass);
        if (it == async_op_meta_.end()) {
            it = async_op_meta_.emplace(klass, factory()).first;
        }
        return it->second;
    }

    template <typename Factory>
    DelegateListClassMeta& GetOrCreateDelegateList(void* klass, Factory&& factory) {
        auto it = delegate_list_meta_.find(klass);
        if (it == delegate_list_meta_.end()) {
            it = delegate_list_meta_.emplace(klass, factory()).first;
        }
        return it->second;
    }

    template <typename Factory>
    LinkedListClassMeta& GetOrCreateLinkedList(void* klass, Factory&& factory) {
        auto it = linked_list_meta_.find(klass);
        if (it == linked_list_meta_.end()) {
            it = linked_list_meta_.emplace(klass, factory()).first;
        }
        return it->second;
    }

    template <typename Factory>
    LinkedListNodeClassMeta GetOrCreateLinkedListNode(void* klass, Factory&& factory) {
        auto it = linked_list_node_meta_.find(klass);
        if (it == linked_list_node_meta_.end()) {
            it = linked_list_node_meta_.emplace(klass, factory()).first;
        }
        return it->second;
    }

    template <typename Factory>
    const void* GetOrCreateDelegateInvoke(void* klass, Factory&& factory) {
        if (const auto it = delegate_invoke_mi_.find(klass); it != delegate_invoke_mi_.end()) {
            return it->second;
        }
        const void* mi = factory();
        delegate_invoke_mi_.emplace(klass, mi);
        return mi;
    }

    void Clear() noexcept {
        async_op_meta_.clear();
        delegate_list_meta_.clear();
        linked_list_meta_.clear();
        linked_list_node_meta_.clear();
        delegate_invoke_mi_.clear();
    }

private:
    std::unordered_map<void*, AsyncOpClassMeta> async_op_meta_{};
    std::unordered_map<void*, DelegateListClassMeta> delegate_list_meta_{};
    std::unordered_map<void*, LinkedListClassMeta> linked_list_meta_{};
    std::unordered_map<void*, LinkedListNodeClassMeta> linked_list_node_meta_{};
    std::unordered_map<void*, const void*> delegate_invoke_mi_{};
};

}  // namespace single_window::adapters::sessions::dofus::secondary_compositor
