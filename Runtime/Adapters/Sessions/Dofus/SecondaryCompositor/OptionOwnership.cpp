#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <algorithm>

namespace single_window::adapters::sessions::dofus {
namespace {

void* ReadOption(const SecondaryCompositorBindings& api, void* service,
                 const SecondaryCompositorBindings::OptionField& field) noexcept {
    void* container = nullptr;
    void* option = nullptr;
    if (service) api.field_get_value(service, field.container, &container);
    if (container) api.field_get_value(container, field.option, &option);
    return option;
}

struct ScopedBoolGuard {
    bool& flag;
    explicit ScopedBoolGuard(bool& f) noexcept : flag(f) { flag = true; }
    ~ScopedBoolGuard() noexcept { flag = false; }
    ScopedBoolGuard(const ScopedBoolGuard&) = delete;
    ScopedBoolGuard& operator=(const ScopedBoolGuard&) = delete;
};

}  // namespace

void SecondaryCompositorBootstrap::TrackOptions(void* service) {
    if (!bindings_.new_weak_handle || !service) return;
    const auto index = ServiceSlot(service, bindings_.options_bus_field);
    if (!index || index >= kMaxSlots || !slots_[index].spawned) return;
    auto& slot = slots_[index];
    if (ResolveHandle(slot.weak_options_service) != service) {
        FreeHandle(slot.weak_options_service);
        slot.weak_options_service = bindings_.new_weak_handle(service, false);
    }
    if (!slot.weak_options_service) return;

    for (std::size_t c = 0u; c < bindings_.option_container_fields.size(); ++c) {
        void* container = nullptr;
        if (bindings_.option_container_fields[c] != nullptr) {
            bindings_.field_get_value(service, bindings_.option_container_fields[c], &container);
        }
        if (ResolveHandle(slot.weak_option_containers[c]) != container) {
            FreeHandle(slot.weak_option_containers[c]);
            if (container != nullptr) {
                slot.weak_option_containers[c] = bindings_.new_weak_handle(container, false);
            }
        }
    }

    if (bindings_.option_fields.empty()) return;
    slot.options.clear();
    slot.options.reserve(bindings_.option_fields.size());
    for (const auto& field : bindings_.option_fields) {
        if (void* option = ReadOption(bindings_, service, field)) {
            slot.options.push_back({reinterpret_cast<std::uintptr_t>(option), field});
        }
    }
    std::sort(slot.options.begin(), slot.options.end(),
              [](const auto& a, const auto& b) { return a.address < b.address; });
}

std::size_t SecondaryCompositorBootstrap::FindSlotByOptionContainer(void* container) const noexcept {
    if (!container || !resolved_ || !IsCurrentThreadMain()) return 0u;
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        const auto& slot = slots_[i];
        if (!slot.spawned) continue;
        for (std::uintptr_t weak_container : slot.weak_option_containers) {
            if (weak_container != 0u && ResolveHandle(weak_container) == container) {
                return i;
            }
        }
    }
    return 0u;
}

std::size_t SecondaryCompositorBootstrap::FindSlotByOption(
    void* option, const OptionEntry** out_entry) const noexcept {
    if (out_entry != nullptr) {
        *out_entry = nullptr;
    }
    if (!option || !resolved_ || !IsCurrentThreadMain()) return 0u;
    const auto address = reinterpret_cast<std::uintptr_t>(option);
    const OptionEntry* match = nullptr;
    std::size_t owner = 0u;
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        const auto& slot = slots_[i];
        if (!slot.spawned || slot.options.empty()) continue;
        auto it = std::lower_bound(slot.options.begin(), slot.options.end(), address,
            [](const OptionEntry& entry, std::uintptr_t key) { return entry.address < key; });
        if (it == slot.options.end() || it->address != address) continue;
        void* service = ResolveHandle(slot.weak_options_service);
        if (ReadOption(bindings_, service, it->field) != option) continue;
        if (match != nullptr) return 0u;  // Ambiguous live membership.
        match = &*it;
        owner = i;
    }
    if (match != nullptr && out_entry != nullptr) {
        *out_entry = match;
    }
    return owner;
}

bool SecondaryCompositorBootstrap::HandleOptionLoaded(
    void* option, OptionCheck original, const void* info) const {
    const auto client = [&] { return original && original(option, info); };
    if (!option || !resolved_ || !IsCurrentThreadMain()) return client();

    // UI Toolkit and input callbacks can run outside any session. An address only
    // narrows the search; verify live membership after container replacement or GC.
    const OptionEntry* match = nullptr;
    const std::size_t owner = FindSlotByOption(option, &match);
    // The active session's live flags can change before its snapshot is saved.
    if (!match || owner == 0u || owner == active_context_slot_) return client();
    std::int32_t scope = -1;
    bindings_.field_get_value(option, match->field.scope, &scope);
    const auto& flags = slots_[owner].option_loaded_flags;
    if (scope < 0 || static_cast<std::size_t>(scope) >= flags.size()) return client();
    return flags[static_cast<std::size_t>(scope)] != 0;
}

unsigned SecondaryCompositorBootstrap::PropagateSharedOption(
    std::size_t source_slot,
    void* source_container,
    const SecondaryCompositorBindings::SharedOptionBinding& opt) {
    if (!source_container || !opt.container_field || !opt.value_field || !opt.set_method ||
        !bindings_.field_get_value || !bindings_.runtime_invoke) {
        return 0u;
    }

    void* opt_src = nullptr;
    bindings_.field_get_value(source_container, opt.container_field, &opt_src);
    if (!opt_src) return 0u;

    std::uint8_t bool_src = 0u;
    std::int32_t int_src = 0;
    std::uint8_t slider_mute_src = 0u;
    std::int32_t slider_val_src = 0;

    switch (opt.kind) {
        case core::sessions::SharedOptionKind::Boolean:
            bindings_.field_get_value(opt_src, opt.value_field, &bool_src);
            bool_src = bool_src ? 1u : 0u;
            break;
        case core::sessions::SharedOptionKind::Integer:
            bindings_.field_get_value(opt_src, opt.value_field, &int_src);
            break;
        case core::sessions::SharedOptionKind::Slider: {
            if (!bindings_.slider_value_class || !bindings_.slider_mute_field ||
                !bindings_.slider_value_field || !bindings_.object_new ||
                !bindings_.field_set_value) {
                return 0u;
            }
            void* sv_src = nullptr;
            bindings_.field_get_value(opt_src, opt.value_field, &sv_src);
            if (!sv_src) return 0u;
            bindings_.field_get_value(sv_src, bindings_.slider_mute_field, &slider_mute_src);
            bindings_.field_get_value(sv_src, bindings_.slider_value_field, &slider_val_src);
            slider_mute_src = slider_mute_src ? 1u : 0u;
            break;
        }
    }

    unsigned applied = 0u;
    unsigned failed = 0u;
    for (std::size_t dst = 1u; dst < kMaxSlots; ++dst) {
        if (dst == source_slot || !slots_[dst].spawned) continue;
        void* dst_container = ResolveHandle(slots_[dst].weak_option_containers[0]);
        if (!dst_container || dst_container == source_container) continue;

        void* opt_dst = nullptr;
        bindings_.field_get_value(dst_container, opt.container_field, &opt_dst);
        if (!opt_dst || opt_dst == opt_src) continue;

        bool different = false;
        switch (opt.kind) {
            case core::sessions::SharedOptionKind::Boolean: {
                std::uint8_t bool_dst = 0u;
                bindings_.field_get_value(opt_dst, opt.value_field, &bool_dst);
                different = bool_src != (bool_dst ? 1u : 0u);
                break;
            }
            case core::sessions::SharedOptionKind::Integer: {
                std::int32_t int_dst = 0;
                bindings_.field_get_value(opt_dst, opt.value_field, &int_dst);
                different = int_src != int_dst;
                break;
            }
            case core::sessions::SharedOptionKind::Slider: {
                void* sv_dst = nullptr;
                bindings_.field_get_value(opt_dst, opt.value_field, &sv_dst);
                if (!sv_dst) {
                    different = true;
                } else {
                    std::uint8_t mute_dst = 0u;
                    std::int32_t val_dst = 0;
                    bindings_.field_get_value(sv_dst, bindings_.slider_mute_field, &mute_dst);
                    bindings_.field_get_value(sv_dst, bindings_.slider_value_field, &val_dst);
                    different = (slider_mute_src != (mute_dst ? 1u : 0u)) ||
                                (slider_val_src != val_dst);
                }
                break;
            }
        }
        if (!different) {
            ++options_stats_.global_option_sync_unchanged;
            continue;
        }

        // Enter dst's context so OptionData<T>.OnChanged subscribers update that account's live
        // UI/renderer/services; option_sync_in_progress_ prevents recursive re-propagation.
        const std::uintptr_t prev_token = EnterSlotContext(dst);
        ScopedContextGuard guard(this, prev_token);
        void* exc = nullptr;
        bool write_attempted = true;
        if (opt.kind == core::sessions::SharedOptionKind::Boolean) {
            void* args[1]{&bool_src};
            bindings_.runtime_invoke(opt.set_method, opt_dst, args, &exc);
        } else if (opt.kind == core::sessions::SharedOptionKind::Integer) {
            void* args[1]{&int_src};
            bindings_.runtime_invoke(opt.set_method, opt_dst, args, &exc);
        } else if (opt.kind == core::sessions::SharedOptionKind::Slider) {
            void* new_sv = bindings_.object_new(bindings_.slider_value_class);
            if (new_sv != nullptr) {
                bindings_.field_set_value(new_sv, bindings_.slider_mute_field, &slider_mute_src);
                bindings_.field_set_value(new_sv, bindings_.slider_value_field, &slider_val_src);
                void* args[1]{new_sv};
                bindings_.runtime_invoke(opt.set_method, opt_dst, args, &exc);
            } else {
                write_attempted = false;
            }
        }
        if (write_attempted && exc == nullptr) {
            ++applied;
        } else {
            if (exc != nullptr && bindings_.debug_log_exception != nullptr) {
                bindings_.debug_log_exception(exc, nullptr);
            }
            ++failed;
            ++options_stats_.global_option_sync_failures;
        }
    }
    if (failed > 0u) {
        ++options_stats_.global_option_sync_divergences;
    }
    return applied;
}

void SecondaryCompositorBootstrap::SyncAllSharedOptionsFromSlot(
    std::size_t source_slot, void* options_service) {
    if (!resolved_ || !IsCurrentThreadMain() || option_sync_in_progress_ ||
        source_slot == 0u || source_slot >= kMaxSlots || !slots_[source_slot].spawned ||
        !options_service || bindings_.shared_options.empty() ||
        bindings_.option_container_fields[0] == nullptr) {
        return;
    }
    void* source_container = nullptr;
    bindings_.field_get_value(options_service, bindings_.option_container_fields[0], &source_container);
    if (!source_container) return;

    ScopedBoolGuard sync_guard(option_sync_in_progress_);
    for (const auto& opt : bindings_.shared_options) {
        options_stats_.global_option_syncs += PropagateSharedOption(source_slot, source_container, opt);
    }
}

void SecondaryCompositorBootstrap::SyncAuthoritativeFpsFromSlot(std::size_t slot_index) {
    if (!resolved_ || !IsCurrentThreadMain() ||
        slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned ||
        !bindings_.field_get_value || bindings_.shared_options.empty()) {
        return;
    }
    const SecondaryCompositorBindings::SharedOptionBinding* fps_opt = nullptr;
    for (const auto& opt : bindings_.shared_options) {
        if (opt.is_fps_option && opt.kind == core::sessions::SharedOptionKind::Integer) {
            fps_opt = &opt;
            break;
        }
    }
    if (!fps_opt || !fps_opt->container_field || !fps_opt->value_field) {
        return;
    }
    void* container = ResolveHandle(slots_[slot_index].weak_option_containers[0]);
    if (!container) {
        return;
    }
    void* opt_obj = nullptr;
    bindings_.field_get_value(container, fps_opt->container_field, &opt_obj);
    if (!opt_obj) {
        return;
    }
    if (fps_opt->scope_field != nullptr) {
        std::int32_t scope = -1;
        bindings_.field_get_value(opt_obj, fps_opt->scope_field, &scope);
        if (scope >= 0 && static_cast<std::size_t>(scope) < slots_[slot_index].option_loaded_flags.size()) {
            std::uint8_t loaded = 0u;
            if (slot_index == active_context_slot_ &&
                bindings_.options_loaded_static_fields[static_cast<std::size_t>(scope)] != nullptr &&
                bindings_.field_static_get_value != nullptr) {
                bindings_.field_static_get_value(
                    bindings_.options_loaded_static_fields[static_cast<std::size_t>(scope)], &loaded);
            } else {
                loaded = slots_[slot_index].option_loaded_flags[static_cast<std::size_t>(scope)];
            }
            if (loaded == 0u) {
                return;
            }
        }
    }
    std::int32_t fps = 0;
    bindings_.field_get_value(opt_obj, fps_opt->value_field, &fps);
    if (fps == -1 || fps >= 15) {
        render_arbiter_.SetAuthoritativeTargetFrameRate(fps);
    }
}

void SecondaryCompositorBootstrap::HandleOptionWrite(
    void* option, std::uintptr_t value_arg,
    OptionWriteCallback fallback, const void* method_info) {
    if (fallback != nullptr) {
        fallback(option, value_arg, method_info);
    }
    if (!resolved_ || !IsCurrentThreadMain() || option == nullptr ||
        option_sync_in_progress_ || bindings_.shared_options.empty()) {
        return;
    }

    const OptionEntry* entry = nullptr;
    const std::size_t source_slot = FindSlotByOption(option, &entry);
    if (source_slot == 0u || entry == nullptr) {
        return;
    }

    std::int32_t raw_scope = -1;
    bindings_.field_get_value(option, entry->field.scope, &raw_scope);
    const auto scope = static_cast<core::sessions::OptionScope>(raw_scope);

    const SecondaryCompositorBindings::SharedOptionBinding* matched = nullptr;
    if (entry->field.container == bindings_.option_container_fields[0]) {
        for (const auto& shared : bindings_.shared_options) {
            if (shared.container_field == entry->field.option) {
                matched = &shared;
                break;
            }
        }
    }
    const auto source_role = source_slot > 0u
        ? core::sessions::SessionPersistenceRole::PlayerSession
        : core::sessions::SessionPersistenceRole::AccountlessShell;
    if (!core::sessions::ShouldPropagateOptionChange(
            source_role, scope, option_sync_in_progress_, matched != nullptr)) {
        return;
    }

    void* source_container = ResolveHandle(slots_[source_slot].weak_option_containers[0]);
    if (source_container == nullptr) {
        return;
    }
    if (matched->is_fps_option && matched->value_field != nullptr && bindings_.field_get_value != nullptr) {
        std::int32_t new_fps = 0;
        bindings_.field_get_value(option, matched->value_field, &new_fps);
        if (new_fps == -1 || new_fps >= 15) {
            render_arbiter_.SetAuthoritativeTargetFrameRate(new_fps);
            ReconcileTargetFrameRate();
        }
    }
    ScopedBoolGuard sync_guard(option_sync_in_progress_);
    options_stats_.global_option_syncs +=
        PropagateSharedOption(source_slot, source_container, *matched);
}

bool SecondaryCompositorBootstrap::SaveSlotOptions(std::size_t slot_index) {
    if (!resolved_ || !IsCurrentThreadMain() ||
        slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned ||
        !bindings_.options_save_all_method || !bindings_.runtime_invoke) {
        return false;
    }
    void* service = ResolveHandle(slots_[slot_index].weak_options_service);
    if (!service) {
        return false;
    }
    const std::uintptr_t prev_token = EnterSlotContext(slot_index);
    ScopedContextGuard guard(this, prev_token);
    std::uint8_t create_backup = 0u;
    void* args[1]{&create_backup};
    void* exc = nullptr;
    bindings_.runtime_invoke(bindings_.options_save_all_method, service, args, &exc);
    if (exc == nullptr) {
        ++options_stats_.shutdown_saves;
        return true;
    }
    return false;
}

void* SecondaryCompositorBootstrap::HandleOptionsLoadAll(
    void* options_service, std::int32_t binding,
    void* (*fallback)(void*, std::int32_t, const void*), const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && options_service != nullptr &&
        bindings_.options_bus_field != nullptr) {
        void* bus = nullptr;
        bindings_.field_get_value(options_service, bindings_.options_bus_field, &bus);
        if (bus != nullptr) {
            prev_token = EnterBusContext(bus);
        }
    }
    ScopedContextGuard guard(this, prev_token);
    TrackOptions(options_service);
    void* result = fallback ? fallback(options_service, binding, method_info) : nullptr;
    TrackOptions(options_service);
    if (resolved_ && IsCurrentThreadMain() && active_context_slot_ > 0u &&
        (!render_arbiter_.IsTargetFrameRateAuthoritative() || active_context_slot_ == visible_slot_)) {
        SyncAuthoritativeFpsFromSlot(active_context_slot_);
        ReconcileTargetFrameRate();
    }
    return result;
}

void SecondaryCompositorBootstrap::HandleOptionsSaveAll(
    void* options_service, bool create_backup,
    void (*fallback)(void*, bool, const void*), const void* method_info) {
    std::size_t slot = kMaxSlots;
    bool effective_backup = create_backup;
    if (resolved_ && IsCurrentThreadMain() && options_service != nullptr &&
        bindings_.options_bus_field != nullptr) {
        slot = ServiceSlot(options_service, bindings_.options_bus_field);
        const auto role = PersistenceRoleForSlot(slot);
        if (!core::sessions::ShouldAllowOptionSave(role)) {
            ++options_stats_.neutral_saves_skipped;
            return;
        }
        bool other_player_sessions_active = (!neutral_host_mode_ && slot != 0u);
        if (!other_player_sessions_active) {
            for (std::size_t i = 1u; i < kMaxSlots; ++i) {
                if (i != slot && slots_[i].spawned) {
                    other_player_sessions_active = true;
                    break;
                }
            }
        }
        effective_backup = core::sessions::ShouldCreateOptionsBackup(
            role, create_backup, other_player_sessions_active);
        if (create_backup && !effective_backup) {
            ++options_stats_.backups_deferred_while_active;
        }
    }
    std::uintptr_t prev_token = CurrentContextToken();
    if (slot < kMaxSlots) {
        prev_token = EnterSlotContext(slot);
    }
    TrackOptions(options_service);
    {
        ScopedContextGuard guard(this, prev_token);
        if (fallback != nullptr) {
            fallback(options_service, effective_backup, method_info);
        }
    }
    if (resolved_ && IsCurrentThreadMain() && slot > 0u && slot < kMaxSlots) {
        SyncAllSharedOptionsFromSlot(slot, options_service);
    }
}

void SecondaryCompositorBootstrap::HandleOptionsGameStopped(
    void* options_service, void* evt,
    ActionsCallback fallback, const void* method_info) {
    std::size_t slot = kMaxSlots;
    if (resolved_ && IsCurrentThreadMain() && options_service != nullptr &&
        bindings_.options_bus_field != nullptr) {
        slot = ServiceSlot(options_service, bindings_.options_bus_field);
        if (!core::sessions::ShouldAllowOptionSave(PersistenceRoleForSlot(slot))) {
            ++options_stats_.neutral_saves_skipped;
            return;
        }
    }
    std::uintptr_t prev_token = CurrentContextToken();
    if (slot < kMaxSlots) {
        prev_token = EnterSlotContext(slot);
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(options_service, evt, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleOptionsContainerSave(
    void* container, ServiceCallback fallback, const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && container != nullptr) {
        std::size_t slot = FindSlotByOptionContainer(container);
        if (slot == 0u && active_context_slot_ > 0u) {
            slot = active_context_slot_;
        }
        if (!core::sessions::ShouldAllowOptionSave(PersistenceRoleForSlot(slot))) {
            ++options_stats_.neutral_saves_skipped;
            return;
        }
        if (slot > 0u) {
            prev_token = EnterSlotContext(slot);
            ++options_stats_.container_saves_isolated;
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(container, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleOptionsTabInit(
    void* tab, bool force, bool player_connected, std::int32_t category,
    OptionsTabInitCallback fallback, const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && tab != nullptr) {
        std::size_t slot = active_context_slot_;
        if (bindings_.option_tab_is_visual_element && bindings_.visual_element_get_panel != nullptr) {
            if (void* panel = bindings_.visual_element_get_panel(tab, nullptr); panel != nullptr) {
                if (const std::size_t panel_slot = FindSlotByPanel(panel); panel_slot > 0u) {
                    slot = panel_slot;
                }
            }
        }
        if (slot > 0u && slot < kMaxSlots && slots_[slot].spawned) {
            if (core::sessions::ShouldPromotePlayerConnectedForOptionsTab(
                    slots_[slot].option_loaded_flags[2] != 0u, player_connected)) {
                player_connected = true;
                ++options_stats_.options_tab_restored;
            }
            prev_token = EnterSlotContext(slot);
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(tab, force, player_connected, category, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleOptionsSubscribeAfterLoad(
    void* options_service, void* action, std::int32_t binding,
    void (*fallback)(void*, void*, std::int32_t, const void*), const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && options_service != nullptr &&
        bindings_.options_bus_field != nullptr) {
        void* bus = nullptr;
        bindings_.field_get_value(options_service, bindings_.options_bus_field, &bus);
        if (bus != nullptr) {
            prev_token = EnterBusContext(bus);
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(options_service, action, binding, method_info);
    }
}


}  // namespace single_window::adapters::sessions::dofus
