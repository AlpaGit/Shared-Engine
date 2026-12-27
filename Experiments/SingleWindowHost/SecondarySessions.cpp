#include "Experiments/SingleWindowHost/SingleWindowLiveHost.h"

namespace single_window::experiments::host {

bool SingleWindowLiveHost::EnqueueExternalLaunch(
    adapters::sessions::dofus::ZaapLaunchParams params,
    std::size_t preferred_slot) {
    if (!params.IsValid() || preferred_slot >= kMaxSlots) {
        params.Scrub();
        return false;
    }
    std::lock_guard<std::mutex> lock(external_launches_mutex_);
    if (external_launches_sealed_ || external_launches_.size() >= kMaxSlots) {
        params.Scrub();
        return false;
    }
    external_launches_.push_back({preferred_slot, std::move(params)});
    return true;
}

std::size_t SingleWindowLiveHost::PendingExternalLaunchCount() const {
    std::lock_guard<std::mutex> lock(external_launches_mutex_);
    return external_launches_.size();
}

bool SingleWindowLiveHost::SealLaunchAdmissions(bool require_idle) {
    std::lock_guard<std::mutex> lock(external_launches_mutex_);
    // Test the external queue before sealing the pipe. Both paths must remain
    // available if a launch arrived during the idle grace period.
    if (require_idle && (!external_launches_.empty() ||
                         (pipe_server_ && !pipe_server_->SealIfIdle()))) return false;
    external_launches_sealed_ = true;
    external_launches_.clear();  // Each parameter destructor scrubs the launch data.
    return true;
}

bool SingleWindowLiveHost::RequestCloseSlot(std::size_t slot_index) noexcept {
    if (!IsActive() || slot_index == 0u || slot_index >= kMaxSlots) return false;
    const auto* registry = Registry();
    if (!registry || !registry->IsOnOwnerThread()) return false;
    const auto key = slots_[slot_index].session_key;
    if (key.IsValid()) return RequestAccountClose(key);
    // Only an unpublished slot lacks a key for the normal close path.
    if (slots_[slot_index].phase != SlotPhase::Empty &&
        slots_[slot_index].phase != SlotPhase::Disconnecting &&
        slots_[slot_index].phase != SlotPhase::DisconnectFailed) {
        slots_[slot_index].close_requested = true;
        return true;
    }
    return false;
}

std::size_t SingleWindowLiveHost::ActiveContextSlot() const noexcept {
    return secondary_bootstrap_ ? secondary_bootstrap_->ActiveContextSlot() : 0u;
}

std::size_t SingleWindowLiveHost::VisibleSlot() const noexcept {
    return secondary_bootstrap_ ? secondary_bootstrap_->VisibleSlot() : 0u;
}

void* SingleWindowLiveHost::SlotEventBus(std::size_t slot_index) const noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots) return nullptr;
    if (slots_[slot_index].identity.event_bus_handle != 0u) {
        return reinterpret_cast<void*>(slots_[slot_index].identity.event_bus_handle);
    }
    if (secondary_bootstrap_) {
        return secondary_bootstrap_->InspectSlot(slot_index).event_bus_instance;
    }
    return nullptr;
}

void* SingleWindowLiveHost::NeutralEventBus() const noexcept {
    return host_.identity.event_bus_handle != 0u
        ? reinterpret_cast<void*>(host_.identity.event_bus_handle)
        : nullptr;
}

bool SingleWindowLiveHost::RequestAccountClose(core::sessions::SessionKey key) noexcept {
    auto* registry = Registry();
    if (!IsActive() || !registry || !registry->IsOnOwnerThread() ||
        !registry->IsReady(key)) return false;
    for (std::size_t i = 1; i < kMaxSlots; ++i) {
        if (slots_[i].session_key != key) continue;
        const bool first_request = !slots_[i].close_requested;
        // Mark closing immediately so SwitchableSessionAtSlot excludes it on the same tick,
        // and route the lifecycle event through EventSource -> SessionMailbox for frame-boundary dispatch.
        slots_[i].close_requested = true;
        if (first_request && host_composition_) {
            try {
                if (event_source_ && slots_[i].close_subscription.IsValid()) {
                    adapters::events::dofus::IncomingEventData ev{};
                    ev.category = core::events::EventCategory::Lifecycle;
                    ev.sequence = slots_[i].next_close_sequence++;
                    ev.payload_tag = kMailboxCloseRequestTag;
                    (void)event_source_->EmitSynchronous(slots_[i].close_subscription, std::move(ev));
                } else {
                    core::events::EventEnvelope env{};
                    env.target = key;
                    env.order.source = kCloseEventSource;
                    env.order.sequence = 0u;
                    env.category = core::events::EventCategory::Lifecycle;
                    env.origin_kind = core::events::EventOriginKind::SynchronousEvent;
                    env.ordering_authority = core::events::OrderingAuthority::ClientGuaranteed;
                    env.payload_tag = kMailboxCloseRequestTag;
                    (void)host_composition_->Mailbox().Enqueue(std::move(env));
                }
            } catch (...) {
            }
        }
        return true;
    }
    return false;
}

bool SingleWindowLiveHost::HasUniqueIdentity(
    std::size_t index, const adapters::sessions::dofus::ObservedCompositorSession& candidate) const noexcept {
    if (!host_.IsDistinct(candidate.compositor_handle, candidate.event_bus_handle,
                          candidate.mutable_registry_handle)) return false;
    for (std::size_t other = 1; other < kMaxSlots; ++other) {
        if (other == index) continue;
        const auto& id = slots_[other].identity;
        if (id.compositor_handle == candidate.compositor_handle ||
            id.event_bus_handle == candidate.event_bus_handle ||
            id.mutable_registry_handle == candidate.mutable_registry_handle) return false;
    }
    return true;
}

void SingleWindowLiveHost::RefreshOccupiedAccountSlots() noexcept {
    std::size_t occupied = 0u;
    const std::size_t start = IsNeutral() ? 1u : 0u;
    for (std::size_t s = start; s < kMaxSlots; ++s) {
        if (s == 0u && !IsNeutral()) {
            if (host_.Ready() || slots_[0].phase != SlotPhase::Empty) {
                ++occupied;
            }
            continue;
        }
        if (slots_[s].phase != SlotPhase::Empty || slots_[s].teardown_status.IsUnloadPending()) {
            ++occupied;
        }
    }
    occupied_account_slots_.store(occupied, std::memory_order_release);
}

std::size_t SingleWindowLiveHost::EffectiveMaxAccountsPerHost() const noexcept {
    const std::size_t hard_cap = IsNeutral() ? (kMaxSlots - 1u) : kMaxSlots;
    const std::size_t configured =
        core::sessions::ClampMaxAccountsPerHost(feature_config_.max_accounts_per_host);
    return configured < hard_cap ? configured : hard_cap;
}

void SingleWindowLiveHost::ProcessIncomingLaunches(std::uint64_t now_ns) {
    if (!zaap_backend_ || !zaap_backend_->IsResolved()) {
        return;
    }
    if (!host_.Ready()) {
        return;
    }

    if (!startup_loading_.IsVerified()) {
        const auto candidate = suspended_view_.value_or(presentation_->Viewport().AttachedSession());
        if (!Registry() || !startup_loading_.CanAdmit(Registry()->IsReady(candidate))) return;
    }
    // Serialize secondary startup/teardown so only one session links, composes, or disconnects at a time.
    for (std::size_t s = 1u; s < kMaxSlots; ++s) {
        if (core::sessions::IsSlotPhaseTransitioning(ToCoreSlotPhase(slots_[s].phase))) {
            return;
        }
    }

    const std::size_t max_accounts = EffectiveMaxAccountsPerHost();
    if (ActiveHostedAccountCount() >= max_accounts) {
        return;
    }

    auto slot_is_free = [&](std::size_t s) noexcept {
        return s >= 1u && s < kMaxSlots && AccountNumber(s) < kMaxSlots &&
               slots_[s].phase == SlotPhase::Empty &&
               !slots_[s].teardown_status.IsUnloadPending();
    };

    std::size_t free_slot = 0u;
    LaunchConnection connection;
    std::optional<adapters::sessions::dofus::ZaapLaunchParams> pending;

    {
        std::lock_guard<std::mutex> lock(external_launches_mutex_);
        for (auto it = external_launches_.begin(); it != external_launches_.end(); ++it) {
            std::size_t candidate = it->preferred_slot;
            if (candidate == 0u) {
                for (std::size_t s = 1u; s < kMaxSlots; ++s) {
                    if (slot_is_free(s)) {
                        candidate = s;
                        break;
                    }
                }
            }
            if (candidate != 0u && slot_is_free(candidate)) {
                free_slot = candidate;
                pending = std::move(it->params);
                external_launches_.erase(it);
                break;
            }
        }
    }

    if (!pending.has_value()) {
        if (pipe_server_ == nullptr) {
            return;
        }
        for (std::size_t s = 1u; s < kMaxSlots; ++s) {
            if (slot_is_free(s)) {
                free_slot = s;
                break;
            }
        }
        if (free_slot == 0u) return;
        // Reserve capacity atomically before popping so the pipe worker never observes
        // a transient drop below max_accounts_per_host between pop and slot assignment.
        occupied_account_slots_.fetch_add(1u, std::memory_order_acq_rel);
        pending = pipe_server_->PopPendingLaunch(connection);
        if (!pending.has_value()) {
            RefreshOccupiedAccountSlots();
            return;
        }
    }

    received_launch_ = true;
    idle_exit_grace_.Reset();
    if (!secondary_bootstrap_ || !secondary_bootstrap_->AreHooksInstalled()) {
        pending->Scrub();
        RefreshOccupiedAccountSlots();
        LogLine("session=rejected_isolation_unavailable");
        return;
    }

    std::string detail;
    auto link = zaap_backend_->OpenSecondaryLink(*pending, &detail);
    pending->Scrub();
    if (!link.has_value()) {
        RefreshOccupiedAccountSlots();
        LogLine("session=zaap_open_failed slot=" + std::to_string(AccountNumber(free_slot)) + " detail=" + detail);
        return;
    }

    auto& slot = slots_[free_slot];
    slot.launch_connection = std::move(connection);
    slot.zaap_link = *link;
    slot.phase_started_ns = now_ns;
    slot.phase_started_logical_frame = logical_frame_counter_;
    slot.phase = SlotPhase::ZaapLinking;
    RefreshOccupiedAccountSlots();
    LogLine("session=zaap_linking slot=" + std::to_string(AccountNumber(free_slot)));
}

void SingleWindowLiveHost::BeginGracefulSlotClose(std::size_t slot_index, std::uint64_t now_ns) {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return;
    }
    auto& slot = slots_[slot_index];
    slot.close_requested = false;
    const std::size_t account_no = AccountNumber(slot_index);
    const bool retrying = slot.phase == SlotPhase::DisconnectFailed;
    const bool had_observed_session =
        retrying || slot.was_session_observed || slot.phase == SlotPhase::SessionObserved;

    // Release focus once. A retry resolves the compositor from its live GC handle.
    if (!retrying) CloseAccount(slot_index);
    void* comp = secondary_bootstrap_
        ? secondary_bootstrap_->InspectSlot(slot_index).compositor_instance : nullptr;

    auto quarantine_discovery_failure = [&](const char* reason) {
        slot.disconnect_transport = nullptr;
        slot.disconnect_lease.reset();
        slot.disconnect_started_logical_frame = logical_frame_counter_;
        slot.disconnect_started_ns = now_ns;
        slot.disconnect_retry_sent = false;
        slot.phase = SlotPhase::DisconnectFailed;
        if (!retrying) {
            LogLine("session=disconnect_discovery_failed slot=" + std::to_string(account_no) +
                    " reason=" + reason + " quarantined=1");
        }
    };

    bool options_saved = false;
    if (session_backend_ && session_backend_->ResolvedControlBindings() != nullptr && comp != nullptr) {
        const auto disc_res = session_backend_->DiscoverCompositorSessionWithStatus(comp);
        if (disc_res.objects.has_value()) {
            const auto& disc = *disc_res.objects;
            const auto* ctrl = session_backend_->ResolvedControlBindings();
            // Protect all objects before calling managed code, including synchronous disconnects.
            if (!slot.RetainDisconnectTransport(*ctrl, disc)) {
                quarantine_discovery_failure("gc_lease_unavailable");
                return;
            }
            const auto prev_ctx = secondary_bootstrap_->EnterCompositorContext(comp);
            const bool saved = ctrl->SaveOptions(disc.options, /*create_backup=*/false);
            options_saved = true;
            LogLine("session=options_save slot=" + std::to_string(account_no) +
                    " ok=" + (saved ? "1" : "0"));

            const auto conn_before = ctrl->IsTransportConnected(disc.transport);
            bool keep_pending_or_quarantined = false;
            if (!conn_before.has_value() || *conn_before) {
                const bool req_ok = ctrl->RequestTransportDisconnect(disc.transport);
                const auto conn_after = ctrl->IsTransportConnected(disc.transport);
                if (conn_after.has_value() && !*conn_after) {
                    LogLine("session=disconnected slot=" + std::to_string(account_no) +
                            " confirmed=1 sync=1");
                } else {
                    slot.disconnect_started_logical_frame = logical_frame_counter_;
                    slot.disconnect_started_ns = now_ns;
                    slot.disconnect_retry_sent = false;
                    if (req_ok) {
                        slot.phase = SlotPhase::Disconnecting;
                        LogLine("session=disconnect_pending slot=" + std::to_string(account_no));
                    } else {
                        // Never tear down a live transport when disconnect could not be issued.
                        slot.phase = SlotPhase::DisconnectFailed;
                        LogLine("session=disconnect_unconfirmed slot=" + std::to_string(account_no) +
                                " quarantined=1 req_ok=" + (req_ok ? "1" : "0"));
                    }
                    keep_pending_or_quarantined = true;
                }
            } else {
                LogLine("session=disconnected slot=" + std::to_string(account_no) + " confirmed=1 already=1");
            }
            secondary_bootstrap_->LeaveContext(prev_ctx);
            if (keep_pending_or_quarantined) {
                return;
            }
        } else {
            using adapters::sessions::dofus::SessionDiscoveryStatus;
            const bool reflection_error =
                disc_res.status == SessionDiscoveryStatus::BindingsIncomplete ||
                disc_res.status == SessionDiscoveryStatus::RegistryReadFailed ||
                disc_res.status == SessionDiscoveryStatus::ValidationMismatch;
            // Never silently destroy a previously observed session (or an ambiguous reflection
            // error where a live transport cannot be ruled out).
            if (had_observed_session || reflection_error) {
                quarantine_discovery_failure(
                    adapters::sessions::dofus::SessionDiscoveryStatusName(disc_res.status));
                return;
            }
        }
    } else if (had_observed_session) {
        quarantine_discovery_failure("control_backend_unavailable");
        return;
    }

    if (!options_saved && secondary_bootstrap_) {
        secondary_bootstrap_->SaveSlotOptions(slot_index);
    }
    TeardownSecondarySlot(slot_index);
}

void SingleWindowLiveHost::PollSlotDisconnect(std::size_t slot_index, std::uint64_t now_ns) {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return;
    }
    auto& slot = slots_[slot_index];
    if (slot.phase != SlotPhase::Disconnecting && slot.phase != SlotPhase::DisconnectFailed) {
        return;
    }
    const auto* ctrl = session_backend_ ? session_backend_->ResolvedControlBindings() : nullptr;

    // A cached address is never evidence of ownership. Reacquire from the slot
    // instead of polling an unrooted object or replaying a saved compositor pointer.
    if (!slot.disconnect_lease || !slot.disconnect_transport) {
        slot.disconnect_transport = nullptr;
        slot.disconnect_lease.reset();
        slot.phase = SlotPhase::DisconnectFailed;
        const bool due = core::sessions::HasSlotDeadlineElapsed(
            now_ns,
            slot.disconnect_started_ns,
            kDisconnectRetryNs,
            logical_frame_counter_,
            slot.disconnect_started_logical_frame,
            core::sessions::SlotPolicyConfig{}.disconnect_retry_fallback_frames);
        if (due) BeginGracefulSlotClose(slot_index, now_ns);
        return;
    }

    bool confirmed_disconnected = false;
    if (ctrl != nullptr && slot.disconnect_transport != nullptr) {
        const auto connected = ctrl->IsTransportConnected(slot.disconnect_transport);
        confirmed_disconnected = connected.has_value() && !*connected;
    }
    if (confirmed_disconnected) {
        const bool recovered = (slot.phase == SlotPhase::DisconnectFailed);
        LogLine("session=disconnected slot=" + std::to_string(AccountNumber(slot_index)) +
                " confirmed=1 recovered=" + (recovered ? "1" : "0"));
        TeardownSecondarySlot(slot_index);
        return;
    }

    core::sessions::SlotPolicyConfig policy_cfg{};
    policy_cfg.disconnect_retry_ns = kDisconnectRetryNs;
    policy_cfg.disconnect_quarantine_ns = kDisconnectQuarantineNs;
    const auto wait = core::sessions::EvaluateDisconnectWait(
        ToCoreSlotPhase(slot.phase),
        slot.disconnect_retry_sent,
        now_ns,
        slot.disconnect_started_ns,
        logical_frame_counter_,
        slot.disconnect_started_logical_frame,
        policy_cfg);

    if (wait.should_retry && ctrl != nullptr && slot.disconnect_transport != nullptr) {
        slot.disconnect_retry_sent = true;
        const bool req_ok = ctrl->RequestTransportDisconnect(slot.disconnect_transport);
        LogLine("session=disconnect_retry slot=" + std::to_string(AccountNumber(slot_index)) +
                " req_ok=" + (req_ok ? "1" : "0"));
    }

    if (wait.should_quarantine) {
        // Keep the slot quarantined (and its GC lease alive) instead of tearing down an
        // unconfirmed transport; keep polling so late disconnect completion can still reclaim it.
        slot.phase = SlotPhase::DisconnectFailed;
        LogLine("session=disconnect_unconfirmed slot=" + std::to_string(AccountNumber(slot_index)) +
                " quarantined=1");
    }
}

void SingleWindowLiveHost::TeardownSecondarySlot(std::size_t slot_index) {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return;
    }
    auto& slot = slots_[slot_index];
    const bool had_active_slot =
        slot.phase != SlotPhase::Empty || slot.session_key.IsValid() || slot.zaap_link.IsAllocated();
    slot.disconnect_transport = nullptr;
    slot.disconnect_lease.reset();
    slot.was_session_observed = false;
    CloseAccount(slot_index);
    if (feature_config_.enable_ui_memory_cleanup && slot.unity_view.ui_document_gchandle != 0u) {
        const auto purged =
            perf_.ui_memory_cleanup.PurgeClosedDocumentHandleVisualElements(slot.unity_view.ui_document_gchandle);
        if (purged > 0u) {
            LogLine("ui_cleanup=closed_panel_ve slot=" + std::to_string(AccountNumber(slot_index)) +
                    " removed=" + std::to_string(purged));
        }
    }
    if (secondary_bootstrap_) {
        secondary_bootstrap_->DestroySecondaryCompositor(slot_index);
    }
    if (projection_backend_ && slot.unity_view.IsAllocated()) {
        slot.teardown_status = projection_backend_->BeginDestroyIsolatedSessionView(slot.unity_view);
    }
    if (had_active_slot && feature_config_.enable_runtime_tuning) {
        perf_.runtime_tuning.ScheduleCloseCleanup(perf_.prev_frame_ts_ns);
    }
    if (zaap_backend_ && slot.zaap_link.IsAllocated()) {
        zaap_backend_->CloseSecondaryLink(slot.zaap_link);
    }
    const auto keep_teardown = slot.teardown_status;
    // Reset releases this launch only after disconnect and link teardown. A
    // quarantined transport retains its connection until teardown is allowed.
    const bool notify_launcher = static_cast<bool>(slot.launch_connection);
    slot = {};
    slot.teardown_status = keep_teardown;
    RefreshOccupiedAccountSlots();
    if (notify_launcher) {
        LogLine("session=launch_released slot=" + std::to_string(AccountNumber(slot_index)));
    }
    if (had_active_slot && external_observer_.on_slot_closed != nullptr) {
        external_observer_.on_slot_closed(slot_index, external_observer_.user_data);
    }
}

void SingleWindowLiveHost::AdvanceSecondarySlots(std::uint64_t now_ns) {
    // Evaluate startup/boot timeouts against monotonic time (with a logical-frame
    // fallback only when no timestamp is provided) so multi-pass cadences never shorten deadlines.
    auto has_phase_timed_out = [&](HostedSlot& s, std::uint64_t timeout_ns,
                                   std::uint64_t fallback_logical_frames) -> bool {
        return core::sessions::HasSlotDeadlineElapsed(
            now_ns, s.phase_started_ns, timeout_ns,
            logical_frame_counter_, s.phase_started_logical_frame, fallback_logical_frames);
    };

    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        auto& slot = slots_[i];
        if (slot.phase == SlotPhase::Disconnecting || slot.phase == SlotPhase::DisconnectFailed) {
            PollSlotDisconnect(i, now_ns);
            continue;
        }
        if (slot.close_requested) {
            BeginGracefulSlotClose(i, now_ns);
            continue;
        }
        if (!zaap_backend_ || !projection_backend_) continue;
        if (slot.teardown_status.IsUnloadPending()) {
            projection_backend_->PollSceneUnloadCompleted(slot.teardown_status);
        }
        if (slot.phase == SlotPhase::ZaapLinking) {
            if (zaap_backend_->PollLinkOpened(slot.zaap_link)) {
                std::string view_err;
                const std::string tag = "Slot" + std::to_string(AccountNumber(i));
                auto view = projection_backend_->CreateIsolatedSessionView(
                    tag, host_.surface, slot.teardown_status, &view_err, i);
                if (!view.has_value()) {
                    LogLine("session=isolated_view_failed slot=" + std::to_string(AccountNumber(i)) + " detail=" + view_err);
                    TeardownSecondarySlot(i);
                    continue;
                }
                slot.unity_view = *view;
                slot.phase = SlotPhase::TechnicalViewStaged;
                LogLine("session=technical_view_staged slot=" + std::to_string(AccountNumber(i)) +
                        " zero_rt=" + (slot.unity_view.zero_render_texture ? "1" : "0") +
                        " layer=" + std::to_string(slot.unity_view.isolated_layer) +
                        " mask=" + std::to_string(slot.unity_view.culling_mask));

                if (!secondary_bootstrap_ || !secondary_bootstrap_->AreHooksInstalled()) {
                    TeardownSecondarySlot(i);
                    continue;
                }
                adapters::sessions::dofus::SecondarySlotViewBinding bind{};
                bind.scene_handle = slot.unity_view.scene;
                bind.zaap_link_gchandle = slot.zaap_link.link_gchandle;
                bind.camera_gchandle = slot.unity_view.camera_component_gchandle;
                bind.ui_object_gchandle = slot.unity_view.ui_object_gchandle;
                bind.ui_document_gchandle = slot.unity_view.ui_document_gchandle;
                bind.isolated_layer = slot.unity_view.isolated_layer;
                bind.culling_mask = slot.unity_view.culling_mask;
                std::string spawn_err;
                if (secondary_bootstrap_->SpawnSecondaryCompositor(i, bind, &spawn_err)) {
                    slot.phase_started_ns = now_ns;
                    slot.phase_started_logical_frame = logical_frame_counter_;
                    slot.phase = SlotPhase::CompositorBooting;
                    LogLine("session=secondary_compositor_booting slot=" + std::to_string(AccountNumber(i)));
                } else {
                    LogLine("session=secondary_compositor_spawn_failed slot=" + std::to_string(AccountNumber(i)) +
                            " detail=" + spawn_err);
                    TeardownSecondarySlot(i);
                }
            } else if (has_phase_timed_out(slot, kZaapLinkTimeoutNs, 600u)) {
                LogLine("session=zaap_link_timeout slot=" + std::to_string(AccountNumber(i)));
                TeardownSecondarySlot(i);
            }
        } else if (slot.phase == SlotPhase::CompositorBooting && secondary_bootstrap_) {
            const auto snap = secondary_bootstrap_->InspectSlot(i);
            if (snap.quit_intercepted) {
                LogLine("session=secondary_compositor_quit_intercepted slot=" + std::to_string(AccountNumber(i)));
                BeginGracefulSlotClose(i, now_ns);
                continue;
            }
            void* sec_comp = nullptr;
            if (secondary_bootstrap_->PollSecondaryCompositorRunning(i, &sec_comp) &&
                sec_comp != nullptr && session_backend_) {
                const auto obs = session_backend_->InspectCompositorSession(sec_comp);
                if (!obs || !HasUniqueIdentity(i, *obs)) {
                    if (has_phase_timed_out(slot, kCompositorBootTimeoutNs, 3600u)) {
                        LogLine("session=identity_timeout slot=" + std::to_string(AccountNumber(i)));
                        // Compositor was already spawned: route through BeginGracefulSlotClose so
                        // any live transport receives the same disconnect/quarantine protection.
                        BeginGracefulSlotClose(i, now_ns);
                    }
                    continue;
                }
                if (!PublishAccount(i)) {
                    LogLine("session=publish_failed slot=" + std::to_string(AccountNumber(i)));
                    BeginGracefulSlotClose(i, now_ns);
                    continue;
                }
                slot.identity = *obs;
                slot.phase = SlotPhase::CompositorRunning;
                session_backend_->RecordObservedCompositor(*obs);
                LogLine("session=secondary_compositor_running slot=" + std::to_string(AccountNumber(i)) +
                        " session=" + std::to_string(slot.session_key.id.value) +
                        " layers_cloned=" + (snap.layers_cloned ? "1" : "0"));
            } else if (has_phase_timed_out(slot, kCompositorBootTimeoutNs, 3600u)) {
                LogLine("session=secondary_compositor_boot_timeout slot=" + std::to_string(AccountNumber(i)) +
                        " bus=" + (snap.bus_bound ? "1" : "0") +
                        " running=" + (snap.compositor_running ? "1" : "0") +
                        " layers=" + (snap.layers_cloned ? "1" : "0"));
                BeginGracefulSlotClose(i, now_ns);
            }
        } else if ((slot.phase == SlotPhase::CompositorRunning || slot.phase == SlotPhase::SessionObserved) &&
                   secondary_bootstrap_ && session_backend_) {
            const auto snap = secondary_bootstrap_->InspectSlot(i);
            if (snap.quit_intercepted) {
                LogLine("session=secondary_runtime_quit_intercepted slot=" + std::to_string(AccountNumber(i)));
                BeginGracefulSlotClose(i, now_ns);
                continue;
            }
            if (!slot.first_map_logged) {
                const auto first = secondary_bootstrap_->InspectPopulation(i).first_map;
                if (first.observed) {
                    slot.first_map_logged = true;
                    if (world_reader_ && slot.world_binding.IsValid()) {
                        std::uint64_t map_rev = 0u;
                        const std::uint64_t map_id = first.world_after != 0
                            ? static_cast<std::uint64_t>(first.world_after)
                            : static_cast<std::uint64_t>(AccountNumber(i));
                        if (world_reader_->OnMapLoadStarted(slot.world_binding, map_id, &map_rev) ==
                            adapters::worlds::dofus::WorldAdapterStatus::Accepted) {
                            (void)world_reader_->OnMapActivated(slot.world_binding, map_id, map_rev);
                        }
                    }
                    LogLine("projection=first_map_update slot=" + std::to_string(AccountNumber(i)) +
                            " session=" + std::to_string(slot.session_key.id.value) +
                            " owner_context=" + std::to_string(first.owner_context) +
                            " visible=" + std::to_string(first.visible) +
                            " prior_character_entries=" + std::to_string(first.prior_character_entries) +
                            " prior_hud_events=" + std::to_string(first.prior_hud_events) +
                            " prior_draws=" + std::to_string(first.prior_draws) +
                            " world_before=" + std::to_string(first.world_before) +
                            " world_after=" + std::to_string(first.world_after));
                }
            }
            if (slot.phase == SlotPhase::CompositorRunning && snap.compositor_instance != nullptr) {
                const auto disc = session_backend_->DiscoverCompositorSession(snap.compositor_instance);
                if (disc && reinterpret_cast<std::uintptr_t>(disc->compositor) == slot.identity.compositor_handle &&
                    reinterpret_cast<std::uintptr_t>(disc->event_bus) == slot.identity.event_bus_handle &&
                    reinterpret_cast<std::uintptr_t>(disc->registry) == slot.identity.mutable_registry_handle) {
                    session_backend_->RecordDiscoveredSession(*disc);
                    slot.was_session_observed = true;
                    slot.phase = SlotPhase::SessionObserved;
                    LogLine("session=secondary_session_observed slot=" + std::to_string(AccountNumber(i)) +
                            " session=" + std::to_string(slot.session_key.id.value));
                }
            }
        }
    }
    RefreshOccupiedAccountSlots();
}

}  // namespace single_window::experiments::host
