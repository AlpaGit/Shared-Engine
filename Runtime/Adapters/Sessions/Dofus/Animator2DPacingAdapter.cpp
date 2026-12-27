#include "Runtime/Adapters/Sessions/Dofus/Animator2DPacingAdapter.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace single_window::adapters::sessions::dofus {

namespace {

constexpr int kFieldAttrStatic = 0x10;
constexpr int kFieldAttrLiteral = 0x40;

template <typename Fn>
void ResolveExport(void* module_handle, const char* name, Fn& out) noexcept {
    out = nullptr;
#ifdef _WIN32
    if (!module_handle || !name) return;
    if (FARPROC p = GetProcAddress(static_cast<HMODULE>(module_handle), name)) {
        std::memcpy(&out, &p, sizeof(out));
    }
#else
    (void)module_handle;
    (void)name;
#endif
}

template <typename Fn>
bool LoadMethodPtr(const void* mi, Fn& out) noexcept {
    out = nullptr;
    if (!mi) return false;
    void* raw = nullptr;
    std::memcpy(&raw, mi, sizeof(raw));
    if (!raw) return false;
    std::memcpy(&out, &raw, sizeof(out));
    return true;
}

template <typename T>
T ReadRaw(const void* obj, std::size_t off) noexcept {
    T v{};
    std::memcpy(&v, static_cast<const std::uint8_t*>(obj) + off, sizeof(T));
    return v;
}

template <typename T>
void WriteRaw(void* obj, std::size_t off, T v) noexcept {
    std::memcpy(static_cast<std::uint8_t*>(obj) + off, &v, sizeof(T));
}

bool IsBackingFieldName(const char* name) noexcept {
    return name != nullptr && std::strstr(name, "k__BackingField") != nullptr;
}

#if defined(_WIN32) && defined(_M_X64)
bool IsPacingDisabledByEnv() noexcept {
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA("SINGLE_WINDOW_ANIMATOR2D_PACING", buf, sizeof(buf));
    return n == 1u && buf[0] == '0';
}

std::optional<unsigned> ReadWorkerOverrideFromEnv() noexcept {
    char buf[32]{};
    const DWORD n = GetEnvironmentVariableA("SINGLE_WINDOW_ANIMATOR2D_WORKERS", buf, sizeof(buf));
    if (n == 0u || n >= sizeof(buf)) return std::nullopt;
    char* end = nullptr;
    const unsigned long val = std::strtoul(buf, &end, 10);
    if (!end || end == buf || *end != '\0') return std::nullopt;
    return static_cast<unsigned>(val);
}

unsigned LogicalCoreCount() noexcept {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors > 0u ? static_cast<unsigned>(info.dwNumberOfProcessors) : 1u;
}

void SafeExecuteBuffer(
    void (*compute_fn)(void*, std::int32_t, void*, const void*),
    void* target,
    std::int32_t id,
    void* animation) noexcept {
    if (!compute_fn || !target) return;
    __try {
        compute_fn(target, id, animation, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
#endif

}  // namespace

Animator2DPacingAdapter::~Animator2DPacingAdapter() {
    Shutdown();
}

bool Animator2DPacingAdapter::BindPacingFields(
    const void* anim_image, void* manager_class,
    void* animator_class, void* irenderer_class,
    void* anim_data_class, void* int32_class) noexcept {
#if defined(_WIN32) && defined(_M_X64)
    auto fail = [&](int stage) noexcept -> bool {
        stats_.pacing_fail_stage = stage;
        return false;
    };
    if (IsPacingDisabledByEnv() || !anim_image || !irenderer_class || !anim_data_class) {
        return fail(1);
    }
    void* domain = domain_get_ ? domain_get_() : nullptr;
    std::size_t asm_count = 0u;
    const void** asms = domain ? domain_get_assemblies_(domain, &asm_count) : nullptr;
    if (!asms || asm_count == 0u) return fail(2);

    auto find_class = [&](const char* ns, const char* name) -> void* {
        for (std::size_t i = 0u; i < asm_count; ++i) {
            const void* img = assembly_get_image_(asms[i]);
            if (img) {
                if (void* cls = class_from_name_(img, ns, name)) return cls;
            }
        }
        return nullptr;
    };

    void* object_cls = find_class("UnityEngine", "Object");
    void* time_cls = find_class("UnityEngine", "Time");
    void* comp_cls = find_class("UnityEngine", "Component");
    void* go_cls = find_class("UnityEngine", "GameObject");
    void* bool_cls = find_class("System", "Boolean");
    void* single_cls = find_class("System", "Single");
    void* uint16_cls = find_class("System", "UInt16");
    if (!object_cls || !time_cls || !comp_cls || !go_cls || !bool_cls || !single_cls || !uint16_cls) {
        return fail(3);
    }
    if (!LoadMethodPtr(class_get_method_from_name_(object_cls, "op_Implicit", 1), object_is_alive_) ||
        !LoadMethodPtr(class_get_method_from_name_(time_cls, "get_time", 0), time_get_time_) ||
        !LoadMethodPtr(class_get_method_from_name_(comp_cls, "get_gameObject", 0), component_get_game_object_) ||
        !LoadMethodPtr(class_get_method_from_name_(go_cls, "get_layer", 0), game_object_get_layer_)) {
        return fail(4);
    }

    // Derive definition class and concrete buffered renderer class structurally from the profile-bound image.
    void* f_anim_def = class_get_field_from_name_(animator_class, "definition");
    void* def_cls = f_anim_def ? class_from_type_(field_get_type_(f_anim_def)) : nullptr;
    void* f_def_fps = def_cls ? class_get_field_from_name_(def_cls, "defaultFrameRate") : nullptr;

    void* renderer_cls = nullptr;
    void* f_buf_state = nullptr;
    void* f_stored_frame = nullptr;
    const std::size_t img_classes = image_get_class_count_(anim_image);
    for (std::size_t c = 0u; c < img_classes; ++c) {
        void* kl = image_get_class_(anim_image, c);
        if (!kl) continue;
        void* bs = class_get_field_from_name_(kl, "m_bufferState");
        void* sf = class_get_field_from_name_(kl, "m_storedFrameIndex");
        if (!bs || !sf) continue;
        // Match only the declaring base class so derived renderers inheriting these fields do not trigger ambiguity.
        void* parent = class_get_parent_ ? class_get_parent_(kl) : nullptr;
        if (parent != nullptr && class_get_field_from_name_(parent, "m_bufferState") != nullptr) {
            continue;
        }
        if (renderer_cls != nullptr) {
            renderer_cls = nullptr;  // Reject ambiguous structural match.
            break;
        }
        renderer_cls = kl;
        f_buf_state = bs;
        f_stored_frame = sf;
    }
    if (!f_def_fps || !f_anim_def || !renderer_cls || !f_buf_state || !f_stored_frame) {
        return fail(!f_anim_def ? 51 : (!f_def_fps ? 52 : 54));
    }

    auto is_list_class = [&](void* cls) -> bool {
        if (!cls) return false;
        const char* nm = class_get_name_(cls);
        return nm != nullptr && std::strncmp(nm, "List`1", 6) == 0;
    };

    // Locate the master active-animator List<Animator2D> on the manager (lower-offset of two static lists).
    void* master_list_field = nullptr;
    void* master_list_cls = nullptr;
    std::size_t master_list_off = 0u;
    unsigned list_count = 0u;
    {
        void* iter = nullptr;
        while (void* f = class_get_fields_(manager_class, &iter)) {
            const int flags = field_get_flags_(f);
            if ((flags & kFieldAttrStatic) == 0 || (flags & kFieldAttrLiteral) != 0) continue;
            void* fcls = class_from_type_(field_get_type_(f));
            if (!is_list_class(fcls)) continue;
            const std::size_t off = field_get_offset_(f);
            ++list_count;
            if (!master_list_field || off < master_list_off) {
                master_list_field = f;
                master_list_cls = fcls;
                master_list_off = off;
            }
        }
    }
    if (list_count != 2u || !master_list_field || !master_list_cls) return fail(8);
    void* f_list_items = class_get_field_from_name_(master_list_cls, "_items");
    void* f_list_size = class_get_field_from_name_(master_list_cls, "_size");
    if (!f_list_items || !f_list_size) return fail(9);

    struct FieldDesc {
        std::size_t offset;
        const char* name;
        void* klass;
    };
    std::vector<FieldDesc> fields;
    {
        void* iter = nullptr;
        while (void* f = class_get_fields_(animator_class, &iter)) {
            if ((field_get_flags_(f) & kFieldAttrStatic) != 0) continue;
            const void* ft = field_get_type_(f);
            void* fc = ft ? class_from_type_(ft) : nullptr;
            const char* fn = field_get_name_(f);
            fields.push_back({field_get_offset_(f), fn ? fn : "", fc});
        }
    }
    std::sort(fields.begin(), fields.end(),
              [](const FieldDesc& a, const FieldDesc& b) { return a.offset < b.offset; });

    std::size_t off_renderer = 0u;
    unsigned n_renderer = 0u;
    for (const auto& f : fields) {
        if (f.klass == irenderer_class) {
            off_renderer = f.offset;
            ++n_renderer;
        }
    }
    if (n_renderer != 1u) return fail(10);

    std::size_t off_bool5 = 0u;
    unsigned n_bool5 = 0u;
    for (std::size_t i = 0u; i + 5u <= fields.size(); ++i) {
        bool ok = true;
        for (std::size_t k = 0u; k < 5u; ++k) {
            if (fields[i + k].klass != bool_cls || fields[i + k].offset != fields[i].offset + k) {
                ok = false;
                break;
            }
        }
        if (ok) {
            off_bool5 = fields[i].offset;
            ++n_bool5;
        }
    }
    if (n_bool5 != 1u) return fail(11);

    // Derive the Animation wrapper class (which declares "instance") structurally from
    // Animator2D's (Int32, *, T, Single, T) state sequence rather than assuming BufferRequest.animation
    // has the same managed type.
    void* f_anim_inst = nullptr;
    std::size_t off_cur_frame = 0u;
    std::size_t off_cur_anim = 0u;
    std::size_t off_last_time = 0u;
    std::size_t off_pending_anim = 0u;
    unsigned n_anim_pair = 0u;
    for (std::size_t i = 2u; i + 2u < fields.size(); ++i) {
        void* cand_cls = fields[i].klass;
        if (!cand_cls ||
            fields[i + 1u].klass != single_cls ||
            fields[i + 2u].klass != cand_cls ||
            fields[i - 2u].klass != int32_class) {
            continue;
        }
        void* inst_field = class_get_field_from_name_(cand_cls, "instance");
        if (!inst_field) continue;
        f_anim_inst = inst_field;
        off_cur_frame = fields[i - 2u].offset;
        off_cur_anim = fields[i].offset;
        off_last_time = fields[i + 1u].offset;
        off_pending_anim = fields[i + 2u].offset;
        ++n_anim_pair;
    }
    if (n_anim_pair != 1u || !f_anim_inst) return fail(12);

    void* inst_cls = class_from_type_(field_get_type_(f_anim_inst));
    if (!inst_cls) return fail(6);
    bool has_frame_count = false;
    std::size_t off_frame_count = 0u;
    {
        void* iter = nullptr;
        while (void* f = class_get_fields_(inst_cls, &iter)) {
            if ((field_get_flags_(f) & kFieldAttrStatic) != 0) continue;
            if (class_from_type_(field_get_type_(f)) != uint16_cls) continue;
            const std::size_t off = field_get_offset_(f);
            if (!has_frame_count || off < off_frame_count) {
                off_frame_count = off;
                has_frame_count = true;
            }
        }
    }
    if (!has_frame_count) return fail(7);

    std::size_t off_bool4 = 0u;
    unsigned n_bool4 = 0u;
    for (std::size_t i = 0u; i + 5u < fields.size(); ++i) {
        bool ok = true;
        for (std::size_t k = 0u; k < 4u; ++k) {
            if (fields[i + k].klass != bool_cls ||
                fields[i + k].offset != fields[i].offset + k ||
                !IsBackingFieldName(fields[i + k].name)) {
                ok = false;
                break;
            }
        }
        if (ok && fields[i + 4u].klass == single_cls &&
            fields[i + 5u].klass == single_cls &&
            std::strcmp(fields[i + 5u].name, "filtersQuality") == 0) {
            off_bool4 = fields[i].offset;
            ++n_bool4;
        }
    }
    if (n_bool4 != 1u) return fail(13);

    animator2d_class_ = animator_class;
    animator2d_renderer_class_ = renderer_cls;
    animators_list_field_ = master_list_field;
    off_list_items_ = field_get_offset_(f_list_items);
    off_list_size_ = field_get_offset_(f_list_size);
    off_def_frame_rate_ = field_get_offset_(f_def_fps);
    off_anim_instance_ = field_get_offset_(f_anim_inst);
    off_instance_frame_count_ = off_frame_count;
    off_renderer_buffer_state_ = field_get_offset_(f_buf_state);
    off_renderer_stored_frame_ = field_get_offset_(f_stored_frame);
    off_anim_definition_ = field_get_offset_(f_anim_def);
    off_anim_renderer_ = off_renderer;
    off_anim_initialized_ = off_bool5 + 1u;
    off_anim_force_refresh_ = off_bool5 + 2u;
    off_anim_paused_ = off_bool5 + 3u;
    off_anim_current_frame_ = off_cur_frame;
    off_anim_current_ = off_cur_anim;
    off_anim_last_frame_time_ = off_last_time;
    off_anim_pending_ = off_pending_anim;
    off_anim_loop_ = off_bool4;
    off_anim_freeze_at_zero_ = off_bool4 + 1u;
    off_anim_active_ = off_bool4 + 2u;
    off_anim_suspended_ = off_bool4 + 3u;
    stats_.pacing_ready = true;
    return true;
#else
    (void)anim_image;
    (void)manager_class;
    (void)animator_class;
    (void)irenderer_class;
    (void)anim_data_class;
    (void)int32_class;
    return false;
#endif
}

bool Animator2DPacingAdapter::MatchesBufferLayout(
    std::size_t target, std::size_t animation, std::size_t id) noexcept {
    // Metadata includes a boxed header, whereas array elements contain only the value.
    // The target is the first field of the size-checked request.
    return animation > target && id > animation &&
           animation - target == offsetof(BufferRequestLayout, animation) &&
           id - target == offsetof(BufferRequestLayout, id);
}

bool Animator2DPacingAdapter::Bind(void* game_assembly_module, TargetConfig cfg) noexcept {
    // Rebinding can be retried. Never replace storage still read by a retiring worker.
    if (!StopAndReset(0u)) return false;
    cfg_ = std::move(cfg);
#if defined(_WIN32) && defined(_M_X64)
    if (!game_assembly_module || cfg_.animator_type.empty() || cfg_.renderer_interface_type.empty()) {
        return false;
    }
    ResolveExport(game_assembly_module, "il2cpp_domain_get", domain_get_);
    ResolveExport(game_assembly_module, "il2cpp_domain_get_assemblies", domain_get_assemblies_);
    ResolveExport(game_assembly_module, "il2cpp_assembly_get_image", assembly_get_image_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_image", class_get_image_);
    ResolveExport(game_assembly_module, "il2cpp_image_get_class_count", image_get_class_count_);
    ResolveExport(game_assembly_module, "il2cpp_image_get_class", image_get_class_);
    ResolveExport(game_assembly_module, "il2cpp_class_from_name", class_from_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_name", class_get_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_parent", class_get_parent_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_fields", class_get_fields_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_field_from_name", class_get_field_from_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_methods", class_get_methods_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_method_from_name", class_get_method_from_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_from_type", class_from_type_);
    ResolveExport(game_assembly_module, "il2cpp_class_is_subclass_of", class_is_subclass_of_);
    ResolveExport(game_assembly_module, "il2cpp_class_is_valuetype", class_is_valuetype_);
    ResolveExport(game_assembly_module, "il2cpp_class_value_size", class_value_size_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_static_field_data", class_get_static_field_data_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_flags", field_get_flags_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_type", field_get_type_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_offset", field_get_offset_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_name", field_get_name_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_value", field_get_value_);
    ResolveExport(game_assembly_module, "il2cpp_field_set_value", field_set_value_);
    ResolveExport(game_assembly_module, "il2cpp_field_static_get_value", field_static_get_value_);
    ResolveExport(game_assembly_module, "il2cpp_method_get_param_count", method_get_param_count_);
    ResolveExport(game_assembly_module, "il2cpp_method_get_param", method_get_param_);
    ResolveExport(game_assembly_module, "il2cpp_object_get_class", object_get_class_);
    ResolveExport(game_assembly_module, "il2cpp_array_length", array_length_);
    ResolveExport(game_assembly_module, "il2cpp_array_object_header_size", array_header_size_);
    ResolveExport(game_assembly_module, "il2cpp_thread_attach", thread_attach_);
    ResolveExport(game_assembly_module, "il2cpp_thread_detach", thread_detach_);

    if (!domain_get_ || !domain_get_assemblies_ || !assembly_get_image_ || !class_get_image_ ||
        !image_get_class_count_ || !image_get_class_ || !class_from_name_ || !class_get_name_ ||
        !class_get_fields_ || !class_get_field_from_name_ || !class_get_methods_ ||
        !class_get_method_from_name_ || !class_from_type_ || !class_is_subclass_of_ ||
        !class_is_valuetype_ || !class_value_size_ || !class_get_static_field_data_ ||
        !field_get_flags_ || !field_get_type_ || !field_get_offset_ || !field_get_name_ ||
        !field_get_value_ || !field_set_value_ || !field_static_get_value_ ||
        !method_get_param_count_ || !method_get_param_ || !object_get_class_ ||
        !array_length_ || !array_header_size_ || !thread_attach_ || !thread_detach_) {
        return false;
    }
    array_header_bytes_ = array_header_size_();
    if (array_header_bytes_ < 16u) return false;

    void* domain = domain_get_();
    std::size_t asm_count = 0u;
    const void** asms = domain ? domain_get_assemblies_(domain, &asm_count) : nullptr;
    if (!asms || asm_count == 0u) return false;

    auto find_class = [&](const char* ns, const char* name) -> void* {
        if (!name || !name[0]) return nullptr;
        const char* safe_ns = ns ? ns : "";
        for (std::size_t i = 0u; i < asm_count; ++i) {
            const void* img = assembly_get_image_(asms[i]);
            if (img) {
                if (void* cls = class_from_name_(img, safe_ns, name)) return cls;
            }
        }
        return nullptr;
    };

    void* thread_cls = find_class("System.Threading", "Thread");
    void* cts_cls = find_class("System.Threading", "CancellationTokenSource");
    void* spin_cls = find_class("System.Threading", "SpinLock");
    void* auto_ev_cls = find_class("System.Threading", "AutoResetEvent");
    void* int32_cls = find_class("System", "Int32");
    void* anim_cls = find_class(cfg_.animator_namespace.c_str(), cfg_.animator_type.c_str());
    void* irend_cls = find_class(cfg_.renderer_interface_namespace.c_str(), cfg_.renderer_interface_type.c_str());
    if (!thread_cls || !cts_cls || !spin_cls || !auto_ev_cls || !int32_cls || !anim_cls || !irend_cls) {
        return false;
    }
    const void* img_anim = class_get_image_(anim_cls);
    if (!img_anim) return false;

    // Locate the 24-byte BufferRequest value type (target, animation, id) in the profile-bound image.
    void* req_cls = nullptr;
    void* f_anim = nullptr;
    const std::size_t cls_count = image_get_class_count_(img_anim);
    for (std::size_t c = 0u; c < cls_count; ++c) {
        void* kl = image_get_class_(img_anim, c);
        if (!kl || !class_is_valuetype_(kl)) continue;
        std::uint32_t align = 0u;
        if (class_value_size_(kl, &align) != static_cast<std::int32_t>(sizeof(BufferRequestLayout))) {
            continue;
        }
        void* ft = class_get_field_from_name_(kl, "target");
        void* fa = class_get_field_from_name_(kl, "animation");
        void* fi = class_get_field_from_name_(kl, "id");
        if (ft && fa && fi &&
            ((field_get_flags_(ft) | field_get_flags_(fa) | field_get_flags_(fi)) & kFieldAttrStatic) == 0 &&
            MatchesBufferLayout(field_get_offset_(ft), field_get_offset_(fa), field_get_offset_(fi)) &&
            class_from_type_(field_get_type_(fi)) == int32_cls &&
            class_from_type_(field_get_type_(ft)) == anim_cls) {
            if (req_cls != nullptr) {
                req_cls = nullptr;
                break;
            }
            req_cls = kl;
            f_anim = fa;
        }
    }
    if (!req_cls || !f_anim) return false;

    void* anim_data_cls = class_from_type_(field_get_type_(f_anim));
    const void* compute_mi = nullptr;
    {
        void* iter = nullptr;
        while (const void* m = class_get_methods_(anim_cls, &iter)) {
            if (method_get_param_count_(m) != 2u) continue;
            if (class_from_type_(method_get_param_(m, 0u)) == int32_cls &&
                class_from_type_(method_get_param_(m, 1u)) == anim_data_cls) {
                if (compute_mi != nullptr) {
                    compute_mi = nullptr;  // Reject ambiguous match.
                    break;
                }
                compute_mi = m;
            }
        }
    }
    if (!LoadMethodPtr(compute_mi, compute_buffer_) ||
        !LoadMethodPtr(class_get_method_from_name_(thread_cls, "get_IsAlive", 0), thread_alive_) ||
        !LoadMethodPtr(class_get_method_from_name_(cts_cls, "get_IsCancellationRequested", 0), cts_cancelled_) ||
        !LoadMethodPtr(class_get_method_from_name_(spin_cls, "Enter", 1), spin_lock_enter_) ||
        !LoadMethodPtr(class_get_method_from_name_(spin_cls, "Exit", 1), spin_lock_exit_)) {
        return false;
    }

    auto is_queue_cls = [&](void* cls) -> bool {
        if (!cls) return false;
        const char* nm = class_get_name_(cls);
        return nm != nullptr && std::strncmp(nm, "Queue`1", 7) == 0;
    };

    for (std::size_t c = 0u; c < cls_count; ++c) {
        void* kl = image_get_class_(img_anim, c);
        if (!kl) continue;
        void* f_thread = nullptr;
        void* f_cts = nullptr;
        void* f_spin = nullptr;
        void* f_queue = nullptr;
        void* queue_cls = nullptr;
        bool has_auto_ev = false;
        void* iter = nullptr;
        while (void* f = class_get_fields_(kl, &iter)) {
            const int flags = field_get_flags_(f);
            if ((flags & kFieldAttrStatic) == 0 || (flags & kFieldAttrLiteral) != 0) continue;
            const void* ft = field_get_type_(f);
            void* fc = ft ? class_from_type_(ft) : nullptr;
            if (!fc) continue;
            if (fc == thread_cls) f_thread = f;
            else if (fc == cts_cls) f_cts = f;
            else if (fc == spin_cls) f_spin = f;
            else if (fc == auto_ev_cls) has_auto_ev = true;
            else if (is_queue_cls(fc)) {
                f_queue = f;
                queue_cls = fc;
            }
        }
        if (f_thread && f_cts && f_spin && f_queue && queue_cls && has_auto_ev) {
            void* f_arr = class_get_field_from_name_(queue_cls, "_array");
            void* f_head = class_get_field_from_name_(queue_cls, "_head");
            void* f_size = class_get_field_from_name_(queue_cls, "_size");
            void* f_ver = class_get_field_from_name_(queue_cls, "_version");
            if (!f_arr || !f_head || !f_size || !f_ver) return false;

            manager_class_ = kl;
            thread_field_ = f_thread;
            cts_field_ = f_cts;
            queue_field_ = f_queue;
            off_spin_lock_ = field_get_offset_(f_spin);
            queue_array_field_ = f_arr;
            queue_head_field_ = f_head;
            queue_size_field_ = f_size;
            queue_version_field_ = f_ver;
            stats_.pool_ready = true;
            (void)BindPacingFields(img_anim, kl, anim_cls, irend_cls, anim_data_cls, int32_cls);
            return true;
        }
    }
    return false;
#else
    (void)game_assembly_module;
    return false;
#endif
}

std::int32_t Animator2DPacingAdapter::ReadBufferQueueSize(void* queue) const noexcept {
    if (!queue || !queue_size_field_ || !field_get_value_) return 0;
    std::int32_t size = 0;
    field_get_value_(queue, queue_size_field_, &size);
    return size;
}

bool Animator2DPacingAdapter::PopBufferUnderSpinLock(
    void* queue, void* spin_lock_ptr, int sleep_threshold, BufferRequestLayout& out_req) const noexcept {
    out_req = {};
#if defined(_WIN32) && defined(_M_X64)
    bool lock_taken = false;
    bool has_item = false;
    __try {
        spin_lock_enter_(spin_lock_ptr, &lock_taken, nullptr);
        std::int32_t size = 0;
        field_get_value_(queue, queue_size_field_, &size);
        if (size > sleep_threshold) {
            void* arr = nullptr;
            field_get_value_(queue, queue_array_field_, &arr);
            std::int32_t head = 0;
            field_get_value_(queue, queue_head_field_, &head);
            const std::uint32_t cap = arr ? array_length_(arr) : 0u;
            if (arr && cap > 0u && head >= 0 && static_cast<std::uint32_t>(head) < cap) {
                auto* elem = reinterpret_cast<BufferRequestLayout*>(
                    static_cast<std::uint8_t*>(arr) + array_header_bytes_ +
                    static_cast<std::size_t>(head) * sizeof(BufferRequestLayout));
                out_req = *elem;
                *elem = {};
                std::int32_t next_head = head + 1;
                if (static_cast<std::uint32_t>(next_head) >= cap) next_head = 0;
                --size;
                std::int32_t ver = 0;
                field_get_value_(queue, queue_version_field_, &ver);
                ++ver;
                field_set_value_(queue, queue_head_field_, &next_head);
                field_set_value_(queue, queue_size_field_, &size);
                field_set_value_(queue, queue_version_field_, &ver);
                has_item = true;
            }
        }
    } __finally {
        if (lock_taken) {
            spin_lock_exit_(spin_lock_ptr, false, nullptr);
        }
    }
    return has_item;
#else
    (void)queue;
    (void)spin_lock_ptr;
    (void)sleep_threshold;
    return false;
#endif
}

bool Animator2DPacingAdapter::IsCtsActive(void* expected_cts) const noexcept {
    if (!expected_cts || !cts_field_ || !field_static_get_value_ || !cts_cancelled_) return false;
    void* cur = nullptr;
    field_static_get_value_(cts_field_, &cur);
    return cur != nullptr && cur == expected_cts && !cts_cancelled_(cur, nullptr);
}

unsigned long __stdcall Animator2DPacingAdapter::WorkerThreadEntry(void* param) noexcept {
    auto* worker = static_cast<ElasticWorker*>(param);
    if (worker && worker->owner) {
        worker->owner->WorkerLoop(worker);
    }
    return 0u;
}

void Animator2DPacingAdapter::WorkerLoop(ElasticWorker* worker) noexcept {
#if defined(_WIN32) && defined(_M_X64)
    void* domain = domain_get_ ? domain_get_() : nullptr;
    if (!domain || !thread_attach_ || !thread_detach_) return;
    void* il2cpp_thread = thread_attach_(domain);
    if (!il2cpp_thread) return;

    void* const cts_initial = worker->cts_initial;
    HANDLE const stop_ev = static_cast<HANDLE>(worker->stop_event);
    HANDLE waits[2]{stop_ev, static_cast<HANDLE>(worker->wake_event)};
    for (;;) {
        const DWORD r = WaitForMultipleObjects(2u, waits, FALSE, 2000u);
        if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;
        if (!IsCtsActive(cts_initial)) break;
        if (r == WAIT_TIMEOUT) continue;

        worker->active.store(true, std::memory_order_release);
        for (;;) {
            if (WaitForSingleObject(stop_ev, 0u) == WAIT_OBJECT_0) break;
            if (!IsCtsActive(cts_initial)) break;
            void* queue = nullptr;
            field_static_get_value_(queue_field_, &queue);
            if (!queue || ReadBufferQueueSize(queue) <= worker->sleep_threshold) break;
            auto* static_data = static_cast<std::uint8_t*>(class_get_static_field_data_(manager_class_));
            if (!static_data) break;
            void* spin_ptr = static_data + off_spin_lock_;

            BufferRequestLayout req{};
            if (!PopBufferUnderSpinLock(queue, spin_ptr, worker->sleep_threshold, req)) break;
            SafeExecuteBuffer(compute_buffer_, req.target, req.id, req.animation);
            req = {};
        }
        worker->active.store(false, std::memory_order_release);
    }

    worker->active.store(false, std::memory_order_release);
    thread_detach_(il2cpp_thread);
#else
    (void)worker;
#endif
}

bool Animator2DPacingAdapter::StopElasticWorkers(std::uint32_t timeout_total_ms) noexcept {
#if defined(_WIN32) && defined(_M_X64)
    if (worker_count_ == 0u && workers_stop_event_ == nullptr) {
        stopping_workers_ = false;
        return true;
    }
    stopping_workers_ = true;
    if (workers_stop_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(workers_stop_event_));
    }
    const ULONGLONG start_ms = timeout_total_ms > 0u ? GetTickCount64() : 0u;
    unsigned live = 0u;
    for (unsigned i = 0u; i < worker_count_; ++i) {
        auto& w = workers_[i];
        if (w.thread_handle != nullptr) {
            DWORD wait_ms = 0u;
            if (timeout_total_ms == INFINITE) {
                wait_ms = INFINITE;
            } else if (timeout_total_ms > 0u) {
                const ULONGLONG elapsed = GetTickCount64() - start_ms;
                wait_ms = elapsed < timeout_total_ms ? static_cast<DWORD>(timeout_total_ms - elapsed) : 0u;
            }
            if (WaitForSingleObject(static_cast<HANDLE>(w.thread_handle), wait_ms) != WAIT_OBJECT_0) {
                ++live;
                continue;
            }
            CloseHandle(static_cast<HANDLE>(w.thread_handle));
            w.thread_handle = nullptr;
        }
        if (w.wake_event != nullptr) {
            CloseHandle(static_cast<HANDLE>(w.wake_event));
            w.wake_event = nullptr;
        }
        w.stop_event = nullptr;
        w.cts_initial = nullptr;
        w.owner = nullptr;
        w.active.store(false, std::memory_order_release);
    }
    if (live > 0u) {
        return false;
    }
    if (workers_stop_event_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(workers_stop_event_));
        workers_stop_event_ = nullptr;
    }
    worker_count_ = 0u;
    stats_.max_extra_workers = 0u;
    stopping_workers_ = false;
    return true;
#else
    (void)timeout_total_ms;
    return true;
#endif
}

bool Animator2DPacingAdapter::StartElasticWorkers(
    void* cts, unsigned max_extra, std::uint32_t stop_timeout_ms) noexcept {
#if defined(_WIN32) && defined(_M_X64)
    if (!StopElasticWorkers(stop_timeout_ms)) {
        return false;
    }
    last_animator_cts_ = cts;
    if (max_extra == 0u) return true;
    workers_stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!workers_stop_event_) return false;

    unsigned started = 0u;
    for (unsigned i = 0u; i < max_extra && i < workers_.size(); ++i) {
        auto& w = workers_[i];
        w.owner = this;
        w.index = i;
        w.sleep_threshold = core::rendering::AnimatorWorkerSleepThreshold(i);
        w.stop_event = workers_stop_event_;
        w.cts_initial = cts;
        w.active.store(false, std::memory_order_release);
        w.wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!w.wake_event) {
            w.stop_event = nullptr;
            w.cts_initial = nullptr;
            w.owner = nullptr;
            break;
        }
        w.thread_handle = CreateThread(nullptr, 0u, &WorkerThreadEntry, &w, 0u, nullptr);
        if (!w.thread_handle) {
            CloseHandle(static_cast<HANDLE>(w.wake_event));
            w.wake_event = nullptr;
            w.stop_event = nullptr;
            w.cts_initial = nullptr;
            w.owner = nullptr;
            break;
        }
        ++started;
    }
    worker_count_ = started;
    stats_.max_extra_workers = started;
    if (started == 0u) {
        (void)StopElasticWorkers(0u);
        return false;
    }
    return true;
#else
    (void)cts;
    (void)max_extra;
    (void)stop_timeout_ms;
    return false;
#endif
}

bool Animator2DPacingAdapter::TryGetAnimatorLayer(void* animator, std::int32_t& layer) const noexcept {
    if (!animator || !object_is_alive_ || !component_get_game_object_ || !game_object_get_layer_ ||
        !object_is_alive_(animator, nullptr)) return false;
    void* go = component_get_game_object_(animator, nullptr);
    if (!go || !object_is_alive_(go, nullptr)) return false;
    layer = game_object_get_layer_(go, nullptr);
    return true;
}

void Animator2DPacingAdapter::PaceAnimators(std::uint32_t rendered_slots_mask) noexcept {
    if (!stats_.pacing_ready || !animators_list_field_ || !time_get_time_) return;

    void* list_ptr = nullptr;
    field_static_get_value_(animators_list_field_, &list_ptr);
    if (!list_ptr) return;

    const std::int32_t list_size = ReadRaw<std::int32_t>(list_ptr, off_list_size_);
    if (list_size <= 0) return;
    void* items = ReadRaw<void*>(list_ptr, off_list_items_);
    if (!items) return;

    const std::uint32_t cap = array_length_(items);
    const std::uint32_t count = std::min(static_cast<std::uint32_t>(list_size), cap);
    if (count == 0u) return;

    const float now = time_get_time_(nullptr);
    if (!std::isfinite(now) || now <= 0.0f) return;

    auto* const elems = reinterpret_cast<void* const*>(
        static_cast<const std::uint8_t*>(items) + array_header_bytes_);

    for (std::uint32_t i = 0u; i < count; ++i) {
        void* anim = elems[i];
        if (!anim) continue;

        const bool initialized = ReadRaw<std::uint8_t>(anim, off_anim_initialized_) != 0u;
        const bool active = ReadRaw<std::uint8_t>(anim, off_anim_active_) != 0u;
        const bool suspended = ReadRaw<std::uint8_t>(anim, off_anim_suspended_) != 0u;
        const bool paused = ReadRaw<std::uint8_t>(anim, off_anim_paused_) != 0u;
        const bool looping = ReadRaw<std::uint8_t>(anim, off_anim_loop_) != 0u;
        const bool freeze_at_zero = ReadRaw<std::uint8_t>(anim, off_anim_freeze_at_zero_) != 0u;
        const bool force_refresh = ReadRaw<std::uint8_t>(anim, off_anim_force_refresh_) != 0u;
        if (!initialized || !active || suspended || paused || !looping || freeze_at_zero || force_refresh) {
            continue;
        }
        if (ReadRaw<void*>(anim, off_anim_pending_) != nullptr) continue;

        void* def = ReadRaw<void*>(anim, off_anim_definition_);
        if (!def) continue;
        const std::int32_t fps = ReadRaw<std::int32_t>(def, off_def_frame_rate_);
        if (fps <= 0) continue;

        const float last_time = ReadRaw<float>(anim, off_anim_last_frame_time_);
        const float frame_dur = 1.0f / static_cast<float>(fps);
        const float elapsed = now - last_time;
        if (!(elapsed >= frame_dur) || !std::isfinite(elapsed)) continue;

        void* cur_anim = ReadRaw<void*>(anim, off_anim_current_);
        if (!cur_anim) continue;
        void* anim_inst = ReadRaw<void*>(cur_anim, off_anim_instance_);
        if (!anim_inst) continue;
        const std::int32_t frame_count =
            static_cast<std::int32_t>(ReadRaw<std::uint16_t>(anim_inst, off_instance_frame_count_));
        if (frame_count <= 1) continue;

        std::int32_t layer = 0;
        if (!TryGetAnimatorLayer(anim, layer)) continue;
        std::size_t slot = 0u;
        if (layer >= cfg_.first_secondary_layer && layer <= cfg_.max_secondary_layer) {
            slot = static_cast<std::size_t>((cfg_.max_secondary_layer + 1) - layer);
        }
        const bool session_rendered = slot >= 32u || (rendered_slots_mask & (1u << slot)) != 0u;

        core::rendering::Animator2DPacingInput input{};
        input.now = now;
        input.last_frame_time = last_time;
        input.frame_rate = fps;
        input.frame_count = frame_count;
        input.session_rendered = session_rendered;
        input.looping = looping;
        input.initialized = initialized;
        input.active = active;
        input.suspended = suspended;
        input.paused = paused;
        input.freeze_at_zero = freeze_at_zero;
        input.force_refresh = force_refresh;

        if (session_rendered) {
            if (static_cast<int>(elapsed / frame_dur) < 2) continue;
            void* renderer = ReadRaw<void*>(anim, off_anim_renderer_);
            if (!renderer) continue;
            void* rcls = object_get_class_(renderer);
            if (!rcls ||
                (rcls != animator2d_renderer_class_ &&
                 !class_is_subclass_of_(rcls, animator2d_renderer_class_, false))) {
                continue;
            }
            input.current_frame = ReadRaw<std::int32_t>(anim, off_anim_current_frame_);
            input.buffer_state = static_cast<core::rendering::Animator2DBufferState>(
                ReadRaw<std::int32_t>(renderer, off_renderer_buffer_state_));
            input.stored_frame_index = ReadRaw<std::int32_t>(renderer, off_renderer_stored_frame_);
        }

        const auto decision = core::rendering::ComputeAnimator2DPacing(input);
        if (decision.action != core::rendering::Animator2DPacingAction::None) {
            WriteRaw<float>(anim, off_anim_last_frame_time_, decision.adjusted_last_frame_time);
            if (decision.action == core::rendering::Animator2DPacingAction::HoldUnrendered) {
                ++stats_.held_unrendered;
            } else {
                ++stats_.clamped_buffered;
            }
        }
    }
}

void Animator2DPacingAdapter::MaintainWorkerPool(std::uint64_t now_ms) noexcept {
#if defined(_WIN32) && defined(_M_X64)
    if (!stats_.pool_ready || !thread_field_ || !cts_field_ || !queue_field_) return;
    if (stopping_workers_) {
        if (!StopElasticWorkers(0u)) return;
    }
    if (last_animator_cts_ != nullptr && worker_count_ > 0u) {
        void* queue = nullptr;
        field_static_get_value_(queue_field_, &queue);
        if (queue) {
            const std::int32_t qsize = ReadBufferQueueSize(queue);
            const unsigned required = core::rendering::ComputeActiveExtraAnimatorWorkers(qsize, worker_count_);
            for (unsigned i = 0u; i < required && i < worker_count_; ++i) {
                auto& w = workers_[i];
                if (w.wake_event != nullptr && !w.active.load(std::memory_order_acquire)) {
                    SetEvent(static_cast<HANDLE>(w.wake_event));
                    ++stats_.worker_wakeups;
                }
            }
        }
        if (last_start_check_ms_ != 0u && now_ms >= last_start_check_ms_ &&
            (now_ms - last_start_check_ms_) < 2000u) {
            return;
        }
    } else if (last_start_check_ms_ != 0u && now_ms >= last_start_check_ms_ &&
               (now_ms - last_start_check_ms_) < 250u) {
        return;
    }
    last_start_check_ms_ = now_ms;

    void* main_thread_obj = nullptr;
    void* cts = nullptr;
    field_static_get_value_(thread_field_, &main_thread_obj);
    field_static_get_value_(cts_field_, &cts);
    if (!main_thread_obj || !cts) return;
    if (cts == last_animator_cts_ && worker_count_ > 0u) return;
    if (!thread_alive_(main_thread_obj, nullptr) || cts_cancelled_(cts, nullptr)) return;

    const unsigned max_extra =
        core::rendering::ComputeExtraAnimatorWorkers(LogicalCoreCount(), ReadWorkerOverrideFromEnv());
    (void)StartElasticWorkers(cts, max_extra, 0u);
#else
    (void)now_ms;
#endif
}

void Animator2DPacingAdapter::Tick(std::uint32_t rendered_slots_mask, std::uint64_t now_ms) noexcept {
    if (!stats_.pool_ready) return;
    PaceAnimators(rendered_slots_mask);
    MaintainWorkerPool(now_ms);
}

bool Animator2DPacingAdapter::StopAndReset(std::uint32_t timeout_ms) noexcept {
    stats_.pool_ready = false;
    stats_.pacing_ready = false;
    if (!StopElasticWorkers(timeout_ms)) return false;
    last_animator_cts_ = nullptr;
    last_start_check_ms_ = 0u;
    manager_class_ = nullptr;
    animators_list_field_ = nullptr;
    object_is_alive_ = nullptr;
    return true;
}

void Animator2DPacingAdapter::Shutdown() noexcept {
    // Worker records borrow this adapter. A timeout is not proof of completion.
    (void)StopAndReset(UINT32_MAX);
}

}  // namespace single_window::adapters::sessions::dofus
