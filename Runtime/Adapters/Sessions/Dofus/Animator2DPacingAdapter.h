#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "Runtime/Core/Rendering/AnimatorPacingPolicy.h"

namespace single_window::adapters::sessions::dofus {

struct Animator2DPacingStats {
    bool pool_ready = false;
    bool pacing_ready = false;
    int pacing_fail_stage = 0;
    unsigned max_extra_workers = 0u;
    std::uint64_t held_unrendered = 0u;
    std::uint64_t clamped_buffered = 0u;
    std::uint64_t worker_wakeups = 0u;
};

// Isolates Ankama.Animator2D hidden-tab decorative animation pacing and elastic worker-pool
// management behind public/structural IL2CPP bindings (zero hardcoded obfuscated names).
class Animator2DPacingAdapter final {
public:
    struct TargetConfig {
        std::string animator_namespace{};
        std::string animator_type{};
        std::string renderer_interface_namespace{};
        std::string renderer_interface_type{};
        std::int32_t first_secondary_layer = 23;
        std::int32_t max_secondary_layer = 30;
    };

    Animator2DPacingAdapter() = default;
    ~Animator2DPacingAdapter();

    Animator2DPacingAdapter(const Animator2DPacingAdapter&) = delete;
    Animator2DPacingAdapter& operator=(const Animator2DPacingAdapter&) = delete;

    bool Bind(void* game_assembly_module, TargetConfig cfg) noexcept;
    void Tick(std::uint32_t rendered_slots_mask, std::uint64_t now_ms) noexcept;
    void Shutdown() noexcept;

    const Animator2DPacingStats& Stats() const noexcept { return stats_; }

private:
    friend struct AnimatorWorkerLifetimeProbe;

    struct BufferRequestLayout {
        void* target = nullptr;
        void* animation = nullptr;
        std::int32_t id = 0;
        std::int32_t pad = 0;
    };
    static_assert(sizeof(BufferRequestLayout) == 24u);

    struct ElasticWorker {
        Animator2DPacingAdapter* owner = nullptr;
        unsigned index = 0u;
        int sleep_threshold = 0;
        void* thread_handle = nullptr;
        void* wake_event = nullptr;
        void* stop_event = nullptr;
        void* cts_initial = nullptr;
        std::atomic<bool> active{false};
    };

    bool BindPacingFields(const void* anim_image, void* manager_class,
                          void* animator_class, void* irenderer_class,
                          void* anim_data_class, void* int32_class) noexcept;
    static bool MatchesBufferLayout(std::size_t target, std::size_t animation, std::size_t id) noexcept;
    bool TryGetAnimatorLayer(void* animator, std::int32_t& layer) const noexcept;
    void PaceAnimators(std::uint32_t rendered_slots_mask) noexcept;
    void MaintainWorkerPool(std::uint64_t now_ms) noexcept;
    bool StartElasticWorkers(void* cts, unsigned max_extra, std::uint32_t stop_timeout_ms) noexcept;
    bool StopElasticWorkers(std::uint32_t timeout_total_ms) noexcept;
    bool StopAndReset(std::uint32_t timeout_ms) noexcept;
    std::int32_t ReadBufferQueueSize(void* queue) const noexcept;
    bool PopBufferUnderSpinLock(void* queue, void* spin_lock_ptr, int sleep_threshold,
                                BufferRequestLayout& out_req) const noexcept;
    bool IsCtsActive(void* expected_cts) const noexcept;
    void WorkerLoop(ElasticWorker* worker) noexcept;
    static unsigned long __stdcall WorkerThreadEntry(void* param) noexcept;

    TargetConfig cfg_{};
    Animator2DPacingStats stats_{};

    // IL2CPP runtime exports
    void* (*domain_get_)() = nullptr;
    const void** (*domain_get_assemblies_)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image_)(const void*) = nullptr;
    const void* (*class_get_image_)(void*) = nullptr;
    std::size_t (*image_get_class_count_)(const void*) = nullptr;
    void* (*image_get_class_)(const void*, std::size_t) = nullptr;
    void* (*class_from_name_)(const void*, const char*, const char*) = nullptr;
    const char* (*class_get_name_)(void*) = nullptr;
    void* (*class_get_parent_)(void*) = nullptr;
    void* (*class_get_fields_)(void*, void**) = nullptr;
    void* (*class_get_field_from_name_)(void*, const char*) = nullptr;
    const void* (*class_get_methods_)(void*, void**) = nullptr;
    const void* (*class_get_method_from_name_)(void*, const char*, int) = nullptr;
    void* (*class_from_type_)(const void*) = nullptr;
    bool (*class_is_subclass_of_)(void*, void*, bool) = nullptr;
    bool (*class_is_valuetype_)(void*) = nullptr;
    std::int32_t (*class_value_size_)(void*, std::uint32_t*) = nullptr;
    void* (*class_get_static_field_data_)(void*) = nullptr;
    int (*field_get_flags_)(const void*) = nullptr;
    const void* (*field_get_type_)(const void*) = nullptr;
    std::size_t (*field_get_offset_)(const void*) = nullptr;
    const char* (*field_get_name_)(const void*) = nullptr;
    void (*field_get_value_)(void*, void*, void*) = nullptr;
    void (*field_set_value_)(void*, void*, void*) = nullptr;
    void (*field_static_get_value_)(void*, void*) = nullptr;
    std::uint32_t (*method_get_param_count_)(const void*) = nullptr;
    const void* (*method_get_param_)(const void*, std::uint32_t) = nullptr;
    void* (*object_get_class_)(void*) = nullptr;
    std::uint32_t (*array_length_)(void*) = nullptr;
    std::uint32_t (*array_header_size_)() = nullptr;
    void* (*thread_attach_)(void*) = nullptr;
    void (*thread_detach_)(void*) = nullptr;
    std::uint32_t array_header_bytes_ = 0u;

    // Pool manager bindings
    void* manager_class_ = nullptr;
    void* thread_field_ = nullptr;
    void* cts_field_ = nullptr;
    void* queue_field_ = nullptr;
    std::size_t off_spin_lock_ = 0u;
    void* queue_array_field_ = nullptr;
    void* queue_head_field_ = nullptr;
    void* queue_size_field_ = nullptr;
    void* queue_version_field_ = nullptr;

    bool (*thread_alive_)(void*, const void*) = nullptr;
    bool (*cts_cancelled_)(void*, const void*) = nullptr;
    void (*spin_lock_enter_)(void*, bool*, const void*) = nullptr;
    void (*spin_lock_exit_)(void*, bool, const void*) = nullptr;
    void (*compute_buffer_)(void*, std::int32_t, void*, const void*) = nullptr;

    // Pacing bindings
    void* animator2d_class_ = nullptr;
    void* animator2d_renderer_class_ = nullptr;
    void* animators_list_field_ = nullptr;
    bool (*object_is_alive_)(void*, const void*) = nullptr;
    float (*time_get_time_)(const void*) = nullptr;
    void* (*component_get_game_object_)(void*, const void*) = nullptr;
    std::int32_t (*game_object_get_layer_)(void*, const void*) = nullptr;

    std::size_t off_list_items_ = 0u;
    std::size_t off_list_size_ = 0u;
    std::size_t off_def_frame_rate_ = 0u;
    std::size_t off_anim_instance_ = 0u;
    std::size_t off_instance_frame_count_ = 0u;
    std::size_t off_renderer_buffer_state_ = 0u;
    std::size_t off_renderer_stored_frame_ = 0u;
    std::size_t off_anim_definition_ = 0u;
    std::size_t off_anim_renderer_ = 0u;
    std::size_t off_anim_initialized_ = 0u;
    std::size_t off_anim_force_refresh_ = 0u;
    std::size_t off_anim_paused_ = 0u;
    std::size_t off_anim_current_frame_ = 0u;
    std::size_t off_anim_current_ = 0u;
    std::size_t off_anim_last_frame_time_ = 0u;
    std::size_t off_anim_pending_ = 0u;
    std::size_t off_anim_loop_ = 0u;
    std::size_t off_anim_freeze_at_zero_ = 0u;
    std::size_t off_anim_active_ = 0u;
    std::size_t off_anim_suspended_ = 0u;

    // Worker pool runtime state
    void* last_animator_cts_ = nullptr;
    std::uint64_t last_start_check_ms_ = 0u;
    unsigned worker_count_ = 0u;
    bool stopping_workers_ = false;
    void* workers_stop_event_ = nullptr;
    std::array<ElasticWorker, core::rendering::kMaxOverrideAnimatorWorkers> workers_{};
};

}  // namespace single_window::adapters::sessions::dofus
