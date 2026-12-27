#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"

#include <algorithm>
#include <cstring>

namespace single_window::adapters::sessions::dofus {

namespace {

constexpr int kFieldStaticFlag = 0x0010;
constexpr int kFieldInitOnlyFlag = 0x0020;
constexpr int kFieldLiteralFlag = 0x0040;
constexpr int kTypeInterfaceFlag = 0x0020;
constexpr int kTypeAbstractFlag = 0x0080;

bool IsKnownImmutableDotNetType(const char* ns, const char* name) noexcept {
    if (ns == nullptr || name == nullptr) {
        return false;
    }
    if (std::strcmp(ns, "System") == 0) {
        return std::strcmp(name, "String") == 0 || std::strcmp(name, "Type") == 0;
    }
    if (std::strcmp(ns, "System.Text.RegularExpressions") == 0) {
        return std::strcmp(name, "Regex") == 0;
    }
    if (std::strcmp(ns, "System.Globalization") == 0) {
        return std::strcmp(name, "CultureInfo") == 0;
    }
    if (std::strcmp(ns, "System.Collections.ObjectModel") == 0) {
        return std::strcmp(name, "ReadOnlyCollection`1") == 0;
    }
    return false;
}

}  // namespace

bool SecondaryCompositorBootstrap::IsDedicatedStaticField(void* field) const noexcept {
    if (field == nullptr) {
        return true;
    }
    if (field == bindings_.launcher_primary_link_static_field ||
        field == bindings_.ui_tracker_document_static_field ||
        field == bindings_.ui_tracker_root_static_field ||
        field == bindings_.ui_layers_list_static_field) {
        return true;
    }
    for (void* opt_field : bindings_.options_loaded_static_fields) {
        if (field == opt_field) {
            return true;
        }
    }
    for (void* layer_field : bindings_.ui_layers_slot_static_fields) {
        if (field == layer_field) {
            return true;
        }
    }
    return false;
}

bool SecondaryCompositorBootstrap::IsConstructibleCollectionClass(void* type_class) const noexcept {
    if (type_class == nullptr || bindings_.class_get_method_from_name == nullptr ||
        bindings_.class_get_name == nullptr) {
        return false;
    }
    if (bindings_.class_get_rank != nullptr && bindings_.class_get_rank(type_class) != 0) {
        return false;
    }
    const char* name = bindings_.class_get_name(type_class);
    if (name == nullptr || std::strchr(name, '[') != nullptr) {
        return false;
    }
    if (bindings_.class_get_method_from_name(type_class, ".ctor", 0) == nullptr) {
        return false;
    }
    return std::strstr(name, "Dictionary") != nullptr ||
           std::strstr(name, "List`") != nullptr ||
           std::strstr(name, "HashSet") != nullptr ||
           std::strstr(name, "Queue`") != nullptr ||
           (!targets_.collection_pool_type.empty() && targets_.collection_pool_type == name);
}

bool SecondaryCompositorBootstrap::IsSupportedReadonlyRefArrayClass(void* type_class) const noexcept {
    if (type_class == nullptr || bindings_.class_get_rank == nullptr ||
        bindings_.class_get_element_class == nullptr || bindings_.class_is_valuetype == nullptr) {
        return false;
    }
    if (bindings_.class_get_rank(type_class) != 1) {
        return false;
    }
    void* elem = bindings_.class_get_element_class(type_class);
    return elem != nullptr && !bindings_.class_is_valuetype(elem);
}

bool SecondaryCompositorBootstrap::IsImmutableStaticType(
    void* type_class,
    std::array<void*, 16>& visited,
    std::size_t visited_count,
    int depth) const noexcept {
    if (type_class == nullptr || depth > 4 ||
        bindings_.class_get_name == nullptr || bindings_.class_get_namespace == nullptr ||
        bindings_.class_get_parent == nullptr || bindings_.class_get_flags == nullptr ||
        bindings_.class_get_rank == nullptr || bindings_.class_get_fields == nullptr ||
        bindings_.field_get_flags == nullptr || bindings_.field_get_type == nullptr ||
        bindings_.class_from_type == nullptr || bindings_.class_is_valuetype == nullptr) {
        return false;
    }
    for (std::size_t i = 0u; i < visited_count; ++i) {
        if (visited[i] == type_class) {
            return true;
        }
    }
    if (IsKnownImmutableDotNetType(
            bindings_.class_get_namespace(type_class),
            bindings_.class_get_name(type_class))) {
        return true;
    }
    if (bindings_.system_delegate_class != nullptr &&
        bindings_.class_is_assignable_from != nullptr &&
        bindings_.class_is_assignable_from(bindings_.system_delegate_class, type_class)) {
        return true;
    }
    if (bindings_.class_get_rank(type_class) > 0 || IsConstructibleCollectionClass(type_class)) {
        return false;
    }
    const int type_flags = bindings_.class_get_flags(type_class);
    if ((type_flags & kTypeInterfaceFlag) != 0 || (type_flags & kTypeAbstractFlag) != 0) {
        return false;
    }
    if (visited_count >= visited.size()) {
        return false;
    }
    visited[visited_count] = type_class;
    const std::size_t next_visited = visited_count + 1u;
    const bool is_vt = bindings_.class_is_valuetype(type_class);

    for (void* cur = type_class;
         cur != nullptr && cur != bindings_.system_object_class && cur != bindings_.system_value_type_class;
         cur = bindings_.class_get_parent(cur)) {
        void* iter = nullptr;
        while (void* field = bindings_.class_get_fields(cur, &iter)) {
            const int fflags = bindings_.field_get_flags(field);
            if ((fflags & kFieldStaticFlag) != 0) {
                continue;
            }
            if (!is_vt && (fflags & kFieldInitOnlyFlag) == 0) {
                return false;
            }
            const void* ftype = bindings_.field_get_type(field);
            void* fcls = ftype != nullptr ? bindings_.class_from_type(ftype) : nullptr;
            if (!IsImmutableStaticType(fcls, visited, next_visited, depth + 1)) {
                return false;
            }
        }
    }
    return true;
}

void* SecondaryCompositorBootstrap::ConstructZeroArgObject(void* klass) noexcept {
    if (klass == nullptr || bindings_.class_get_method_from_name == nullptr ||
        bindings_.object_new == nullptr || bindings_.runtime_invoke == nullptr) {
        return nullptr;
    }
    const void* ctor = bindings_.class_get_method_from_name(klass, ".ctor", 0);
    if (ctor == nullptr) {
        return nullptr;
    }
    void* obj = bindings_.object_new(klass);
    if (obj == nullptr) {
        return nullptr;
    }
    void* exc = nullptr;
    bindings_.runtime_invoke(ctor, obj, nullptr, &exc);
    return exc == nullptr ? obj : nullptr;
}

bool SecondaryCompositorBootstrap::IsRefArrayAllNull(void* host_array) const noexcept {
    if (host_array == nullptr || bindings_.array_length == nullptr) {
        return false;
    }
    const std::uint32_t len = bindings_.array_length(host_array);
    auto** host_slots = reinterpret_cast<void**>(
        static_cast<std::uint8_t*>(host_array) + bindings_.array_header_bytes);
    for (std::uint32_t i = 0u; i < len; ++i) {
        if (host_slots[i] != nullptr) {
            return false;
        }
    }
    return true;
}

void* SecondaryCompositorBootstrap::AllocSecondaryRefArray(
    const StaticRefDescriptor& desc, void* host_array) noexcept {
    if (desc.type_class == nullptr || host_array == nullptr ||
        bindings_.class_get_element_class == nullptr || bindings_.array_length == nullptr ||
        bindings_.array_new == nullptr || bindings_.class_array_element_size == nullptr ||
        bindings_.object_get_class == nullptr) {
        return nullptr;
    }
    void* elem_cls = bindings_.class_get_element_class(desc.type_class);
    if (elem_cls == nullptr ||
        bindings_.class_array_element_size(elem_cls) != static_cast<std::int32_t>(sizeof(void*))) {
        return nullptr;
    }
    const std::uint32_t len = bindings_.array_length(host_array);
    void* new_arr = bindings_.array_new(elem_cls, len);
    if (new_arr == nullptr) {
        return nullptr;
    }
    // Arrays proven empty at primary capture (e.g. UIActionBar.s_externalActionBars) stay empty
    // for new secondary sessions even after Account 1 populates its own slots at runtime.
    if (desc.array_empty_at_capture && !IsConstructibleCollectionClass(elem_cls)) {
        return new_arr;
    }
    auto** host_slots = reinterpret_cast<void**>(
        static_cast<std::uint8_t*>(host_array) + bindings_.array_header_bytes);
    auto** new_slots = reinterpret_cast<void**>(
        static_cast<std::uint8_t*>(new_arr) + bindings_.array_header_bytes);
    for (std::uint32_t i = 0u; i < len; ++i) {
        void* host_elem = host_slots[i];
        if (host_elem == nullptr) {
            continue;
        }
        void* runtime_cls = bindings_.object_get_class(host_elem);
        if (!IsConstructibleCollectionClass(runtime_cls)) {
            return nullptr;
        }
        void* fresh_elem = ConstructZeroArgObject(runtime_cls);
        if (fresh_elem == nullptr) {
            return nullptr;
        }
        if (bindings_.gc_wbarrier_set_field != nullptr) {
            bindings_.gc_wbarrier_set_field(new_arr, &new_slots[i], fresh_elem);
        } else {
            new_slots[i] = fresh_elem;
        }
    }
    return new_arr;
}

// The hub also owns an immutable list populated by its static constructor.
// Only the list of open auction cards belongs to a session.
bool SecondaryCompositorBootstrap::RegisterAuctionCollection(void* owner, void* item_class) {
    if (!owner || !item_class || !bindings_.class_get_element_class ||
        !bindings_.class_get_field_from_name || !bindings_.class_get_fields ||
        !bindings_.field_get_flags || !bindings_.field_get_type || !bindings_.class_from_type) {
        return false;
    }
    auto field_class = [&](void* field) {
        const auto* type = field ? bindings_.field_get_type(field) : nullptr;
        return type ? bindings_.class_from_type(type) : nullptr;
    };
    void* selected = nullptr;
    void* collection = nullptr;
    void* cursor = nullptr;
    while (void* field = bindings_.class_get_fields(owner, &cursor)) {
        const int flags = bindings_.field_get_flags(field);
        if (!(flags & kFieldStaticFlag) || (flags & kFieldLiteralFlag)) continue;
        void* type = field_class(field);
        if (!IsConstructibleCollectionClass(type)) continue;
        void* items = field_class(bindings_.class_get_field_from_name(type, "_items"));
        if (!items || bindings_.class_get_element_class(items) != item_class) continue;
        if (selected) return false;
        selected = field;
        collection = type;
    }
    return selected && RegisterStaticIsolationRefField(owner, selected, collection, true, false, false);
}

bool SecondaryCompositorBootstrap::SeedActionBarLines(void* list_class, void* list_obj) noexcept {
    if (list_class == nullptr || list_obj == nullptr ||
        bindings_.class_get_method_from_name == nullptr || bindings_.runtime_invoke == nullptr) {
        return false;
    }
    const void* add_method = bindings_.class_get_method_from_name(list_class, "Add", 1);
    if (add_method == nullptr) {
        return false;
    }
    // UIActionBar's static constructor seeds line indices 1..12; secondary sessions need their own
    // full pool so their action bars are not blocked by Account 1's already-reserved rows.
    for (std::int32_t row = 1; row <= 12; ++row) {
        void* args[1]{&row};
        void* exc = nullptr;
        bindings_.runtime_invoke(add_method, list_obj, args, &exc);
        if (exc != nullptr) {
            return false;
        }
    }
    return true;
}

bool SecondaryCompositorBootstrap::RegisterStaticIsolationRefField(
    void* owner_class,
    void* field,
    void* field_type_class,
    bool alloc_for_secondary,
    bool seed_action_bar_lines,
    bool is_readonly_ref_array) {
    if (primary_static_isolation_captured_ || field == nullptr || IsDedicatedStaticField(field)) {
        return false;
    }
    for (const auto& existing : static_ref_descs_) {
        if (existing.field == field) {
            return false;
        }
    }
    if (owner_class != nullptr &&
        std::find(static_isolation_classes_.begin(), static_isolation_classes_.end(), owner_class) ==
            static_isolation_classes_.end()) {
        static_isolation_classes_.push_back(owner_class);
    }
    StaticRefDescriptor desc{};
    desc.field = field;
    desc.type_class = field_type_class;
    desc.alloc_for_secondary = alloc_for_secondary;
    desc.seed_action_bar_lines = seed_action_bar_lines;
    desc.is_readonly_ref_array = is_readonly_ref_array;
    static_ref_descs_.push_back(desc);
    if (bindings_.post_process_volume_field != nullptr && field == bindings_.post_process_volume_field) {
        post_process_volume_ref_index_ = static_ref_descs_.size() - 1u;
    }
    return true;
}

StaticIsolationClassStatus SecondaryCompositorBootstrap::RegisterStaticIsolationClass(
    void* klass,
    bool include_readonly_collections,
    void* action_bar_lines_field,
    const std::vector<std::string>& exclude_fields) {
    if (primary_static_isolation_captured_ || klass == nullptr || bindings_.class_get_fields == nullptr ||
        bindings_.field_get_flags == nullptr || bindings_.field_get_type == nullptr ||
        bindings_.class_from_type == nullptr || bindings_.class_is_valuetype == nullptr ||
        bindings_.class_value_size == nullptr ||
        (!exclude_fields.empty() && bindings_.field_get_name == nullptr)) {
        return StaticIsolationClassStatus::InvalidContract;
    }
    // Pre-validate exclude_fields against non-literal static fields so a renamed or duplicate
    // excluded field always fails closed with InvalidContract before classification.
    if (!exclude_fields.empty()) {
        std::vector<bool> matched(exclude_fields.size(), false);
        for (std::size_t i = 0u; i < exclude_fields.size(); ++i) {
            if (exclude_fields[i].empty()) {
                return StaticIsolationClassStatus::InvalidContract;
            }
            for (std::size_t j = i + 1u; j < exclude_fields.size(); ++j) {
                if (exclude_fields[i] == exclude_fields[j]) {
                    return StaticIsolationClassStatus::InvalidContract;
                }
            }
        }
        void* check_iter = nullptr;
        while (void* field = bindings_.class_get_fields(klass, &check_iter)) {
            const int flags = bindings_.field_get_flags(field);
            if ((flags & kFieldStaticFlag) == 0 || (flags & kFieldLiteralFlag) != 0) {
                continue;
            }
            const char* fname = bindings_.field_get_name(field);
            if (fname == nullptr) {
                continue;
            }
            for (std::size_t i = 0u; i < exclude_fields.size(); ++i) {
                if (exclude_fields[i] == fname) {
                    matched[i] = true;
                }
            }
        }
        for (const bool ok : matched) {
            if (!ok) {
                return StaticIsolationClassStatus::InvalidContract;
            }
        }
    }

    const std::size_t orig_classes_size = static_isolation_classes_.size();
    const std::size_t orig_refs_size = static_ref_descs_.size();
    const std::size_t orig_vals_size = static_val_descs_.size();
    const std::size_t orig_pp_idx = post_process_volume_ref_index_;
    auto rollback = [&]() {
        static_isolation_classes_.resize(orig_classes_size);
        static_ref_descs_.resize(orig_refs_size);
        static_val_descs_.resize(orig_vals_size);
        post_process_volume_ref_index_ = orig_pp_idx;
    };

    if (std::find(static_isolation_classes_.begin(), static_isolation_classes_.end(), klass) ==
        static_isolation_classes_.end()) {
        static_isolation_classes_.push_back(klass);
    }

    std::size_t supported_count = 0u;
    void* iter = nullptr;
    while (void* field = bindings_.class_get_fields(klass, &iter)) {
        const int flags = bindings_.field_get_flags(field);
        if ((flags & kFieldStaticFlag) == 0 || (flags & kFieldLiteralFlag) != 0) {
            continue;
        }
        if (!exclude_fields.empty()) {
            const char* fname = bindings_.field_get_name(field);
            if (fname != nullptr &&
                std::find(exclude_fields.begin(), exclude_fields.end(), fname) != exclude_fields.end()) {
                continue;
            }
        }
        if (IsDedicatedStaticField(field)) {
            ++supported_count;
            continue;
        }
        const bool is_readonly = (flags & kFieldInitOnlyFlag) != 0;
        const void* field_type = bindings_.field_get_type(field);
        void* type_class = field_type != nullptr ? bindings_.class_from_type(field_type) : nullptr;
        if (type_class == nullptr) {
            rollback();
            return StaticIsolationClassStatus::UnsupportedMutableState;
        }

        if (bindings_.class_is_valuetype(type_class)) {
            if (is_readonly) {
                std::array<void*, 16> visited{};
                if (!IsImmutableStaticType(type_class, visited, 0u, 0)) {
                    rollback();
                    return StaticIsolationClassStatus::UnsupportedMutableState;
                }
                continue;
            }
            std::uint32_t align = 0u;
            const std::int32_t size = bindings_.class_value_size(type_class, &align);
            if (size != 1 && size != 2 && size != 4 && size != 8) {
                rollback();
                return StaticIsolationClassStatus::UnsupportedMutableState;
            }
            bool dup = false;
            for (const auto& existing : static_val_descs_) {
                if (existing.field == field) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                StaticValDescriptor val_desc{};
                val_desc.field = field;
                val_desc.byte_size = static_cast<std::uint8_t>(size);
                static_val_descs_.push_back(val_desc);
            }
            ++supported_count;
        } else {
            if (!is_readonly) {
                RegisterStaticIsolationRefField(
                    klass, field, type_class, false, field == action_bar_lines_field, false);
                ++supported_count;
                continue;
            }
            if (include_readonly_collections && IsConstructibleCollectionClass(type_class)) {
                RegisterStaticIsolationRefField(
                    klass, field, type_class, true, field == action_bar_lines_field, false);
                ++supported_count;
                continue;
            }
            if (include_readonly_collections && IsSupportedReadonlyRefArrayClass(type_class)) {
                RegisterStaticIsolationRefField(
                    klass, field, type_class, true, false, true);
                ++supported_count;
                continue;
            }
            std::array<void*, 16> visited{};
            if (IsImmutableStaticType(type_class, visited, 0u, 0)) {
                continue;
            }
            rollback();
            return StaticIsolationClassStatus::UnsupportedMutableState;
        }
    }

    if (supported_count == 0u) {
        static_isolation_classes_.resize(orig_classes_size);
        return StaticIsolationClassStatus::NoMutableState;
    }
    return StaticIsolationClassStatus::FullySupported;
}

void* SecondaryCompositorBootstrap::ResolveDirectStaticFieldAddress(void* field) const noexcept {
    if (field == nullptr || bindings_.field_get_parent == nullptr ||
        bindings_.field_get_offset == nullptr || bindings_.class_get_static_field_data == nullptr) {
        return nullptr;
    }
    void* parent = bindings_.field_get_parent(field);
    if (parent == nullptr) {
        return nullptr;
    }
    const std::size_t offset = bindings_.field_get_offset(field);
    // IL2CPP uses -1 (THREAD_STATIC_FIELD_OFFSET) for thread-static fields; never dereference directly.
    if (offset == static_cast<std::size_t>(-1) || static_cast<std::int32_t>(offset) < 0) {
        return nullptr;
    }
    void* static_data = bindings_.class_get_static_field_data(parent);
    if (static_data == nullptr) {
        return nullptr;
    }
    return static_cast<std::uint8_t*>(static_data) + offset;
}

void SecondaryCompositorBootstrap::EnsurePrimaryStaticIsolationCaptured() noexcept {
    if (primary_static_isolation_captured_) {
        return;
    }
    direct_static_refs_bound_ = 0u;
    direct_static_vals_bound_ = 0u;
    direct_static_ref_write_safe_ =
        bindings_.gc_has_strict_wbarriers != nullptr && !bindings_.gc_has_strict_wbarriers();
    if (static_ref_descs_.empty() && static_val_descs_.empty()) {
        primary_static_isolation_captured_ = true;
        return;
    }
    if (bindings_.runtime_class_init != nullptr) {
        for (void* klass : static_isolation_classes_) {
            if (klass != nullptr) {
                bindings_.runtime_class_init(klass);
            }
        }
    }
    primary_static_ref_slots_.assign(static_ref_descs_.size(), {});
    for (std::size_t i = 0u; i < static_ref_descs_.size(); ++i) {
        void* val = nullptr;
        bindings_.field_static_get_value(static_ref_descs_[i].field, &val);
        static_ref_descs_[i].direct_ref_addr = nullptr;
        if (void* addr = ResolveDirectStaticFieldAddress(static_ref_descs_[i].field)) {
            if ((reinterpret_cast<std::uintptr_t>(addr) % alignof(void*)) == 0u) {
                auto** slot_ptr = reinterpret_cast<void**>(addr);
                if (*slot_ptr == val) {
                    static_ref_descs_[i].direct_ref_addr = slot_ptr;
                    ++direct_static_refs_bound_;
                }
            }
        }
        if (static_ref_descs_[i].is_readonly_ref_array && val != nullptr) {
            static_ref_descs_[i].array_empty_at_capture = IsRefArrayAllNull(val);
        }
        UpdatePinnedStaticRef(primary_static_ref_slots_[i], val);
    }
    primary_static_val_slots_.assign(static_val_descs_.size(), {});
    for (std::size_t i = 0u; i < static_val_descs_.size(); ++i) {
        static_val_descs_[i].default_bytes = {};
        bindings_.field_static_get_value(static_val_descs_[i].field, static_val_descs_[i].default_bytes.data());
        static_val_descs_[i].direct_val_addr = nullptr;
        if (static_val_descs_[i].byte_size > 0u && static_val_descs_[i].byte_size <= 8u) {
            if (void* addr = ResolveDirectStaticFieldAddress(static_val_descs_[i].field)) {
                if (std::memcmp(addr, static_val_descs_[i].default_bytes.data(), static_val_descs_[i].byte_size) == 0) {
                    static_val_descs_[i].direct_val_addr = static_cast<std::uint8_t*>(addr);
                    ++direct_static_vals_bound_;
                }
            }
        }
        primary_static_val_slots_[i] = static_val_descs_[i].default_bytes;
    }
    primary_static_isolation_captured_ = true;
}

bool SecondaryCompositorBootstrap::EnsureSlotStaticIsolationPrepared(std::size_t slot_index) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return false;
    }
    auto& slot = slots_[slot_index];
    if (slot.static_isolation_prepared) {
        return true;
    }
    EnsurePrimaryStaticIsolationCaptured();

    slot.static_ref_slots.assign(static_ref_descs_.size(), {});

    for (std::size_t i = 0u; i < static_ref_descs_.size(); ++i) {
        const auto& desc = static_ref_descs_[i];
        void* host_val = nullptr;
        if (active_context_slot_ == 0u) {
            bindings_.field_static_get_value(desc.field, &host_val);
        } else if (i < primary_static_ref_slots_.size()) {
            host_val = primary_static_ref_slots_[i].raw_ptr;
        }
        const bool should_alloc = desc.alloc_for_secondary ||
            (host_val != nullptr && IsConstructibleCollectionClass(desc.type_class));
        if (!should_alloc) {
            continue;
        }
        void* obj = nullptr;
        if (desc.is_readonly_ref_array) {
            if (host_val == nullptr) {
                continue;
            }
            obj = AllocSecondaryRefArray(desc, host_val);
            if (obj == nullptr) {
                return false;
            }
        } else {
            obj = ConstructZeroArgObject(desc.type_class);
            if (obj == nullptr) {
                return false;
            }
            if (desc.seed_action_bar_lines && !SeedActionBarLines(desc.type_class, obj)) {
                return false;
            }
        }
        const std::uintptr_t h = bindings_.gchandle_new(obj, false);
        if (!h) {
            return false;
        }
        slot.static_ref_slots[i] = {h, obj};
    }

    slot.static_val_slots.resize(static_val_descs_.size());
    for (std::size_t i = 0u; i < static_val_descs_.size(); ++i) {
        slot.static_val_slots[i] = static_val_descs_[i].default_bytes;
    }
    slot.static_isolation_prepared = true;
    return true;
}

void SecondaryCompositorBootstrap::SwitchSlotStaticIsolation(
    std::size_t from_slot, std::size_t to_slot) noexcept {
    if (static_ref_descs_.empty() && static_val_descs_.empty()) {
        return;
    }
    auto& out_refs = from_slot == 0u ? primary_static_ref_slots_ : slots_[from_slot].static_ref_slots;
    auto& in_refs = to_slot == 0u ? primary_static_ref_slots_ : slots_[to_slot].static_ref_slots;
    auto& out_vals = from_slot == 0u ? primary_static_val_slots_ : slots_[from_slot].static_val_slots;
    auto& in_vals = to_slot == 0u ? primary_static_val_slots_ : slots_[to_slot].static_val_slots;

    const std::size_t ref_count = static_ref_descs_.size();
    const bool direct_ref_write = direct_static_ref_write_safe_;
    for (std::size_t i = 0u; i < ref_count; ++i) {
        const auto& desc = static_ref_descs_[i];
        void* cur = nullptr;
        if (desc.direct_ref_addr != nullptr) {
            cur = *desc.direct_ref_addr;
        } else {
            bindings_.field_static_get_value(desc.field, &cur);
        }
        if (out_refs[i].raw_ptr != cur) {
            UpdatePinnedStaticRef(out_refs[i], cur);
        }
        void* target = in_refs[i].raw_ptr;
        if (target != cur) {
            if (desc.direct_ref_addr != nullptr && direct_ref_write) {
                *desc.direct_ref_addr = target;
            } else {
                bindings_.field_static_set_value(desc.field, target);
            }
        }
    }

    const std::size_t val_count = static_val_descs_.size();
    for (std::size_t i = 0u; i < val_count; ++i) {
        const auto& desc = static_val_descs_[i];
        if (desc.direct_val_addr != nullptr) {
            std::uint64_t cur_v = 0u;
            std::uint64_t in_v = 0u;
            std::memcpy(&cur_v, desc.direct_val_addr, desc.byte_size);
            std::memcpy(out_vals[i].data(), &cur_v, desc.byte_size);
            std::memcpy(&in_v, in_vals[i].data(), desc.byte_size);
            if (cur_v != in_v) {
                std::memcpy(desc.direct_val_addr, &in_v, desc.byte_size);
            }
        } else {
            std::array<std::uint8_t, 8> cur{};
            bindings_.field_static_get_value(desc.field, cur.data());
            out_vals[i] = cur;
            if (std::memcmp(cur.data(), in_vals[i].data(), desc.byte_size) != 0) {
                auto scratch = in_vals[i];
                bindings_.field_static_set_value(desc.field, scratch.data());
            }
        }
    }
}

void SecondaryCompositorBootstrap::ReleaseSlotStaticIsolation(std::size_t slot_index) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return;
    }
    auto& slot = slots_[slot_index];
    for (auto& ref : slot.static_ref_slots) {
        FreeHandle(ref.gchandle);
        ref.raw_ptr = nullptr;
    }
    slot.static_ref_slots.clear();
    slot.static_val_slots.clear();
    slot.static_isolation_prepared = false;
}

void SecondaryCompositorBootstrap::ReleasePrimaryStaticIsolation() noexcept {
    for (auto& ref : primary_static_ref_slots_) {
        FreeHandle(ref.gchandle);
        ref.raw_ptr = nullptr;
    }
    primary_static_ref_slots_.clear();
    primary_static_val_slots_.clear();
    for (auto& desc : static_ref_descs_) {
        desc.direct_ref_addr = nullptr;
    }
    for (auto& desc : static_val_descs_) {
        desc.direct_val_addr = nullptr;
    }
    direct_static_refs_bound_ = 0u;
    direct_static_vals_bound_ = 0u;
    direct_static_ref_write_safe_ = false;
    primary_static_isolation_captured_ = false;
}

}  // namespace single_window::adapters::sessions::dofus
