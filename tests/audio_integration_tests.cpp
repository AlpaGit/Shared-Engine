#include "audio/audio_fmod.h"
#include "audio/audio_bindings.h"
#include "sessions/ui_state.h"
#include "host/host_hooks.h"
#include "presentation/view_api.h"
#include "presentation/window_visibility.h"
#include "world/world_state.h"
#include "test_check.h"

#include <thread>

namespace {

struct FakeMixer {
    int status = 0;
    bool autoMute = false;
    bool muted = false;
    bool paused = false;
    unsigned preferenceReads = 0;
    unsigned muteCalls = 0;
    unsigned pauseCalls = 0;
} mixer;

struct FakeAudioService {
    int slot;
    unsigned retains = 0;
    unsigned releases = 0;
    unsigned volumeUpdates = 0;
    unsigned stoppedSounds = 0;
    unsigned mapSounds = 0;
};

int foreground = shared_engine::SESSION_INDETERMINEE;
int busField = 0;

int GetStatus(const void*) { return mixer.status; }
bool GetAutoMute(const void*) { ++mixer.preferenceReads; return mixer.autoMute; }
void SetAutoMute(bool mute, const void*) { mixer.autoMute = mute; }
bool Mute(bool mute, const void*) { ++mixer.muteCalls; mixer.muted = mute; return true; }
void Pause(bool pause, const void*) { ++mixer.pauseCalls; mixer.paused = pause; }

void ReadServiceBus(void* service, void* field, void* value) {
    CHECK(field == &busField);
    *static_cast<void**>(value) = service;
}

void* RetainService(void* service, bool) {
    ++static_cast<FakeAudioService*>(service)->retains;
    return service;
}

void ReleaseService(void* service) {
    ++static_cast<FakeAudioService*>(service)->releases;
}

void UpdateVolumes(void* service, const void*) {
    auto& audioService = *static_cast<FakeAudioService*>(service);
    CHECK(shared_engine::sessionVisuelle == audioService.slot);
    ++audioService.volumeUpdates;
}

void StopMapSounds(void* service, const void*) {
    auto& audioService = *static_cast<FakeAudioService*>(service);
    CHECK(shared_engine::sessionVisuelle == audioService.slot);
    ++audioService.stoppedSounds;
}

void PlayMapSound(void* service, void*, const void*) {
    ++static_cast<FakeAudioService*>(service)->mapSounds;
}

} // namespace

namespace shared_engine {

// Test doubles for the presentation and runtime services used by the audio module.
void Log(const char*) {}
bool HoteUnityNeutre() { return true; }
int SessionFenetrePremierPlan() { return foreground; }
bool FenetreSecondaireAuPremierPlan() { return EstSessionSecondaire(foreground); }
int SessionDuBusVisuel(void* bus) { return static_cast<FakeAudioService*>(bus)->slot; }
int SessionDeScene(SceneUnity) { return SESSION_INDETERMINEE; }

ContexteVisuelAnterieur EntreContexteVisuel(int demande, OrigineBascule) {
    ContexteVisuelAnterieur previous{};
    previous.session = sessionVisuelle;
    sessionVisuelle = demande;
    return previous;
}

void QuitteContexteVisuel(const ContexteVisuelAnterieur& previous) {
    sessionVisuelle = previous.session;
}

} // namespace shared_engine

int main() {
    using namespace shared_engine;
    mainThread = GetCurrentThreadId();
    apiAudio.getStatus = GetStatus;
    apiAudio.getAutoMute = GetAutoMute;
    apiAudio.mute = Mute;
    apiAudio.pause = Pause;

    SynchroniseAudioFocus(1, 0);
    CHECK(mixer.muteCalls == 0);
    apiAudioPrete = true;
    mixer.status = 1;
    SynchroniseAudioFocus(1, 0);
    CHECK(mixer.muteCalls == 0);

    // The hidden host's focus starts the same grace period as any inactive window.
    mixer.status = 2;
    SynchroniseAudioFocus(0, 0);
    SynchroniseAudioFocus(SESSION_INDETERMINEE, 249);
    CHECK(mixer.muteCalls == 0);
    for (std::uint64_t tick = 250; tick < 6250; ++tick) {
        SynchroniseAudioFocus(SESSION_INDETERMINEE, tick);
    }
    CHECK(mixer.preferenceReads == 1 && mixer.muteCalls == 1 && !mixer.muted);

    AppelAutoMuteAudioInactif(true, reinterpret_cast<const void*>(&SetAutoMute), nullptr);
    SynchroniseAudioFocus(SESSION_INDETERMINEE, 6250);
    SynchroniseAudioFocus(SESSION_INDETERMINEE, 6251);
    CHECK(mixer.preferenceReads == 2 && mixer.muteCalls == 2 && mixer.muted);

    std::thread settingsChange([] {
        AppelAutoMuteAudioInactif(false, reinterpret_cast<const void*>(&SetAutoMute), nullptr);
    });
    settingsChange.join();
    SynchroniseAudioFocus(SESSION_INDETERMINEE, 6252);
    CHECK(mixer.preferenceReads == 3 && mixer.muteCalls == 3 && !mixer.muted);

    foreground = 1;
    SynchroniseAudioFocus(foreground, 6253);
    CHECK(mixer.muteCalls == 4 && mixer.pauseCalls == 1 && !mixer.paused);

    api.fieldGetValue = ReadServiceBus;
    apiAudio.champBusEzn = &busField;
    vueApi.keepWeak = RetainService;
    vueApi.release = ReleaseService;
    vueApi.target = [](void* handle) { return handle; };
    apiAudio.appliqueVolumesEzn = UpdateVolumes;
    apiAudio.stopSonsLocalisesEzn = StopMapSounds;
    auto playMapSound = reinterpret_cast<const void*>(&PlayMapSound);
    mondes[1].cree = true;
    FakeAudioService first{1};
    FakeAudioService second{2};
    AppelSonsCarteAudioEzn(&first, nullptr, playMapSound, nullptr);
    AppelSonsCarteAudioEzn(&first, nullptr, playMapSound, nullptr);
    AppelSonsCarteAudioEzn(&second, nullptr, playMapSound, nullptr);
    CHECK(first.retains == 1 && first.mapSounds == 2);
    CHECK(second.retains == 1 && second.mapSounds == 0);

    ReappliqueVolumesAudioSession(1);
    CHECK(first.volumeUpdates == 1 && second.volumeUpdates == 0);
    CHECK(sessionVisuelle == SESSION_INDETERMINEE);
    CoupeAudioSessionFermee(1);
    RelacheServiceAudioSession(1);
    CoupeAudioSessionFermee(1);
    CHECK(first.stoppedSounds == 1 && first.releases == 1 && second.releases == 0);

    CoupeAudioArretMoteur();
    CHECK(mixer.muted && mixer.paused);
    CHECK(second.releases == 1);
    const unsigned callsAtShutdown = mixer.muteCalls;
    CoupeAudioArretMoteur();
    SynchroniseAudioFocus(2, 6503);
    CHECK(mixer.muteCalls == callsAtShutdown && second.releases == 1);
}
