#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodBackend.h"
#include "Runtime/Adapters/Audio/Fmod/AudioMethodDetour.h"
#include "Runtime/Core/Audio/AudioPolicy.h"
#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Tests/Adapters/Require.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

using namespace single_window::adapters::audio::fmod;
using namespace single_window::core::audio;
using namespace single_window::core::focus;
using namespace single_window::core::sessions;

struct FakeManagedObj {
    std::wstring text{};
    int kind = 0;
};

struct FakeFmodEnv {
    static inline FakeFmodEnv* active = nullptr;

    std::vector<std::unique_ptr<FakeManagedObj>> owned{};
    std::unordered_map<std::uintptr_t, void*> handles{};
    std::uintptr_t next_handle = 1u;
    std::size_t live_handles = 0u;

    int sys_obj_class = 1;
    std::int32_t manager_status = 0;
    int init_fallback_calls = 0;
    int release_fallback_calls = 0;
    int event_create_calls = 0;
    int music_create_calls = 0;
    int music_start_calls = 0;
    int music_release_calls = 0;
    int mute_calls = 0;
    bool last_mute = false;
    int volume_calls = 0;
    std::wstring last_volume_bus{};
    float last_volume = -1.0f;
    std::uint64_t next_fmod_music = 100u;
    std::unordered_map<std::uint64_t, std::wstring> live_fmod_musics{};
    std::vector<std::wstring> started_guids{};
    std::vector<std::uint64_t> released_fmod_musics{};
    FakeManagedObj* fake_enumerator = nullptr;
    FakeManagedObj track_obj_0{};
    FakeManagedObj track_obj_1{};

    std::size_t active_slot = 0u;
    bool neutral_host = true;
    AudioArbiter* arbiter = nullptr;

    FakeManagedObj* MakeStr(const std::wstring& s) {
        auto obj = std::make_unique<FakeManagedObj>();
        obj->text = s;
        FakeManagedObj* raw = obj.get();
        owned.push_back(std::move(obj));
        return raw;
    }

    AudioManagerBindings MakeBindings() {
        fake_enumerator = MakeStr(L"empty_enum");
        AudioManagerBindings b{};
        b.system_object_class = &sys_obj_class;
        b.start_automatically_flag = 4u;
        b.string_length = [](void* s) -> std::int32_t {
            auto* o = static_cast<FakeManagedObj*>(s);
            return o ? static_cast<std::int32_t>(o->text.size()) : 0;
        };
        b.string_chars = [](void* s) -> const wchar_t* {
            auto* o = static_cast<FakeManagedObj*>(s);
            return o ? o->text.c_str() : nullptr;
        };
        b.array_new = [](void*, std::uintptr_t) -> void* {
            return FakeFmodEnv::active->MakeStr(L"empty_array");
        };
        b.array_get_enumerator = [](void*, const void*) -> void* {
            return FakeFmodEnv::active->fake_enumerator;
        };
        b.gchandle_new = [](void* obj, bool) -> std::uintptr_t {
            auto* e = FakeFmodEnv::active;
            const std::uintptr_t h = e->next_handle++;
            e->handles[h] = obj;
            ++e->live_handles;
            return h;
        };
        b.gchandle_get_target = [](std::uintptr_t h) -> void* {
            auto* e = FakeFmodEnv::active;
            auto it = e->handles.find(h);
            return it != e->handles.end() ? it->second : nullptr;
        };
        b.gchandle_free = [](std::uintptr_t h) {
            auto* e = FakeFmodEnv::active;
            if (e->handles.erase(h) > 0u) --e->live_handles;
        };
        b.get_status = [](const void*) -> std::int32_t {
            return FakeFmodEnv::active->manager_status;
        };
        b.mute_fn = [](bool m, const void*) -> bool {
            auto* e = FakeFmodEnv::active;
            ++e->mute_calls;
            e->last_mute = m;
            return true;
        };
        b.set_volume_fn = [](void* bus, float vol, const void*) -> bool {
            auto* e = FakeFmodEnv::active;
            ++e->volume_calls;
            e->last_volume_bus = bus ? static_cast<FakeManagedObj*>(bus)->text : L"";
            e->last_volume = vol;
            return true;
        };
        b.try_create_music_public_fn = [](std::int32_t track_index,
                                          const ManagedAudioEventReference* ref,
                                          std::uint16_t flags,
                                          std::uint64_t* out_inst,
                                          const void*) -> bool {
            auto* e = FakeFmodEnv::active;
            REQUIRE((flags & 4u) == 0u);  // StartAutomatically cleared before explicit Start call.
            ++e->music_create_calls;
            const std::uint64_t id =
                static_cast<std::uint64_t>(static_cast<std::uint32_t>(track_index)) |
                (e->next_fmod_music++ << 32u);
            const std::wstring guid = (ref && ref->event_guid)
                ? static_cast<FakeManagedObj*>(ref->event_guid)->text
                : L"";
            e->live_fmod_musics[id] = guid;
            e->started_guids.push_back(guid);
            if (out_inst) *out_inst = id;
            return true;
        };
        b.request_music_start_fn = [](std::uint64_t inst, const void*) -> bool {
            auto* e = FakeFmodEnv::active;
            ++e->music_start_calls;
            return e->live_fmod_musics.find(inst) != e->live_fmod_musics.end();
        };
        b.release_music_fn = [](std::uint64_t inst, const void*) -> bool {
            auto* e = FakeFmodEnv::active;
            ++e->music_release_calls;
            e->released_fmod_musics.push_back(inst);
            return e->live_fmod_musics.erase(inst) > 0u;
        };
        b.resolve_music_track_index = [](void* track_ptr) -> std::int32_t {
            auto* e = FakeFmodEnv::active;
            if (track_ptr == &e->track_obj_0) return 0;
            if (track_ptr == &e->track_obj_1) return 1;
            return -1;
        };
        return b;
    }

    AudioContextCallbacks MakeCallbacks() {
        AudioContextCallbacks cbs{};
        cbs.resolve_active_slot = [](void* ud) -> std::size_t {
            return static_cast<FakeFmodEnv*>(ud)->active_slot;
        };
        cbs.is_neutral_host = [](void* ud) -> bool {
            return static_cast<FakeFmodEnv*>(ud)->neutral_host;
        };
        cbs.get_arbiter = [](void* ud) -> AudioArbiter* {
            return static_cast<FakeFmodEnv*>(ud)->arbiter;
        };
        cbs.user_data = this;
        return cbs;
    }
};

FocusSnapshot MakeFocus(SessionKey active, OsFocusState os, std::uint64_t rev) {
    FocusSnapshot snap{};
    snap.active_session = active;
    snap.os_focus = os;
    snap.revision = FocusRevision{rev};
    snap.interactive_input_allowed = active.IsValid() && os == OsFocusState::Focused;
    return snap;
}

SessionKey OpenReady(SessionRegistry& reg, std::uint64_t tag) {
    const auto open = reg.BeginOpen(OwnerTag{tag});
    REQUIRE(open.Succeeded());
    REQUIRE(reg.Publish(open.key) == TransitionStatus::Applied);
    return open.key;
}

void TestSecondaryInitSharingReleaseGuardAndOneShotSuppression() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;

    SessionRegistry reg(HostIncarnation{1});
    {
        AudioManagerFmodBackend backend(env.MakeBindings());
        AudioArbiter arbiter(reg, &backend);
        env.arbiter = &arbiter;
        backend.SetContextCallbacks(env.MakeCallbacks());

        // Neutral host (slot 0) initializes AudioManager once when status == 0.
        auto init_fallback = [](void*, void*, const void*) -> void* {
            auto* e = FakeFmodEnv::active;
            ++e->init_fallback_calls;
            e->manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;
            return e->MakeStr(L"real_init_enum");
        };
        env.active_slot = 0u;
        void* host_enum = backend.HandleInitialize(nullptr, nullptr, init_fallback, nullptr);
        REQUIRE(host_enum != nullptr && host_enum != env.fake_enumerator);
        REQUIRE(env.init_fallback_calls == 1);
        REQUIRE(backend.IsAvailable());

        // Secondary session calls Initialize while status == 2 -> receives empty enumerator, no throw!
        env.active_slot = 1u;
        void* sec_enum = backend.HandleInitialize(nullptr, nullptr, init_fallback, nullptr);
        REQUIRE(sec_enum == env.fake_enumerator);
        REQUIRE(env.init_fallback_calls == 1);
        REQUIRE(backend.InspectStats().secondary_inits_shared == 1u);

        // Secondary session Release() is blocked; host Release() passes through.
        auto release_fallback = [](const void*) { ++FakeFmodEnv::active->release_fallback_calls; };
        env.active_slot = 1u;
        backend.HandleRelease(release_fallback, nullptr);
        REQUIRE(env.release_fallback_calls == 0);
        REQUIRE(backend.InspectStats().releases_blocked == 1u);
        env.active_slot = 0u;
        backend.HandleRelease(release_fallback, nullptr);
        REQUIRE(env.release_fallback_calls == 1);

        // One-shots: neutral host (slot 0) suppressed; focused slot 1 allowed; background slot 2 suppressed.
        const SessionKey s1 = OpenReady(reg, 1);
        const SessionKey s2 = OpenReady(reg, 2);
        backend.BindSessionSlot(1u, s1);
        backend.BindSessionSlot(2u, s2);
        backend.SetFocusedSlot(1u);
        REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s1, OsFocusState::Focused, 1u)) == AudioActionStatus::Applied);

        auto event_fallback = [](void*, std::uint64_t* out, const void*) -> bool {
            ++FakeFmodEnv::active->event_create_calls;
            if (out) *out = 0xBEEFu;
            return true;
        };
        FakeManagedObj* sfx = env.MakeStr(L"{sfx-click}");
        std::uint64_t ev = 123u;

        env.active_slot = 0u;
        REQUIRE(!backend.HandleTryCreateEventInstance(sfx, &ev, event_fallback, nullptr));
        REQUIRE(ev == 0u);
        REQUIRE(env.event_create_calls == 0);

        env.active_slot = 1u;
        REQUIRE(backend.HandleTryCreateEventInstance(sfx, &ev, event_fallback, nullptr));
        REQUIRE(ev == 0xBEEFu);
        REQUIRE(env.event_create_calls == 1);

        env.active_slot = 2u;
        ev = 999u;
        REQUIRE(!backend.HandleTryCreateEventInstance(sfx, &ev, event_fallback, nullptr));
        REQUIRE(ev == 0u);
        REQUIRE(env.event_create_calls == 1);
        REQUIRE(arbiter.Balance().suppressed_background_sfx == 1u);
        REQUIRE(backend.InspectStats().one_shots_allowed == 1u);
        REQUIRE(backend.InspectStats().one_shots_suppressed == 2u);

        REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(1u);
        REQUIRE(reg.Close(s2) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(2u);
        REQUIRE(arbiter.Balance().IsBalanced());
    }
    REQUIRE(env.live_handles == 0u);
}

void TestUnsupportedControlsAndFailedStart() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;
    SessionRegistry reg(HostIncarnation{31});
    {
        auto bindings = env.MakeBindings();
        bindings.request_music_start_fn = [](std::uint64_t, const void*) { return false; };
        AudioManagerFmodBackend backend(bindings);
        AudioArbiter arbiter(reg, &backend);
        env.arbiter = &arbiter;
        backend.SetContextCallbacks(env.MakeCallbacks());
        const auto key = OpenReady(reg, 1);
        backend.BindSessionSlot(1u, key);
        backend.SetFocusedSlot(1u);
        const AudioInstanceId missing{999};
        REQUIRE(!backend.SetInstanceVolume(missing, 1.0f));
        REQUIRE(!backend.RequestBorrowedTransition(missing, true));
        REQUIRE(arbiter.AttachClientBorrowedTrack(key, missing, AudioTrackId{2}, AudioCategory::Music)
                != AudioActionStatus::Applied);
        REQUIRE(arbiter.Balance().borrowed_attached == 0u);
        SessionAudioIntent intent{};
        intent.owner = key;
        intent.volume_scale = 0.5f;
        REQUIRE(arbiter.SetSessionIntent(intent) != AudioActionStatus::Applied);
        REQUIRE(!arbiter.IntentOf(key) || arbiter.IntentOf(key)->volume_scale != 0.5f);

        env.active_slot = 1u;
        ManagedAudioEventReference ref{env.MakeStr(L"{failed-start}"), nullptr, nullptr};
        std::uint64_t instance = 0;
        REQUIRE(backend.HandleTryCreateMusicInstance(0, &env.track_obj_0, &ref, 4u, &instance, nullptr, nullptr));
        REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(key, OsFocusState::Focused, 1u)) == AudioActionStatus::StartFailed);
        REQUIRE(!arbiter.ActiveMusic());
        REQUIRE(env.live_fmod_musics.empty());
        REQUIRE(env.music_release_calls == 1);
        REQUIRE(arbiter.Balance().failed_starts == 1u);
        REQUIRE(reg.Close(key) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(1u);
    }
    REQUIRE(env.live_handles == 0u);
}

void TestMuteFailureCanBeRetried() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;
    auto bindings = env.MakeBindings();
    bindings.start_automatically_flag = 0u;
    REQUIRE(!bindings.CoreBindingsComplete());
    bindings = env.MakeBindings();
    bindings.mute_fn = [](bool mute, const void*) {
        return !mute || ++FakeFmodEnv::active->mute_calls > 1;
    };
    SessionRegistry reg(HostIncarnation{32});
    AudioManagerFmodBackend backend(bindings);
    AudioArbiter arbiter(reg, &backend);
    env.arbiter = &arbiter;
    backend.SetContextCallbacks(env.MakeCallbacks());
    const auto key = OpenReady(reg, 1);
    backend.BindSessionSlot(1u, key);
    backend.SetFocusedSlot(1u);
    env.active_slot = 1u;
    ManagedAudioEventReference ref{env.MakeStr(L"{retry-mute}"), nullptr, nullptr};
    std::uint64_t instance = 0;
    REQUIRE(backend.HandleTryCreateMusicInstance(0, &env.track_obj_0, &ref, 4u, &instance, nullptr, nullptr));
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(key, OsFocusState::Focused, 1u)) == AudioActionStatus::Applied);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(key, OsFocusState::Unfocused, 2u)) ==
            AudioActionStatus::RejectedControl);
    REQUIRE(arbiter.ActiveMusic() && arbiter.ActiveMusic()->audible);
    REQUIRE(env.mute_calls == 1);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(key, OsFocusState::Unfocused, 3u)) ==
            AudioActionStatus::Applied);
    REQUIRE(arbiter.ActiveMusic() && !arbiter.ActiveMusic()->audible);
    REQUIRE(env.mute_calls == 2);
    REQUIRE(reg.Close(key) == CloseStatus::ClosedPhysically);
    backend.UnbindSessionSlot(1u);
}

void TestMusicAmbienceArbitrationMixerReplayAnd20CycleEndurance() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;

    SessionRegistry reg(HostIncarnation{2});
    {
        AudioManagerFmodBackend backend(env.MakeBindings());
        AudioArbiter arbiter(reg, &backend);
        env.arbiter = &arbiter;
        backend.SetContextCallbacks(env.MakeCallbacks());

        FakeManagedObj* music_astrub = env.MakeStr(L"{music-astrub}");
        FakeManagedObj* music_bonta = env.MakeStr(L"{music-bonta}");
        FakeManagedObj* amb_city = env.MakeStr(L"{amb-city}");
        FakeManagedObj* amb_forest = env.MakeStr(L"{amb-forest}");
        FakeManagedObj* bus_master = env.MakeStr(L"{bus-master}");

        // Pre-registration intent on Slot 1 during CompositorBooting is preserved and flushed on BindSessionSlot.
        env.active_slot = 1u;
        ManagedAudioEventReference ref_astrub{music_astrub, nullptr, nullptr};
        std::uint64_t syn1_music = 0u;
        REQUIRE(backend.HandleTryCreateMusicInstance(0, &env.track_obj_0, &ref_astrub, 4u, &syn1_music, nullptr, nullptr));
        REQUIRE(syn1_music != 0u);
        REQUIRE(env.music_create_calls == 0);  // Not yet published or focused.

        const SessionKey s1 = OpenReady(reg, 1);
        const SessionKey s2 = OpenReady(reg, 2);
        backend.BindSessionSlot(1u, s1);
        backend.BindSessionSlot(2u, s2);

        // Focus Slot 1 -> Astrub music starts via AudioArbiter -> FMOD!
        backend.SetFocusedSlot(1u);
        REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s1, OsFocusState::Focused, 1u)) == AudioActionStatus::Applied);
        REQUIRE(env.music_create_calls == 1);
        REQUIRE(env.music_start_calls == 1);
        REQUIRE(env.live_fmod_musics.size() == 1u);
        REQUIRE(env.started_guids.back() == L"{music-astrub}");

        // Slot 1 also sets ambience (without StartAutomatically -> started explicitly via RequestMusicInstanceStart).
        ManagedAudioEventReference ref_city{amb_city, nullptr, nullptr};
        std::uint64_t syn1_amb = 0u;
        REQUIRE(backend.HandleTryCreateMusicInstance(1, &env.track_obj_1, &ref_city, 0u, &syn1_amb, nullptr, nullptr));
        REQUIRE(env.music_create_calls == 1);  // Not started yet!
        REQUIRE(backend.HandleRequestMusicInstanceStart(syn1_amb, nullptr, nullptr));
        REQUIRE(env.music_create_calls == 2);
        REQUIRE(env.live_fmod_musics.size() == 2u);

        // Background Slot 2 requests SAME music + SAME ambience -> ZERO FMOD churn!
        env.active_slot = 2u;
        std::uint64_t syn2_music = 0u;
        std::uint64_t syn2_amb = 0u;
        REQUIRE(backend.HandleTryCreateMusicInstance(0, &env.track_obj_0, &ref_astrub, 4u, &syn2_music, nullptr, nullptr));
        REQUIRE(backend.HandleTryCreateMusicInstance(1, &env.track_obj_1, &ref_city, 4u, &syn2_amb, nullptr, nullptr));
        REQUIRE(env.music_create_calls == 2);
        REQUIRE(env.music_release_calls == 0);

        // Switch focus to Slot 2 -> SAME music & ambience -> PreservedExisting, ZERO restart!
        backend.SetFocusedSlot(2u);
        REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s2, OsFocusState::Focused, 2u)) == AudioActionStatus::PreservedExisting);
        REQUIRE(env.music_create_calls == 2);
        REQUIRE(env.music_release_calls == 0);

        // Slot 2 (focused) moves to Bonta + Forest -> stops Astrub/City, starts Bonta/Forest!
        ManagedAudioEventReference ref_bonta{music_bonta, nullptr, nullptr};
        ManagedAudioEventReference ref_forest{amb_forest, nullptr, nullptr};
        std::uint64_t syn2_bonta = 0u;
        std::uint64_t syn2_forest = 0u;
        REQUIRE(backend.HandleTryCreateMusicInstance(0, &env.track_obj_0, &ref_bonta, 4u, &syn2_bonta, nullptr, nullptr));
        REQUIRE(backend.HandleTryCreateMusicInstance(1, &env.track_obj_1, &ref_forest, 4u, &syn2_forest, nullptr, nullptr));
        REQUIRE(env.live_fmod_musics.size() == 2u);
        REQUIRE(env.music_release_calls == 2);

        // Per-session volume & mute gating + focus replay.
        env.active_slot = 2u;  // Focused
        REQUIRE(backend.HandleSetVolume(bus_master, 0.8f, env.MakeBindings().set_volume_fn, nullptr));
        REQUIRE(backend.HandleMute(false, env.MakeBindings().mute_fn, nullptr));
        REQUIRE(env.volume_calls == 1);
        REQUIRE(env.last_volume == 0.8f);

        env.active_slot = 1u;  // Background -> cached, NOT applied to FMOD yet!
        REQUIRE(backend.HandleSetVolume(bus_master, 0.25f, env.MakeBindings().set_volume_fn, nullptr));
        REQUIRE(backend.HandleMute(true, env.MakeBindings().mute_fn, nullptr));
        REQUIRE(env.volume_calls == 1);
        REQUIRE(env.mute_calls == 1);
        REQUIRE(backend.InspectStats().volume_calls_suppressed == 1u);
        REQUIRE(backend.InspectStats().mute_calls_suppressed == 1u);

        // Switch focus back to Slot 1 -> replays Slot 1's mixer (0.25, muted=true) AND switches music/ambience!
        backend.SetFocusedSlot(1u);
        REQUIRE(env.volume_calls == 2);
        REQUIRE(env.last_volume == 0.25f);
        REQUIRE(env.last_mute == true);
        REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s1, OsFocusState::Focused, 3u)) == AudioActionStatus::Applied);
        REQUIRE(env.live_fmod_musics.size() == 2u);

        // PerSession mute scope keeps divergent preferences across A and B,
        // while backend mute failure is reported explicitly via mute_calls_failed.
        backend.SetMuteScope(AudioMuteScope::PerSession);
        env.active_slot = 1u;
        REQUIRE(backend.HandleMute(true, env.MakeBindings().mute_fn, nullptr));
        // Switching to Slot 2 MUST replay Slot 2's own unmuted preference (false), NOT Slot 1's mute!
        backend.SetFocusedSlot(2u);
        REQUIRE(env.last_mute == false);
        // Backend failure on Mute is surfaced and counted.
        env.active_slot = 2u;
        REQUIRE(!backend.HandleMute(true, [](bool, const void*) { return false; }, nullptr));
        REQUIRE(backend.InspectStats().mute_calls_failed == 1u);
        // Restore GlobalHost scope and clean unmuted state for subsequent checks.
        backend.SetMuteScope(AudioMuteScope::GlobalHost);
        REQUIRE(backend.HandleMute(false, env.MakeBindings().mute_fn, nullptr));
        backend.SetFocusedSlot(1u);

        // Background Slot 2 calling ReleaseAllMusics(track 0) clears ONLY Slot 2's music, never Slot 1's!
        env.active_slot = 2u;
        const int releases_before = env.music_release_calls;
        backend.HandleReleaseAllMusics(&env.track_obj_0, nullptr, nullptr);
        REQUIRE(env.music_release_calls == releases_before);
        REQUIRE(arbiter.IntentOf(s2).has_value() && !arbiter.IntentOf(s2)->music.has_value());
        REQUIRE(arbiter.IntentOf(s2)->ambience.has_value());

        // Restore Slot 2 music, then run 20 focus-switch cycles checking exact balance & zero leaks.
        REQUIRE(backend.HandleTryCreateMusicInstance(0, &env.track_obj_0, &ref_bonta, 4u, &syn2_bonta, nullptr, nullptr));
        std::uint64_t rev = 10u;
        for (int i = 0; i < 20; ++i) {
            const std::size_t target_slot = (i % 2 == 0) ? 2u : 1u;
            const SessionKey target_key = (target_slot == 2u) ? s2 : s1;
            backend.SetFocusedSlot(target_slot);
            REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(target_key, OsFocusState::Focused, rev++)) ==
                    AudioActionStatus::Applied);
            REQUIRE(env.live_fmod_musics.size() == 2u);
        }

        // Close both sessions -> last close stops all host-owned FMOD tracks!
        REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(1u);
        REQUIRE(reg.Close(s2) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(2u);
        REQUIRE(env.live_fmod_musics.empty());
        REQUIRE(arbiter.Balance().IsBalanced());
    }
    REQUIRE(env.live_handles == 0u);
}

void TestManagedExceptionPropagationThroughAudioDetours() {
    struct FakeIl2CppException {
        int code = 7;
    };

    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;

    AudioManagerFmodBackend backend(env.MakeBindings());
    backend.SetContextCallbacks(env.MakeCallbacks());
    env.neutral_host = false;
    env.active_slot = 0u;

    bool caught = false;
    try {
        std::uint64_t ev = 0u;
        (void)backend.HandleTryCreateEventInstance(
            env.MakeStr(L"{sfx}"),
            &ev,
            [](void*, std::uint64_t*, const void*) -> bool { throw FakeIl2CppException{11}; },
            nullptr);
    } catch (const FakeIl2CppException& e) {
        caught = (e.code == 11);
    }
    REQUIRE(caught);

    caught = false;
    try {
        (void)backend.HandleSetVolume(
            env.MakeStr(L"{bus}"),
            0.5f,
            [](void*, float, const void*) -> bool { throw FakeIl2CppException{12}; },
            nullptr);
    } catch (const FakeIl2CppException& e) {
        caught = (e.code == 12);
    }
    REQUIRE(caught);
}

void TestDeferredPostLateUpdateStartMusicNotBlockedInNeutralHost() {
    struct FakeIl2CppException {
        int code = 19;
    };

    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;
    env.neutral_host = true;

    SessionRegistry reg(HostIncarnation{3});
    AudioManagerFmodBackend backend(env.MakeBindings());
    AudioArbiter arbiter(reg, &backend);
    env.arbiter = &arbiter;
    backend.SetContextCallbacks(env.MakeCallbacks());

    const SessionKey s1 = OpenReady(reg, 1);
    backend.BindSessionSlot(1u, s1);
    backend.SetFocusedSlot(1u);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s1, OsFocusState::Focused, 1u)) == AudioActionStatus::Applied);

    static AudioManagerFmodBackend* s_backend = nullptr;
    static FakeManagedObj* s_music_guid = nullptr;
    s_backend = &backend;
    s_music_guid = env.MakeStr(L"{music-incarnam}");

    auto event_fallback = [](void*, std::uint64_t* out, const void*) -> bool {
        ++FakeFmodEnv::active->event_create_calls;
        if (out) *out = 0xCAFEu;
        return true;
    };

    // Outside UpdateMusicTrack, neutral host (slot 0) event creation is still suppressed.
    env.active_slot = 0u;
    std::uint64_t ev = 1u;
    REQUIRE(!backend.HandleTryCreateEventInstance(s_music_guid, &ev, event_fallback, nullptr));
    REQUIRE(ev == 0u);
    REQUIRE(env.event_create_calls == 0);

    // Inside PostLateUpdate -> UpdateMusicTrack (still slot 0!), StartMusic -> TryCreateEventInstance
    // must pass through to FMOD so host-owned music and ambience actually start.
    backend.HandleUpdateMusicTrack(
        &env.track_obj_0,
        [](void*, const void*) {
            std::uint64_t inner_ev = 0u;
            auto inner_fallback = [](void*, std::uint64_t* out, const void*) -> bool {
                ++FakeFmodEnv::active->event_create_calls;
                if (out) *out = 0xCAFEu;
                return true;
            };
            REQUIRE(s_backend->HandleTryCreateEventInstance(s_music_guid, &inner_ev, inner_fallback, nullptr));
            REQUIRE(inner_ev == 0xCAFEu);
        },
        nullptr);
    REQUIRE(env.event_create_calls == 1);
    REQUIRE(backend.InspectStats().music_track_updates == 1u);

    // Exception unwind inside UpdateMusicTrack must restore internal_playback_depth_ cleanly.
    bool caught = false;
    try {
        backend.HandleUpdateMusicTrack(
            &env.track_obj_0,
            [](void*, const void*) { throw FakeIl2CppException{19}; },
            nullptr);
    } catch (const FakeIl2CppException& e) {
        caught = (e.code == 19);
    }
    REQUIRE(caught);

    // After unwind, neutral host (slot 0) event creation is blocked again.
    ev = 1u;
    REQUIRE(!backend.HandleTryCreateEventInstance(s_music_guid, &ev, event_fallback, nullptr));
    REQUIRE(ev == 0u);
    REQUIRE(env.event_create_calls == 1);

    REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
    backend.UnbindSessionSlot(1u);
}

void TestFocusedUserVolumeEnablePropagatesOverStaleBackgroundBootVolume() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;
    env.neutral_host = true;

    SessionRegistry reg(HostIncarnation{4});
    AudioManagerFmodBackend backend(env.MakeBindings());
    AudioArbiter arbiter(reg, &backend);
    env.arbiter = &arbiter;
    backend.SetContextCallbacks(env.MakeCallbacks());

    const SessionKey s1 = OpenReady(reg, 1);
    const SessionKey s2 = OpenReady(reg, 2);
    backend.BindSessionSlot(1u, s1);
    backend.BindSessionSlot(2u, s2);
    backend.SetFocusedSlot(1u);

    FakeManagedObj* bus_master = env.MakeStr(L"{bus-master}");
    auto vol_fn = env.MakeBindings().set_volume_fn;

    // Both sessions boot while sound is muted (volume == 0.0f).
    env.active_slot = 1u;
    REQUIRE(backend.HandleSetVolume(bus_master, 0.0f, vol_fn, nullptr));
    REQUIRE(env.last_volume == 0.0f);

    env.active_slot = 2u;
    REQUIRE(backend.HandleSetVolume(bus_master, 0.0f, vol_fn, nullptr));
    REQUIRE(backend.InspectStats().volume_calls_suppressed_bg == 1u);

    // User enables sound on focused Slot 1 (volume == 0.8f).
    env.active_slot = 1u;
    REQUIRE(backend.HandleSetVolume(bus_master, 0.8f, vol_fn, nullptr));
    REQUIRE(env.last_volume == 0.8f);
    REQUIRE(backend.InspectStats().volume_calls_applied == 2u);

    // Switching focus to Slot 2 must NOT revert FMOD back to Slot 2's stale boot-time 0.0f.
    backend.SetFocusedSlot(2u);
    REQUIRE(env.last_volume == 0.8f);

    REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
    backend.UnbindSessionSlot(1u);
    REQUIRE(reg.Close(s2) == CloseStatus::ClosedPhysically);
    backend.UnbindSessionSlot(2u);
}

void TestLegacyMultiWindowSnapshotsSuppressedWhileNormalSnapshotsAllowed() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;
    env.neutral_host = true;

    struct SnapDouble {
        bool is_snapshot = false;
        bool strings_bank_loaded = false;
        int bank_loads = 0;
        std::wstring loaded_bank_path{};
        FakeManagedObj* path = nullptr;
        FakeManagedObj* streaming_root = nullptr;
        int released = 0;
    };
    static SnapDouble* s_snap = nullptr;
    SnapDouble snap{};
    snap.streaming_root = env.MakeStr(L"C:/Dofus/Dofus_Data/StreamingAssets");
    s_snap = &snap;

    AudioManagerBindings b = env.MakeBindings();
    b.string_new_utf16 = [](const std::uint16_t* text, std::int32_t len) -> void* {
        std::wstring ws;
        ws.reserve(static_cast<std::size_t>(len));
        for (std::int32_t i = 0; i < len; ++i) ws.push_back(static_cast<wchar_t>(text[i]));
        return FakeFmodEnv::active->MakeStr(ws);
    };
    b.release_event_instance_fn = [](std::uint64_t, const void*) { ++s_snap->released; };
    b.event_instance_get_desc_fn = [](std::uint64_t* inst, std::uint64_t* out_desc, const void*) -> std::int32_t {
        if (!inst || *inst == 0u || !out_desc) return 1;
        *out_desc = 0xD35Cu;
        return 0;
    };
    b.event_instance_get_system_fn = [](std::uint64_t* inst, std::uint64_t* out_sys, const void*) -> std::int32_t {
        if (!inst || *inst == 0u || !out_sys) return 1;
        *out_sys = 0x5757u;
        return 0;
    };
    b.app_get_streaming_assets_path_fn = [](const void*) -> void* { return s_snap->streaming_root; };
    b.studio_system_load_bank_file_fn = [](std::uint64_t* sys, void* path_str, std::uint32_t flags,
                                           std::uint64_t* out_bank, const void*) -> std::int32_t {
        if (!sys || *sys == 0u || !path_str || flags != 0u || !out_bank) return 1;
        s_snap->loaded_bank_path = static_cast<FakeManagedObj*>(path_str)->text;
        s_snap->strings_bank_loaded = true;
        ++s_snap->bank_loads;
        *out_bank = 0xBA01u;
        return 0;
    };
    b.event_desc_is_snapshot_fn = [](std::uint64_t* desc, bool* out_snap, const void*) -> std::int32_t {
        if (!desc || *desc == 0u || !out_snap) return 1;
        *out_snap = s_snap->is_snapshot;
        return 0;
    };
    b.event_desc_get_path_fn = [](std::uint64_t* desc, void** out_str, const void*) -> std::int32_t {
        if (!desc || *desc == 0u || !out_str) return 1;
        if (!s_snap->strings_bank_loaded) {
            *out_str = nullptr;
            return 74;  // FMOD_ERR_EVENT_NOTFOUND before Master.strings.bank is loaded.
        }
        *out_str = s_snap->path;
        return 0;
    };

    SessionRegistry reg(HostIncarnation{5});
    AudioManagerFmodBackend backend(b);
    AudioArbiter arbiter(reg, &backend);
    env.arbiter = &arbiter;
    backend.SetContextCallbacks(env.MakeCallbacks());

    const SessionKey s1 = OpenReady(reg, 1);
    backend.BindSessionSlot(1u, s1);
    backend.SetFocusedSlot(1u);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s1, OsFocusState::Focused, 1u)) == AudioActionStatus::Applied);
    env.active_slot = 1u;

    auto event_fallback = [](void*, std::uint64_t* out, const void*) -> bool {
        if (out) *out = 0x5A01u;
        return true;
    };
    FakeManagedObj* guid = env.MakeStr(L"{any-guid}");
    std::uint64_t ev = 0u;

    // Legacy multi-window IsNotMaster snapshot must be suppressed and released immediately.
    snap.is_snapshot = true;
    snap.path = env.MakeStr(L"snapshot:/Technical RolePlay/IsNotMaster");
    REQUIRE(!backend.HandleTryCreateEventInstance(guid, &ev, event_fallback, nullptr));
    REQUIRE(ev == 0u);
    REQUIRE(snap.released == 1);
    REQUIRE(backend.InspectStats().multi_window_snapshots_suppressed == 1u);
    REQUIRE(backend.InspectStats().one_shots_allowed == 0u);

    // Legacy multi-window HasNotFocus snapshot must be suppressed and released immediately.
    snap.is_snapshot = true;
    snap.path = env.MakeStr(L"snapshot:/Technical RolePlay/HasNotFocus");
    REQUIRE(!backend.HandleTryCreateEventInstance(guid, &ev, event_fallback, nullptr));
    REQUIRE(ev == 0u);
    REQUIRE(snap.released == 2);
    REQUIRE(backend.InspectStats().multi_window_snapshots_suppressed == 2u);
    REQUIRE(backend.InspectStats().one_shots_allowed == 0u);

    // Legitimate gameplay reverb snapshot must pass through and be tracked as continuous/snapshot.
    snap.is_snapshot = true;
    snap.path = env.MakeStr(L"snapshot:/Amb_Reverb/Reverb_Interieur");
    REQUIRE(backend.HandleTryCreateEventInstance(guid, &ev, event_fallback, nullptr));
    REQUIRE(ev == 0x5A01u);
    REQUIRE(snap.released == 2);
    REQUIRE(backend.InspectStats().continuous_events_tracked == 1u);
    REQUIRE(backend.InspectStats().one_shots_allowed == 0u);

    // Regular non-snapshot SFX must pass through untouched.
    snap.is_snapshot = false;
    snap.path = env.MakeStr(L"event:/UI/Click");
    REQUIRE(backend.HandleTryCreateEventInstance(guid, &ev, event_fallback, nullptr));
    REQUIRE(ev == 0x5A01u);
    REQUIRE(backend.InspectStats().one_shots_allowed == 1u);

    const std::string diag = backend.FormatLiveDiagnostics();
    REQUIRE(snap.bank_loads == 1);
    REQUIRE(snap.loaded_bank_path == L"C:/Dofus/Dofus_Data/StreamingAssets/Content/Audio/Banks/Desktop/Master.strings.bank");
    REQUIRE(diag.find("str_bank=1:0") != std::string::npos);
    REQUIRE(diag.find("IsNotMaster(blocked)") != std::string::npos);
    REQUIRE(diag.find("HasNotFocus(blocked)") != std::string::npos);
    REQUIRE(diag.find("Reverb_Interieur(ok)") != std::string::npos);

    REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
    backend.UnbindSessionSlot(1u);
}

void TestFocusedSlotAudioListenerFollowsActiveCamera() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;

    struct FakeCam {
        int id = 0;
        bool has_provider = false;
        bool provider_enabled = false;
    };
    struct ListenerDouble {
        std::unordered_map<void*, FakeCam*> go_to_cam{};
        std::unordered_map<void*, FakeCam*> prov_to_cam{};
        void* last_updated_provider = nullptr;
        int update_calls = 0;
        int add_calls = 0;
    };
    static ListenerDouble* s_ld = nullptr;
    ListenerDouble ld{};
    s_ld = &ld;

    FakeCam cam0{0, true, true};   // Neutral host already had a listener provider on its primary camera.
    FakeCam cam1{1, false, false}; // Secondary camera 1 starts without a listener provider.
    FakeCam cam2{2, false, false}; // Secondary camera 2 starts without a listener provider.
    int go0 = 10, go1 = 11, go2 = 12;
    int prov0 = 20, prov1 = 21, prov2 = 22;
    ld.go_to_cam[&go0] = &cam0;
    ld.go_to_cam[&go1] = &cam1;
    ld.go_to_cam[&go2] = &cam2;
    ld.prov_to_cam[&prov0] = &cam0;
    ld.prov_to_cam[&prov1] = &cam1;
    ld.prov_to_cam[&prov2] = &cam2;
    int fake_type = 99;

    AudioManagerBindings b = env.MakeBindings();
    b.listener_provider_type_obj = &fake_type;
    b.component_get_game_object_fn = [](void* comp, const void*) -> void* {
        auto* c = static_cast<FakeCam*>(comp);
        if (c->id == 0) return s_ld->go_to_cam.begin()->first;  // unused below, use explicit map
        return nullptr;
    };
    // Map FakeCam* -> exact go pointer cleanly via struct fields.
    struct CamBundle {
        FakeCam* cam;
        int* go;
        int* prov;
    };
    static std::array<CamBundle, 3> s_bundles{};
    s_bundles = {{{&cam0, &go0, &prov0}, {&cam1, &go1, &prov1}, {&cam2, &go2, &prov2}}};

    b.component_get_game_object_fn = [](void* comp, const void*) -> void* {
        for (const auto& cb : s_bundles) {
            if (cb.cam == comp) return cb.go;
        }
        return nullptr;
    };
    b.game_object_get_component_fn = [](void* go, void*, const void*) -> void* {
        for (const auto& cb : s_bundles) {
            if (cb.go == go) return cb.cam->has_provider ? cb.prov : nullptr;
        }
        return nullptr;
    };
    b.game_object_add_component_fn = [](void* go, void*, const void*) -> void* {
        for (const auto& cb : s_bundles) {
            if (cb.go == go) {
                cb.cam->has_provider = true;
                cb.cam->provider_enabled = true;
                ++s_ld->add_calls;
                return cb.prov;
            }
        }
        return nullptr;
    };
    b.behaviour_set_enabled_fn = [](void* beh, bool enabled, const void*) {
        auto it = s_ld->prov_to_cam.find(beh);
        if (it != s_ld->prov_to_cam.end()) {
            it->second->provider_enabled = enabled;
        }
    };
    b.update_listener_provider_fn = [](void* prov, const void*) {
        s_ld->last_updated_provider = prov;
        ++s_ld->update_calls;
    };

    {
        AudioManagerFmodBackend backend(b);
        const std::uintptr_t h0 = b.gchandle_new(&cam0, false);
        const std::uintptr_t h1 = b.gchandle_new(&cam1, false);
        const std::uintptr_t h2 = b.gchandle_new(&cam2, false);

        backend.BindSlotCameraHandle(0u, h0);
        backend.BindSlotCameraHandle(1u, h1);
        backend.BindSlotCameraHandle(2u, h2);
        REQUIRE(ld.add_calls == 2);  // Added to cam1 and cam2; reused existing on cam0.

        // Focus Slot 1 -> only Slot 1's listener provider is enabled and pushed to FMOD.
        backend.SetFocusedSlot(1u);
        REQUIRE(!cam0.provider_enabled);
        REQUIRE(cam1.provider_enabled);
        REQUIRE(!cam2.provider_enabled);
        REQUIRE(ld.last_updated_provider == &prov1);

        // Switch focus to Slot 2 -> disables Slot 1, enables Slot 2, updates FMOD.
        backend.SetFocusedSlot(2u);
        REQUIRE(!cam0.provider_enabled);
        REQUIRE(!cam1.provider_enabled);
        REQUIRE(cam2.provider_enabled);
        REQUIRE(ld.last_updated_provider == &prov2);
        REQUIRE(backend.InspectStats().listener_switches >= 2u);

        backend.UnbindSessionSlot(1u);
        backend.UnbindSessionSlot(2u);
        REQUIRE(!cam2.provider_enabled);

        b.gchandle_free(h0);
        b.gchandle_free(h1);
        b.gchandle_free(h2);
    }
    REQUIRE(env.live_handles == 0u);
}

void TestIgnoreTransitionParameterFlagAndContinuousEventsAndParametersIsolation() {
    FakeFmodEnv env;
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;
    env.neutral_host = true;

    struct OverhaulDouble {
        std::uint16_t last_music_flags = 0u;
        bool next_is_snapshot = false;
        bool next_is_oneshot = true;
        std::unordered_map<std::uint64_t, bool> paused_state{};
        std::unordered_map<std::uint64_t, std::int32_t> stopped_mode{};
        int released_events = 0;
        std::unordered_map<std::wstring, float> fmod_global_str_params{};
        std::unordered_map<std::uint64_t, float> fmod_global_id_params{};
        std::unordered_map<std::wstring, float> fmod_track_str_params{};
        std::unordered_map<std::uint64_t, float> fmod_track_id_params{};
    };
    static OverhaulDouble* s_od = nullptr;
    OverhaulDouble od{};
    s_od = &od;

    AudioManagerBindings b = env.MakeBindings();
    b.ignore_transition_parameter_flag = 0x20u;
    b.try_create_music_public_fn = [](std::int32_t track_index,
                                      const ManagedAudioEventReference* ref,
                                      std::uint16_t flags,
                                      std::uint64_t* out_inst,
                                      const void*) -> bool {
        auto* e = FakeFmodEnv::active;
        s_od->last_music_flags = flags;
        REQUIRE((flags & 4u) == 0u);
        REQUIRE((flags & 0x20u) != 0u);  // IgnoreTransitionParameter must be set so StopMusic stops FMOD.
        ++e->music_create_calls;
        const std::uint64_t id =
            static_cast<std::uint64_t>(static_cast<std::uint32_t>(track_index)) |
            (e->next_fmod_music++ << 32u);
        const std::wstring guid = (ref && ref->event_guid)
            ? static_cast<FakeManagedObj*>(ref->event_guid)->text
            : L"";
        e->live_fmod_musics[id] = guid;
        if (out_inst) *out_inst = id;
        return true;
    };
    b.release_event_instance_fn = [](std::uint64_t, const void*) { ++s_od->released_events; };
    b.event_instance_get_desc_fn = [](std::uint64_t* inst, std::uint64_t* out_desc, const void*) -> std::int32_t {
        if (!inst || *inst == 0u || !out_desc) return 1;
        *out_desc = 0xD001u;
        return 0;
    };
    b.event_desc_is_snapshot_fn = [](std::uint64_t*, bool* out_snap, const void*) -> std::int32_t {
        if (!out_snap) return 1;
        *out_snap = s_od->next_is_snapshot;
        return 0;
    };
    b.event_desc_is_oneshot_fn = [](std::uint64_t*, bool* out_oneshot, const void*) -> std::int32_t {
        if (!out_oneshot) return 1;
        *out_oneshot = s_od->next_is_oneshot;
        return 0;
    };
    b.event_instance_set_paused_fn = [](std::uint64_t* inst, bool paused, const void*) -> std::int32_t {
        if (!inst || *inst == 0u) return 1;
        s_od->paused_state[*inst] = paused;
        return 0;
    };
    b.event_instance_stop_fn = [](std::uint64_t* inst, std::int32_t mode, const void*) -> std::int32_t {
        if (!inst || *inst == 0u) return 1;
        s_od->stopped_mode[*inst] = mode;
        return 0;
    };
    b.event_instance_get_playback_state_fn = [](std::uint64_t* inst, std::int32_t* out_state, const void*) -> std::int32_t {
        if (!inst || *inst == 0u || !out_state) return 1;
        *out_state = (s_od->stopped_mode.find(*inst) != s_od->stopped_mode.end()) ? 2 : 0;
        return 0;
    };
    b.set_global_param_name_fn = [](void* name_str, float val, const void*) -> bool {
        if (name_str) s_od->fmod_global_str_params[static_cast<FakeManagedObj*>(name_str)->text] = val;
        return true;
    };
    b.set_global_param_id_fn = [](std::uint64_t id, float val, const void*) -> bool {
        s_od->fmod_global_id_params[id] = val;
        return true;
    };
    b.set_music_track_param_name_fn = [](std::int32_t track, void* name_str, float val, const void*) -> bool {
        if (name_str) {
            s_od->fmod_track_str_params[std::to_wstring(track) + L":" + static_cast<FakeManagedObj*>(name_str)->text] = val;
        }
        return true;
    };
    b.set_music_track_param_id_fn = [](std::int32_t track, std::uint64_t id, float val, const void*) -> bool {
        s_od->fmod_track_id_params[(static_cast<std::uint64_t>(static_cast<std::uint32_t>(track)) << 32u) ^ id] = val;
        return true;
    };

    {
        SessionRegistry reg(HostIncarnation{6});
        AudioManagerFmodBackend backend(b);
        AudioArbiter arbiter(reg, &backend);
        env.arbiter = &arbiter;
        backend.SetContextCallbacks(env.MakeCallbacks());

        const SessionKey s1 = OpenReady(reg, 1);
        const SessionKey s2 = OpenReady(reg, 2);
        backend.BindSessionSlot(1u, s1);
        backend.BindSessionSlot(2u, s2);
        backend.SetFocusedSlot(1u);
        REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s1, OsFocusState::Focused, 1u)) == AudioActionStatus::Applied);

        // Music creation ORs IgnoreTransitionParameter into FMOD flags.
        env.active_slot = 1u;
        ManagedAudioEventReference music_a{};
        music_a.event_guid = env.MakeStr(L"{music-zone-a}");
        std::uint64_t client_tok = 0u;
        REQUIRE(backend.HandleTryCreateMusicInstance(0, &env.track_obj_0, &music_a, 4u, &client_tok, nullptr, nullptr));
        REQUIRE((od.last_music_flags & 0x20u) != 0u);

        // Continuous ambient loop in focused slot 1 -> tracked & active; in background slot 2 -> tracked & paused.
        static std::uint64_t s_next_ev = 0x1001u;
        auto create_ev_fb = [](void*, std::uint64_t* out, const void*) -> bool {
            if (out) *out = s_next_ev++;
            return true;
        };
        auto rel_ev_fb = [](std::uint64_t, const void*) {};

        od.next_is_snapshot = false;
        od.next_is_oneshot = false;
        env.active_slot = 1u;
        std::uint64_t loop_a = 0u;
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{loop-a}"), &loop_a, create_ev_fb, nullptr));
        REQUIRE(od.paused_state.find(loop_a) == od.paused_state.end() || !od.paused_state[loop_a]);

        env.active_slot = 2u;
        std::uint64_t loop_b = 0u;
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{loop-b}"), &loop_b, create_ev_fb, nullptr));
        REQUIRE(od.paused_state[loop_b]);  // Immediately paused in background slot.

        // Background one-shot SFX must still be suppressed & released immediately, never tracked.
        od.next_is_oneshot = true;
        std::uint64_t bg_sfx = 0u;
        REQUIRE(!backend.HandleTryCreateEventInstance(env.MakeStr(L"{sfx-b}"), &bg_sfx, create_ev_fb, nullptr));
        REQUIRE(bg_sfx == 0u);
        REQUIRE(od.released_events == 1);

        // Global & track parameters isolated per slot, suppressed in background, replayed on focus switch.
        FakeManagedObj* p_combat = env.MakeStr(L"IsInFight");
        FakeManagedObj* p_intensity = env.MakeStr(L"Intensity");
        env.active_slot = 1u;
        REQUIRE(backend.HandleSetGlobalParamByName(p_combat, 0.0f, b.set_global_param_name_fn, nullptr));
        REQUIRE(backend.HandleSetGlobalParamById(0xAA01u, 1.0f, b.set_global_param_id_fn, nullptr));
        REQUIRE(backend.HandleSetMusicTrackParamByName(0, p_intensity, 0.25f, b.set_music_track_param_name_fn, nullptr));
        REQUIRE(backend.HandleSetMusicTrackParamById(0, 0xBB01u, 0.5f, b.set_music_track_param_id_fn, nullptr));
        REQUIRE(od.fmod_global_str_params[L"IsInFight"] == 0.0f);

        env.active_slot = 2u;
        REQUIRE(backend.HandleSetGlobalParamByName(p_combat, 1.0f, b.set_global_param_name_fn, nullptr));
        REQUIRE(backend.HandleSetGlobalParamById(0xAA01u, 2.0f, b.set_global_param_id_fn, nullptr));
        REQUIRE(backend.HandleSetMusicTrackParamByName(0, p_intensity, 0.9f, b.set_music_track_param_name_fn, nullptr));
        REQUIRE(backend.HandleSetMusicTrackParamById(0, 0xBB01u, 0.8f, b.set_music_track_param_id_fn, nullptr));
        // Still slot 1's live values in FMOD!
        REQUIRE(od.fmod_global_str_params[L"IsInFight"] == 0.0f);
        REQUIRE(od.fmod_global_id_params[0xAA01u] == 1.0f);
        REQUIRE(backend.InspectStats().global_params_suppressed == 2u);
        REQUIRE(backend.InspectStats().track_params_suppressed == 2u);

        // Focus switch 1 -> 2 pauses loop_a, resumes loop_b, and replays slot 2's parameters!
        backend.SetFocusedSlot(2u);
        REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(s2, OsFocusState::Focused, 2u)) == AudioActionStatus::Applied);
        REQUIRE(od.paused_state[loop_a]);
        REQUIRE(!od.paused_state[loop_b]);
        REQUIRE(od.fmod_global_str_params[L"IsInFight"] == 1.0f);
        REQUIRE(od.fmod_global_id_params[0xAA01u] == 2.0f);
        REQUIRE(od.fmod_track_str_params[L"0:Intensity"] == 0.9f);
        REQUIRE(od.fmod_track_id_params[0xBB01u] == 0.8f);
        REQUIRE(backend.InspectStats().global_params_replayed >= 2u);
        REQUIRE(backend.InspectStats().track_params_replayed >= 2u);

        // Host writes must neither reach the focused session nor retain managed names.
        env.active_slot = 0u;
        const auto handles = env.live_handles;
        REQUIRE(backend.HandleSetGlobalParamByName(p_combat, 9.0f, b.set_global_param_name_fn, nullptr));
        REQUIRE(backend.HandleSetGlobalParamById(0xAA01u, 9.0f, b.set_global_param_id_fn, nullptr));
        REQUIRE(backend.HandleSetMusicTrackParamByName(0, p_intensity, 9.0f, b.set_music_track_param_name_fn, nullptr));
        REQUIRE(backend.HandleSetMusicTrackParamById(0, 0xBB01u, 9.0f, b.set_music_track_param_id_fn, nullptr));
        REQUIRE(env.live_handles == handles);
        REQUIRE(backend.InspectStats().global_params_suppressed == 4u);
        REQUIRE(backend.InspectStats().track_params_suppressed == 4u);
        REQUIRE(od.fmod_global_str_params.at(L"IsInFight") == 1.0f);
        REQUIRE(od.fmod_global_id_params.at(0xAA01u) == 2.0f);
        REQUIRE(od.fmod_track_str_params.at(L"0:Intensity") == 0.9f);
        REQUIRE(od.fmod_track_id_params.at(0xBB01u) == 0.8f);
        env.active_slot = 2u;
        REQUIRE(!backend.HandleSetGlobalParamById(0xAA01u, 2.0f, nullptr, nullptr));

        // Releasing loop_a removes it from tracking; unbinding slot 2 stops loop_b immediately.
        backend.HandleReleaseEventInstance(loop_a, rel_ev_fb, nullptr);
        REQUIRE(reg.Close(s2) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(2u);
        REQUIRE(od.stopped_mode[loop_b] == 1);  // FMOD_STUDIO_STOP_IMMEDIATE
        REQUIRE(backend.InspectStats().continuous_events_stopped_on_close == 1u);

        REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(1u);
    }
    REQUIRE(env.live_handles == 0u);
}

void TestBackgroundContinuousEventPruningWithoutTabSwitch() {
    FakeFmodEnv env{};
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;

    struct PruneData {
        std::unordered_map<std::uint64_t, std::int32_t> playback_state{};
        std::unordered_map<std::uint64_t, std::int32_t> playback_rc{};
        std::unordered_map<std::uint64_t, bool> paused{};
        std::uint64_t next_handle = 0x5000u;
    } pd{};
    static PruneData* s_pd = nullptr;
    s_pd = &pd;

    auto b = env.MakeBindings();
    b.release_event_instance_fn = [](std::uint64_t, const void*) {};
    b.event_instance_get_desc_fn = [](std::uint64_t* h, std::uint64_t* out, const void*) -> std::int32_t {
        if (out) *out = h ? (*h | 0x80000000ull) : 0u;
        return 0;
    };
    b.event_desc_is_oneshot_fn = [](std::uint64_t*, bool* out, const void*) -> std::int32_t {
        if (out) *out = false;
        return 0;
    };
    b.event_desc_is_snapshot_fn = [](std::uint64_t*, bool* out, const void*) -> std::int32_t {
        if (out) *out = false;
        return 0;
    };
    b.event_instance_set_paused_fn = [](std::uint64_t* h, bool p, const void*) -> std::int32_t {
        if (h) s_pd->paused[*h] = p;
        return 0;
    };
    b.event_instance_get_playback_state_fn = [](std::uint64_t* h, std::int32_t* out, const void*) -> std::int32_t {
        if (!h || !out) return 1;
        auto rc_it = s_pd->playback_rc.find(*h);
        if (rc_it != s_pd->playback_rc.end() && rc_it->second != 0) {
            return rc_it->second;
        }
        auto st_it = s_pd->playback_state.find(*h);
        *out = st_it != s_pd->playback_state.end() ? st_it->second : 2 /* STOPPED */;
        return 0;
    };

    {
        SessionRegistry reg(HostIncarnation{19});
        AudioManagerFmodBackend backend(b);
        AudioArbiter arbiter(reg, &backend);
        env.arbiter = &arbiter;
        backend.SetContextCallbacks({
            [](void*) -> std::size_t { return FakeFmodEnv::active->active_slot; },
            [](void*) -> bool { return FakeFmodEnv::active->neutral_host; },
            [](void*) -> AudioArbiter* { return FakeFmodEnv::active->arbiter; },
            nullptr,
        });

        const SessionKey s1 = OpenReady(reg, 1);
        const SessionKey s2 = OpenReady(reg, 2);
        backend.BindSessionSlot(1u, s1);
        backend.BindSessionSlot(2u, s2);
        backend.SetFocusedSlot(1u);

        auto create_ev_fb = [](void*, std::uint64_t* out, const void*) -> bool {
            const std::uint64_t h = s_pd->next_handle++;
            s_pd->playback_state[h] = 2;  // STOPPED before start()
            if (out) *out = h;
            return true;
        };
        auto start_ev_fb = [](std::uint64_t* h, const void*) -> std::int32_t {
            if (h) s_pd->playback_state[*h] = 0;  // PLAYING
            return 0;
        };

        // Create 3 background continuous events on slot 2 while slot 1 stays focused:
        //  - ev_prestart: created, never started yet -> must NOT be prematurely pruned.
        //  - ev_stopped: started, paused in bg, then stopped -> MUST be pruned even while paused!
        //  - ev_invalid: released directly via FMOD (rc != 0) -> MUST be pruned!
        env.active_slot = 2u;
        std::uint64_t ev_prestart = 0u, ev_stopped = 0u, ev_invalid = 0u;
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{bg-1}"), &ev_prestart, create_ev_fb, nullptr));
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{bg-2}"), &ev_stopped, create_ev_fb, nullptr));
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{bg-3}"), &ev_invalid, create_ev_fb, nullptr));
        REQUIRE(backend.TrackedContinuousEventCount() == 3u);

        REQUIRE(backend.HandleEventInstanceStart(&ev_stopped, start_ev_fb, nullptr) == 0);
        REQUIRE(pd.paused[ev_stopped]);  // Remains paused in background after start().
        pd.playback_state[ev_stopped] = 2;  // Stopped later while still paused in background.
        pd.playback_rc[ev_invalid] = 30;    // FMOD_ERR_INVALID_HANDLE after direct release().

        // Prune without switching tabs: ev_stopped and ev_invalid are removed, ev_prestart stays.
        const std::size_t pruned = backend.PruneStoppedContinuousEvents();
        REQUIRE(pruned == 2u);
        REQUIRE(backend.TrackedContinuousEventCount() == 1u);
        REQUIRE(backend.InspectStats().continuous_events_pruned == 2u);

        // Adaptive threshold also auto-prunes on long-running single-tab sessions without manual calls.
        for (int i = 0; i < 70; ++i) {
            std::uint64_t h = 0u;
            REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{bg-loop}"), &h, create_ev_fb, nullptr));
            REQUIRE(backend.HandleEventInstanceStart(&h, start_ev_fb, nullptr) == 0);
            pd.playback_state[h] = 2;  // Stops shortly after.
        }
        REQUIRE(backend.TrackedContinuousEventCount() < 16u);
        REQUIRE(backend.InspectStats().continuous_events_pruned >= 60u);

        REQUIRE(reg.Close(s2) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(2u);
        REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(1u);
    }
    REQUIRE(env.live_handles == 0u);
}

void TestNonSnapshotContinuousUsesVolumeMuteWhileSnapshotsStayPaused() {
    FakeFmodEnv env{};
    FakeFmodEnv::active = &env;
    env.manager_status = AudioManagerFmodBackend::kAudioManagerStatusInitialized;

    struct VolData {
        std::unordered_map<std::uint64_t, float> volume{};
        std::unordered_map<std::uint64_t, bool> paused{};
        std::unordered_map<std::uint64_t, std::int32_t> playback_state{};
        bool next_is_snapshot = false;
        std::uint64_t next_handle = 0x7000u;
    } vd{};
    static VolData* s_vd = nullptr;
    s_vd = &vd;

    auto b = env.MakeBindings();
    b.release_event_instance_fn = [](std::uint64_t, const void*) {};
    b.event_instance_get_desc_fn = [](std::uint64_t* h, std::uint64_t* out, const void*) -> std::int32_t {
        if (out) *out = h ? (*h | 0x80000000ull) : 0u;
        return 0;
    };
    b.event_desc_is_oneshot_fn = [](std::uint64_t*, bool* out, const void*) -> std::int32_t {
        if (out) *out = false;
        return 0;
    };
    b.event_desc_is_snapshot_fn = [](std::uint64_t*, bool* out, const void*) -> std::int32_t {
        if (out) *out = s_vd->next_is_snapshot;
        return 0;
    };
    b.event_instance_get_volume_fn = [](std::uint64_t* h, float* out_v, float* out_fv, const void*) -> std::int32_t {
        const float v = (h && s_vd->volume.count(*h)) ? s_vd->volume[*h] : 1.0f;
        if (out_v) *out_v = v;
        if (out_fv) *out_fv = v;
        return 0;
    };
    b.event_instance_set_volume_fn = [](std::uint64_t* h, float v, const void*) -> std::int32_t {
        if (h) s_vd->volume[*h] = v;
        return 0;
    };
    b.event_instance_set_paused_fn = [](std::uint64_t* h, bool p, const void*) -> std::int32_t {
        if (h) s_vd->paused[*h] = p;
        return 0;
    };
    b.event_instance_get_playback_state_fn = [](std::uint64_t* h, std::int32_t* out, const void*) -> std::int32_t {
        if (!h || !out) return 1;
        *out = s_vd->playback_state.count(*h) ? s_vd->playback_state[*h] : 2;
        return 0;
    };

    {
        SessionRegistry reg(HostIncarnation{20});
        AudioManagerFmodBackend backend(b);
        AudioArbiter arbiter(reg, &backend);
        env.arbiter = &arbiter;
        backend.SetContextCallbacks({
            [](void*) -> std::size_t { return FakeFmodEnv::active->active_slot; },
            [](void*) -> bool { return FakeFmodEnv::active->neutral_host; },
            [](void*) -> AudioArbiter* { return FakeFmodEnv::active->arbiter; },
            nullptr,
        });

        const SessionKey s1 = OpenReady(reg, 1);
        const SessionKey s2 = OpenReady(reg, 2);
        backend.BindSessionSlot(1u, s1);
        backend.BindSessionSlot(2u, s2);
        backend.SetFocusedSlot(1u);

        auto create_ev_fb = [](void*, std::uint64_t* out, const void*) -> bool {
            const std::uint64_t h = s_vd->next_handle++;
            s_vd->volume[h] = 0.75f;
            s_vd->paused[h] = false;
            s_vd->playback_state[h] = 2;  // STOPPED before start
            if (out) *out = h;
            return true;
        };
        auto start_ev_fb = [](std::uint64_t* h, const void*) -> std::int32_t {
            if (h) s_vd->playback_state[*h] = 0;  // PLAYING
            return 0;
        };

        // Background non-snapshot continuous event: muted via setVolume(0), NOT paused!
        env.active_slot = 2u;
        vd.next_is_snapshot = false;
        std::uint64_t bg_loop = 0u;
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{bg-spell}"), &bg_loop, create_ev_fb, nullptr));
        REQUIRE(vd.volume[bg_loop] == 0.0f);
        REQUIRE(!vd.paused[bg_loop]);
        REQUIRE(backend.HandleEventInstanceStart(&bg_loop, start_ev_fb, nullptr) == 0);
        REQUIRE(vd.volume[bg_loop] == 0.0f);
        REQUIRE(!vd.paused[bg_loop]);

        // Background snapshot: still uses setPaused(true) and never touches volume!
        vd.next_is_snapshot = true;
        std::uint64_t bg_snap = 0u;
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{bg-snap}"), &bg_snap, create_ev_fb, nullptr));
        REQUIRE(vd.paused[bg_snap]);
        REQUIRE(vd.volume[bg_snap] == 0.75f);

        // Focus switches to slot 2: bg_loop restores 0.75f volume, bg_snap unpauses.
        backend.SetFocusedSlot(2u);
        REQUIRE(vd.volume[bg_loop] == 0.75f);
        REQUIRE(!vd.paused[bg_loop]);
        REQUIRE(!vd.paused[bg_snap]);

        // Focus back to slot 1: bg_loop mutes to 0.0f (still unpaused so it can finish naturally!).
        backend.SetFocusedSlot(1u);
        REQUIRE(vd.volume[bg_loop] == 0.0f);
        REQUIRE(!vd.paused[bg_loop]);
        REQUIRE(vd.paused[bg_snap]);

        // Because bg_loop wasn't frozen in pause, it finishes and reaches STOPPED -> pruned!
        vd.playback_state[bg_loop] = 2;
        REQUIRE(backend.PruneStoppedContinuousEvents() == 1u);
        REQUIRE(backend.TrackedContinuousEventCount() == 1u);  // only bg_snap remains

        // Abandoned never-started non-snapshot event is pruned after 4 sweeps.
        vd.next_is_snapshot = false;
        std::uint64_t abandoned = 0u;
        REQUIRE(backend.HandleTryCreateEventInstance(env.MakeStr(L"{abandoned}"), &abandoned, create_ev_fb, nullptr));
        REQUIRE(backend.TrackedContinuousEventCount() == 2u);
        for (int i = 0; i < 3; ++i) {
            REQUIRE(backend.PruneStoppedContinuousEvents() == 0u);
        }
        REQUIRE(backend.PruneStoppedContinuousEvents() == 1u);
        REQUIRE(backend.TrackedContinuousEventCount() == 1u);

        REQUIRE(reg.Close(s2) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(2u);
        REQUIRE(reg.Close(s1) == CloseStatus::ClosedPhysically);
        backend.UnbindSessionSlot(1u);
    }
    REQUIRE(env.live_handles == 0u);
}

void TestAudioDetourTrampolineUsesWxReadExecute() {
#if defined(_WIN32) && defined(_M_X64)
    const std::array<std::uint8_t, 15> fn_bytes = {
        0x40, 0x57,
        0x48, 0x83, 0xEC, 0x20,
        0x8D, 0x41, 0x0A,
        0x48, 0x83, 0xC4, 0x20,
        0x5F,
        0xC3,
    };
    void* exec_mem = VirtualAlloc(nullptr, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    REQUIRE(exec_mem != nullptr);
    std::memcpy(exec_mem, fn_bytes.data(), fn_bytes.size());
    FlushInstructionCache(GetCurrentProcess(), exec_mem, fn_bytes.size());

    AudioMethodDetour detour;
    auto dummy_hook = +[](int x) -> int { return x + 100; };
    REQUIRE(detour.Install(exec_mem, reinterpret_cast<void*>(dummy_hook)) == AudioDetourStatus::Installed);
    MEMORY_BASIC_INFORMATION mbi{};
    REQUIRE(VirtualQuery(detour.Trampoline(), &mbi, sizeof(mbi)) == sizeof(mbi));
    REQUIRE(mbi.Protect == PAGE_EXECUTE_READ);
    REQUIRE(detour.Uninstall());
    VirtualFree(exec_mem, 0u, MEM_RELEASE);
#endif
}

}  // namespace

int main() {
    TestAudioDetourTrampolineUsesWxReadExecute();
    TestUnsupportedControlsAndFailedStart();
    TestMuteFailureCanBeRetried();
    TestSecondaryInitSharingReleaseGuardAndOneShotSuppression();
    TestMusicAmbienceArbitrationMixerReplayAnd20CycleEndurance();
    TestManagedExceptionPropagationThroughAudioDetours();
    TestDeferredPostLateUpdateStartMusicNotBlockedInNeutralHost();
    TestFocusedUserVolumeEnablePropagatesOverStaleBackgroundBootVolume();
    TestLegacyMultiWindowSnapshotsSuppressedWhileNormalSnapshotsAllowed();
    TestFocusedSlotAudioListenerFollowsActiveCamera();
    TestIgnoreTransitionParameterFlagAndContinuousEventsAndParametersIsolation();
    TestBackgroundContinuousEventPruningWithoutTabSwitch();
    TestNonSnapshotContinuousUsesVolumeMuteWhileSnapshotsStayPaused();
    std::cout << "PASS: All FMOD / AudioManager adapter tests passed.\n";
    return 0;
}
