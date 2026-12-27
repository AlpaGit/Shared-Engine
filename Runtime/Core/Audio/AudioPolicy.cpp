#include "Runtime/Core/Audio/AudioPolicy.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace single_window::core::audio {

namespace {

float ClampVolumeScale(float scale) noexcept {
    if (!std::isfinite(scale) || scale <= 0.0f) {
        return 0.0f;
    }
    return scale > 1.0f ? 1.0f : scale;
}

}  // namespace

AudioArbiter::AudioArbiter(sessions::SessionRegistry& registry, IAudioBackend* backend)
    : registry_(&registry), backend_(backend) {
    registry_->AttachCloseParticipant(this);
}

AudioArbiter::~AudioArbiter() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

bool AudioArbiter::IsOnOwnerThread() const noexcept {
    return registry_ != nullptr && registry_->IsOnOwnerThread();
}

AudioControlStatus AudioArbiter::ControlStatus() const noexcept {
    return BackendReady() ? AudioControlStatus::Available : AudioControlStatus::Unavailable;
}

bool AudioArbiter::HasRemainingReadySessions(sessions::SessionKey excluding) const {
    if (registry_ == nullptr || registry_->IsShuttingDown()) {
        return false;
    }
    for (const auto& candidate : registry_->ActiveSessions()) {
        if (candidate != excluding && registry_->IsReady(candidate)) {
            return true;
        }
    }
    return false;
}

void AudioArbiter::StopOwnedInstance(AudioInstanceId id) {
    auto it = instances_.find(id);
    if (it == instances_.end()) {
        return;
    }
    TrackedInstance& inst = it->second;
    if (inst.ownership == AudioOwnership::ClientBorrowed) {
        // Never destroy a client-controlled instance; only detach it cleanly.
        if (inst.state != AudioInstanceState::DetachedBorrowed) {
            if (BackendReady()) {
                backend_->RequestBorrowedTransition(inst.id, false);
            }
            inst.audible = false;
            inst.state = AudioInstanceState::DetachedBorrowed;
            ++balance_.borrowed_detached;
        }
        return;
    }
    if (inst.state == AudioInstanceState::ReleasingAsync ||
        inst.state == AudioInstanceState::Released ||
        inst.state == AudioInstanceState::FailedRelease) {
        return;
    }

    const sessions::ReleaseOutcome outcome = BackendReady()
        ? backend_->StopAndReleaseInstance(inst.id, inst.ownership)
        : sessions::ReleaseOutcome::Failed;

    if (balance_.active_owned > 0u) {
        --balance_.active_owned;
    }
    inst.audible = false;
    if (outcome == sessions::ReleaseOutcome::Completed) {
        inst.state = AudioInstanceState::Released;
        ++balance_.released_owned;
        instances_.erase(it);
    } else if (outcome == sessions::ReleaseOutcome::Pending) {
        inst.state = AudioInstanceState::ReleasingAsync;
        ++balance_.releasing_owned;
    } else {
        inst.state = AudioInstanceState::FailedRelease;
        ++balance_.failed_release_owned;
        if (registry_ != nullptr) {
            const auto owner_opt = inst.owner.IsValid()
                ? std::optional<sessions::SessionKey>(inst.owner)
                : std::nullopt;
            registry_->RecordParticipantRestitutionFailure(owner_opt);
        }
    }
}

void AudioArbiter::StopAllHostOwnedSlots() {
    if (host_music_instance_.has_value()) {
        const AudioInstanceId id = *host_music_instance_;
        host_music_instance_.reset();
        StopOwnedInstance(id);
    }
    if (host_ambience_instance_.has_value()) {
        const AudioInstanceId id = *host_ambience_instance_;
        host_ambience_instance_.reset();
        StopOwnedInstance(id);
    }
}

float AudioArbiter::ComputeEffectiveVolume(
    sessions::SessionKey logical_owner,
    AudioCategory category,
    AudioOwnership ownership) const noexcept {
    if (os_focus_ != focus::OsFocusState::Focused &&
        os_unfocused_policy_ == OsUnfocusedAudioPolicy::Mute) {
        return 0.0f;
    }
    const sessions::SessionKey effective_owner =
        (ownership == AudioOwnership::HostOwned) ? focused_session_ : logical_owner;
    if (!effective_owner.IsValid()) {
        return 0.0f;
    }

    const auto iit = intents_.find(effective_owner);
    if (iit != intents_.end() && iit->second.user_muted) {
        return 0.0f;
    }

    const bool is_focused = (effective_owner == focused_session_);
    if (!is_focused) {
        const BackgroundAudioRule rule =
            (iit != intents_.end()) ? iit->second.background_rule : BackgroundAudioRule::MuteAll;
        const bool allowed =
            (rule == BackgroundAudioRule::Audible) ||
            (rule == BackgroundAudioRule::MusicOnly && category == AudioCategory::Music) ||
            (rule == BackgroundAudioRule::KeepAmbience && category == AudioCategory::Ambience);
        if (!allowed) {
            return 0.0f;
        }
    }

    const float raw_scale = (iit != intents_.end()) ? iit->second.volume_scale : 1.0f;
    return ClampVolumeScale(raw_scale);
}

AudioActionStatus AudioArbiter::ReconcileHostSlot(
    std::optional<AudioInstanceId>& slot,
    AudioCategory category,
    std::optional<AudioTrackId> desired_track,
    float effective_volume) {
    if (!BackendReady()) {
        return AudioActionStatus::UnavailableBackend;
    }

    // If no track is desired (or no focused session), stop any existing host slot.
    if (!desired_track.has_value() || !desired_track->IsValid()) {
        if (slot.has_value()) {
            const AudioInstanceId prev = *slot;
            slot.reset();
            StopOwnedInstance(prev);
        }
        return AudioActionStatus::Applied;
    }

    // Preserve identical HostOwned track across focus switch without stopping or recreating it.
    if (slot.has_value()) {
        auto it = instances_.find(*slot);
        if (it != instances_.end() &&
            it->second.track == *desired_track &&
            (it->second.state == AudioInstanceState::Playing ||
             it->second.state == AudioInstanceState::PausedForOsFocus)) {
            return ApplyInstanceControls(it->second, effective_volume)
                ? AudioActionStatus::PreservedExisting
                : AudioActionStatus::RejectedControl;
        }
        const AudioInstanceId prev = *slot;
        slot.reset();
        StopOwnedInstance(prev);
    }

    const AudioStartResult started = backend_->StartInstance(
        *desired_track,
        category,
        AudioOwnership::HostOwned,
        sessions::SessionKey{});
    if (!started.ok || !started.instance_id.IsValid()) {
        ++balance_.failed_starts;
        return AudioActionStatus::StartFailed;
    }

    TrackedInstance inst{};
    inst.id = started.instance_id;
    inst.track = *desired_track;
    inst.category = category;
    inst.ownership = AudioOwnership::HostOwned;
    inst.owner = {};
    const auto [it, inserted] = instances_.emplace(inst.id, inst);
    if (!inserted) {
        // Backend returned an ID colliding with an existing live instance: keep the existing
        // record intact and fault host restitution accounting so shutdown cannot succeed silently.
        ++balance_.failed_starts;
        ++balance_.duplicate_id_rejections;
        if (registry_ != nullptr) {
            registry_->RecordParticipantRestitutionFailure(std::nullopt);
        }
        return AudioActionStatus::RejectedDuplicateInstance;
    }
    auto& tracked = it->second;
    ++balance_.started_owned;
    ++balance_.active_owned;
    if (!ApplyInstanceControls(tracked, effective_volume, true)) {
        StopOwnedInstance(inst.id);
        return AudioActionStatus::RejectedControl;
    }
    slot = inst.id;
    return AudioActionStatus::Applied;
}

bool AudioArbiter::ApplyInstanceControls(TrackedInstance& inst, float volume, bool initial) {
    const bool audible = volume > 0.0f;
    const bool borrowed = inst.ownership == AudioOwnership::ClientBorrowed;
    if (inst.audible != audible) {
        const bool applied = borrowed
            ? backend_->RequestBorrowedTransition(inst.id, audible)
            : backend_->SetInstanceAudible(inst.id, audible);
        if (!applied) return false;
        inst.audible = audible;
        if (!borrowed) {
            inst.state = audible ? AudioInstanceState::Playing : AudioInstanceState::PausedForOsFocus;
        }
    }
    if (initial || inst.effective_volume != volume) {
        if (!borrowed && !backend_->SetInstanceVolume(inst.id, volume)) return false;
        inst.effective_volume = volume;
    }
    return true;
}

bool AudioArbiter::ReconcileInstanceAudibility(bool include_host) {
    bool applied = true;
    for (auto& [id, inst] : instances_) {
        // With a focused account, ReconcileHostSlot already owns both host channels.
        if (!include_host && inst.ownership == AudioOwnership::HostOwned) continue;
        if (inst.state != AudioInstanceState::Playing &&
            inst.state != AudioInstanceState::PausedForOsFocus) continue;
        const float volume = ComputeEffectiveVolume(inst.owner, inst.category, inst.ownership);
        if (!ApplyInstanceControls(inst, volume)) applied = false;
    }
    return applied;
}

AudioActionStatus AudioArbiter::SetSessionIntent(const SessionAudioIntent& intent) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }
    if (!intent.owner.IsValid() || registry_ == nullptr || !registry_->IsReady(intent.owner)) {
        return AudioActionStatus::RejectedInvalidSession;
    }

    if (backend_ && !backend_->SupportsVolumeScale(ClampVolumeScale(intent.volume_scale))) {
        return AudioActionStatus::RejectedControl;
    }
    intents_[intent.owner] = intent;

    if (!BackendReady()) {
        return AudioActionStatus::UnavailableBackend;
    }

    // Reconcile SessionOwned and ClientBorrowed instances belonging to any session
    // immediately (for example, muting or scaling volume of a background or active session).
    const bool applied = ReconcileInstanceAudibility(false);

    // Pre-focus intent arrival stores desire without disturbing the currently focused host slots.
    if (intent.owner != focused_session_) {
        return applied ? AudioActionStatus::Applied : AudioActionStatus::RejectedControl;
    }

    const float music_vol =
        ComputeEffectiveVolume(intent.owner, AudioCategory::Music, AudioOwnership::HostOwned);
    const float amb_vol =
        ComputeEffectiveVolume(intent.owner, AudioCategory::Ambience, AudioOwnership::HostOwned);
    const auto music_st = ReconcileHostSlot(host_music_instance_, AudioCategory::Music, intent.music, music_vol);
    const auto amb_st =
        ReconcileHostSlot(host_ambience_instance_, AudioCategory::Ambience, intent.ambience, amb_vol);
    if (music_st == AudioActionStatus::StartFailed || amb_st == AudioActionStatus::StartFailed) {
        return AudioActionStatus::StartFailed;
    }
    if (!applied || music_st == AudioActionStatus::RejectedControl || amb_st == AudioActionStatus::RejectedControl) {
        return AudioActionStatus::RejectedControl;
    }
    if (music_st == AudioActionStatus::PreservedExisting && amb_st == AudioActionStatus::PreservedExisting) {
        return AudioActionStatus::PreservedExisting;
    }
    return AudioActionStatus::Applied;
}

AudioActionStatus AudioArbiter::SetOsUnfocusedPolicy(OsUnfocusedAudioPolicy policy) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }
    os_unfocused_policy_ = policy;
    if (!BackendReady()) {
        return AudioActionStatus::UnavailableBackend;
    }
    if (os_focus_ == focus::OsFocusState::Focused) {
        return AudioActionStatus::Applied;
    }
    return ReconcileInstanceAudibility(true) ? AudioActionStatus::Applied : AudioActionStatus::RejectedControl;
}

AudioActionStatus AudioArbiter::ApplyFocusSnapshot(const focus::FocusSnapshot& snapshot) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }

    focused_session_ = snapshot.active_session;
    os_focus_ = snapshot.os_focus;

    if (!BackendReady()) {
        return AudioActionStatus::UnavailableBackend;
    }

    if (!focused_session_.IsValid()) {
        if (!HasRemainingReadySessions({})) {
            StopAllHostOwnedSlots();
        }
        return ReconcileInstanceAudibility(true) ? AudioActionStatus::Applied : AudioActionStatus::RejectedControl;
    }

    const auto iit = intents_.find(focused_session_);
    const std::optional<AudioTrackId> desired_music =
        (iit != intents_.end()) ? iit->second.music : std::nullopt;
    const std::optional<AudioTrackId> desired_ambience =
        (iit != intents_.end()) ? iit->second.ambience : std::nullopt;

    const float music_vol =
        ComputeEffectiveVolume(focused_session_, AudioCategory::Music, AudioOwnership::HostOwned);
    const float amb_vol =
        ComputeEffectiveVolume(focused_session_, AudioCategory::Ambience, AudioOwnership::HostOwned);

    const auto m_st = ReconcileHostSlot(host_music_instance_, AudioCategory::Music, desired_music, music_vol);
    const auto a_st =
        ReconcileHostSlot(host_ambience_instance_, AudioCategory::Ambience, desired_ambience, amb_vol);
    const bool applied = ReconcileInstanceAudibility(false);

    if (m_st == AudioActionStatus::StartFailed || a_st == AudioActionStatus::StartFailed) {
        return AudioActionStatus::StartFailed;
    }
    if (!applied || m_st == AudioActionStatus::RejectedControl || a_st == AudioActionStatus::RejectedControl) {
        return AudioActionStatus::RejectedControl;
    }
    if (m_st == AudioActionStatus::PreservedExisting && a_st == AudioActionStatus::PreservedExisting) {
        return AudioActionStatus::PreservedExisting;
    }
    return AudioActionStatus::Applied;
}

AudioActionStatus AudioArbiter::PlayOneShot(
    sessions::SessionKey owner,
    AudioTrackId track,
    AudioCategory category) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }
    if (!owner.IsValid() || !track.IsValid() || registry_ == nullptr || !registry_->IsReady(owner)) {
        return AudioActionStatus::RejectedInvalidSession;
    }
    if (!BackendReady()) {
        return AudioActionStatus::UnavailableBackend;
    }

    // Suppress background, muted, zero-volume, or OS-unfocused SFX immediately without replay.
    const float effective_volume =
        ComputeEffectiveVolume(owner, category, AudioOwnership::SessionOwned);
    if (effective_volume <= 0.0f) {
        ++balance_.suppressed_background_sfx;
        return AudioActionStatus::SuppressedBackground;
    }

    const AudioStartResult started =
        backend_->StartInstance(track, category, AudioOwnership::SessionOwned, owner);
    if (!started.ok || !started.instance_id.IsValid()) {
        ++balance_.failed_starts;
        return AudioActionStatus::StartFailed;
    }

    TrackedInstance inst{};
    inst.id = started.instance_id;
    inst.track = track;
    inst.category = category;
    inst.ownership = AudioOwnership::SessionOwned;
    inst.owner = owner;
    inst.state = AudioInstanceState::Playing;
    const auto [it, inserted] = instances_.emplace(inst.id, inst);
    if (!inserted) {
        ++balance_.failed_starts;
        ++balance_.duplicate_id_rejections;
        if (registry_ != nullptr) {
            registry_->RecordParticipantRestitutionFailure(owner);
        }
        return AudioActionStatus::RejectedDuplicateInstance;
    }
    auto& tracked = it->second;
    ++balance_.started_owned;
    ++balance_.active_owned;
    if (!ApplyInstanceControls(tracked, effective_volume, true)) {
        StopOwnedInstance(inst.id);
        return AudioActionStatus::RejectedControl;
    }
    return AudioActionStatus::Applied;
}

AudioActionStatus AudioArbiter::EvaluateClientOneShot(
    sessions::SessionKey owner,
    AudioCategory category) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }
    if (!owner.IsValid() || registry_ == nullptr || !registry_->IsReady(owner)) {
        return AudioActionStatus::RejectedInvalidSession;
    }
    if (!BackendReady()) {
        return AudioActionStatus::UnavailableBackend;
    }

    const float effective_volume =
        ComputeEffectiveVolume(owner, category, AudioOwnership::SessionOwned);
    if (effective_volume <= 0.0f) {
        ++balance_.suppressed_background_sfx;
        return AudioActionStatus::SuppressedBackground;
    }
    return AudioActionStatus::Applied;
}

AudioActionStatus AudioArbiter::AttachClientBorrowedTrack(
    sessions::SessionKey owner,
    AudioInstanceId instance_id,
    AudioTrackId track,
    AudioCategory category) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }
    if (!owner.IsValid() || !instance_id.IsValid() || !track.IsValid() ||
        registry_ == nullptr || !registry_->IsReady(owner)) {
        return AudioActionStatus::RejectedInvalidSession;
    }
    if (!BackendReady()) {
        return AudioActionStatus::UnavailableBackend;
    }

    // Verify ID uniqueness BEFORE requesting any provider transition so a borrowed track can
    // never overwrite an owned or already-attached instance.
    if (instances_.find(instance_id) != instances_.end()) {
        ++balance_.duplicate_id_rejections;
        return AudioActionStatus::RejectedDuplicateInstance;
    }

    const float effective_volume =
        ComputeEffectiveVolume(owner, category, AudioOwnership::ClientBorrowed);
    const bool want_audible = (effective_volume > 0.0f);
    if (!backend_->RequestBorrowedTransition(instance_id, want_audible)) {
        return AudioActionStatus::RejectedControl;
    }

    TrackedInstance inst{};
    inst.id = instance_id;
    inst.track = track;
    inst.category = category;
    inst.ownership = AudioOwnership::ClientBorrowed;
    inst.owner = owner;
    inst.state = AudioInstanceState::Playing;
    inst.audible = want_audible;
    inst.effective_volume = effective_volume;

    const auto [it, inserted] = instances_.emplace(instance_id, inst);
    (void)it;
    if (!inserted) {
        ++balance_.duplicate_id_rejections;
        return AudioActionStatus::RejectedDuplicateInstance;
    }
    ++balance_.borrowed_attached;
    return AudioActionStatus::Applied;
}

AudioActionStatus AudioArbiter::ReleaseSessionInstance(AudioInstanceId instance_id) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end() || it->second.ownership != AudioOwnership::SessionOwned) {
        return AudioActionStatus::RejectedUnknownInstance;
    }
    const sessions::SessionKey owner = it->second.owner;
    StopOwnedInstance(instance_id);
    if (registry_ != nullptr && owner.IsValid() && !HasPendingWork(owner)) {
        registry_->NotifyParticipantWorkDrained(owner);
    }
    return AudioActionStatus::Applied;
}

AudioActionStatus AudioArbiter::CompleteInstanceRelease(AudioInstanceId instance_id, bool succeeded) {
    if (!IsOnOwnerThread()) {
        return AudioActionStatus::RejectedWrongThread;
    }
    auto it = instances_.find(instance_id);
    if (it == instances_.end() || it->second.state != AudioInstanceState::ReleasingAsync) {
        return AudioActionStatus::RejectedUnknownInstance;
    }

    const sessions::SessionKey owner = it->second.owner;
    if (balance_.releasing_owned > 0u) {
        --balance_.releasing_owned;
    }
    if (succeeded) {
        it->second.state = AudioInstanceState::Released;
        ++balance_.released_owned;
        instances_.erase(it);
    } else {
        it->second.state = AudioInstanceState::FailedRelease;
        ++balance_.failed_release_owned;
        if (registry_ != nullptr) {
            const auto owner_opt = owner.IsValid()
                ? std::optional<sessions::SessionKey>(owner)
                : std::nullopt;
            registry_->RecordParticipantRestitutionFailure(owner_opt);
        }
    }

    if (registry_ != nullptr && owner.IsValid() && !HasPendingWork(owner)) {
        registry_->NotifyParticipantWorkDrained(owner);
    }
    return AudioActionStatus::Applied;
}

std::optional<SessionAudioIntent> AudioArbiter::IntentOf(sessions::SessionKey key) const noexcept {
    const auto it = intents_.find(key);
    return it == intents_.end() ? std::nullopt : std::optional<SessionAudioIntent>(it->second);
}

std::optional<ActiveSlotInfo> AudioArbiter::ActiveMusic() const noexcept {
    if (!host_music_instance_.has_value()) {
        return std::nullopt;
    }
    const auto it = instances_.find(*host_music_instance_);
    if (it == instances_.end()) {
        return std::nullopt;
    }
    return ActiveSlotInfo{
        it->second.id,
        it->second.track,
        it->second.ownership,
        it->second.state,
        it->second.audible,
        it->second.effective_volume};
}

std::optional<ActiveSlotInfo> AudioArbiter::ActiveAmbience() const noexcept {
    if (!host_ambience_instance_.has_value()) {
        return std::nullopt;
    }
    const auto it = instances_.find(*host_ambience_instance_);
    if (it == instances_.end()) {
        return std::nullopt;
    }
    return ActiveSlotInfo{
        it->second.id,
        it->second.track,
        it->second.ownership,
        it->second.state,
        it->second.audible,
        it->second.effective_volume};
}

std::size_t AudioArbiter::ActiveOwnedInstanceCount() const noexcept {
    return static_cast<std::size_t>(balance_.active_owned);
}

std::size_t AudioArbiter::PendingAsyncReleaseCount() const noexcept {
    return static_cast<std::size_t>(balance_.releasing_owned);
}

void AudioArbiter::OnSessionClosing(sessions::SessionKey key) {
    intents_.erase(key);

    std::vector<AudioInstanceId> session_owned_ids{};
    std::vector<AudioInstanceId> borrowed_ids{};
    for (const auto& [id, inst] : instances_) {
        if (inst.owner != key) {
            continue;
        }
        if (inst.ownership == AudioOwnership::SessionOwned) {
            session_owned_ids.push_back(id);
        } else if (inst.ownership == AudioOwnership::ClientBorrowed) {
            borrowed_ids.push_back(id);
        }
    }

    for (AudioInstanceId id : session_owned_ids) {
        StopOwnedInstance(id);
    }
    for (AudioInstanceId id : borrowed_ids) {
        StopOwnedInstance(id);  // Detaches ClientBorrowed without destroying it.
        instances_.erase(id);
    }

    if (focused_session_ == key) {
        focused_session_ = {};
    }

    // Closing the last account must also stop and release host-owned music and ambience.
    if (!HasRemainingReadySessions(key)) {
        StopAllHostOwnedSlots();
    }
}

void AudioArbiter::OnHostShutdown() {
    intents_.clear();
    focused_session_ = {};

    std::vector<AudioInstanceId> all_ids{};
    all_ids.reserve(instances_.size());
    for (const auto& [id, inst] : instances_) {
        all_ids.push_back(id);
    }
    host_music_instance_.reset();
    host_ambience_instance_.reset();
    for (AudioInstanceId id : all_ids) {
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            continue;
        }
        const bool is_borrowed = (it->second.ownership == AudioOwnership::ClientBorrowed);
        StopOwnedInstance(id);
        if (is_borrowed) {
            instances_.erase(id);
        }
    }
}

bool AudioArbiter::HasPendingWork(sessions::SessionKey key) const noexcept {
    for (const auto& [id, inst] : instances_) {
        if (inst.owner == key &&
            inst.ownership == AudioOwnership::SessionOwned &&
            (inst.state == AudioInstanceState::Playing ||
             inst.state == AudioInstanceState::PausedForOsFocus ||
             inst.state == AudioInstanceState::ReleasingAsync ||
             inst.state == AudioInstanceState::FailedRelease)) {
            return true;
        }
    }
    return false;
}

bool AudioArbiter::HasAnyPendingWork() const noexcept {
    if (!balance_.IsCleanlyDrained()) {
        return true;
    }
    for (const auto& [id, inst] : instances_) {
        if (inst.ownership != AudioOwnership::ClientBorrowed &&
            (inst.state == AudioInstanceState::Playing ||
             inst.state == AudioInstanceState::PausedForOsFocus ||
             inst.state == AudioInstanceState::ReleasingAsync ||
             inst.state == AudioInstanceState::FailedRelease)) {
            return true;
        }
    }
    if (backend_ != nullptr) {
        const auto live_owned = backend_->ObservedLiveOwnedInstanceCount();
        if (live_owned.has_value() && *live_owned > 0u) {
            return true;
        }
    }
    return false;
}

void AudioArbiter::OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept {
    if (registry_ == registry) {
        registry_ = nullptr;
    }
}

}  // namespace single_window::core::audio
