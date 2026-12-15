#include "audio_bindings.h"
#include "audio_playback.h"
#include "audio_event_history.h"
#include "audio_fmod.h"
#include "audio_focus_policy.h"
#include "sessions/options_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "host/host_hooks.h"
#include "presentation/view_api.h"
#include "presentation/window_visibility.h"
#include "world/world_state.h"
#include <cstdio>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

using namespace audio;

namespace {

struct AudioTrackRequest {
    void* guidHandle = nullptr;
    bool known = false;
};

struct AudioSessionState {
    void* serviceHandle = nullptr;
    AudioTrackRequest music;
    AudioTrackRequest ambience;
};

// Audio callbacks and retained references are owned by the Unity main thread.
constexpr int audioManagerInitialized = 2;
std::array<AudioSessionState, MAX_SESSIONS> audioSessions{};
AudioFocusPolicy audioFocus;
AudioEventHistory audioEvents;
std::atomic<bool> audioAutoMutePreferenceChanged{false};
void* guidMenuMusiqueObserve = nullptr;
bool dansAutomateAudioMenu = false;
bool audioInitSecondaireObservee = false;
bool audioFocusSwitchObserve = false;
bool audioBasculeContinueObservee = false;
bool audioEtatFocusObserve = false;
bool audioVolumeGlobalObserve = false;
bool audioSnapshotMasterNeutralise = false;
bool audioSonAnimeRerouteObserve = false;
bool audioArretMoteurActif = false;

void ResetAudioSession(AudioSessionState& session) {
    ReleaseAudioHandle(session.serviceHandle);
    ReleaseAudioHandle(session.music.guidHandle);
    ReleaseAudioHandle(session.ambience.guidHandle);
    session = {};
}

bool AudioManagerReady() {
    return apiAudioPrete && apiAudio.getStatus && apiAudio.getStatus(nullptr) == audioManagerInitialized;
}

void RestoreMixer() {
    if (apiAudio.mute) apiAudio.mute(false, nullptr);
    if (apiAudio.pause) apiAudio.pause(false, nullptr);
}

void EnregistreEznSession(void* service, int s) {
    if (audioArretMoteurActif || !service || !EstSessionValide(s)) return;
    auto& handle = audioSessions[s].serviceHandle;
    if (AudioHandleTarget(handle) == service) return;
    ReleaseAudioHandle(handle);
    handle = vueApi.keepWeak(service, false);
}

void* LitGuidPlaylist(void* playlistSet, void* champSousPlaylist) {
    if (!playlistSet || !champSousPlaylist || !apiAudio.champPlaylistGuid) return nullptr;
    void* pl = nullptr;
    api.fieldGetValue(playlistSet, champSousPlaylist, &pl);
    if (!pl) return nullptr;
    void* guid = nullptr;
    api.fieldGetValue(pl, apiAudio.champPlaylistGuid, &guid);
    return guid;
}

void EnregistreGuidAudioSouhaite(int s, void* guid, bool estAmbiance) {
    if (!EstSessionValide(s) || !EstChaineAudioNonVide(guid)) return;
    auto& demande = estAmbiance ? audioSessions[s].ambience : audioSessions[s].music;
    demande.known = true;
    if (AudioHandleTarget(demande.guidHandle) == guid) return;
    ReleaseAudioHandle(demande.guidHandle);
    demande.guidHandle = vueApi.keep(guid, false);
}

bool EstSessionEnJeuEzn(void* ezn, int s = SESSION_INDETERMINEE) {
    if (EstSessionSecondaire(s) && (mondes[s].cree || mondes[s].affiche)) return true;
    if (!ezn || !apiAudio.champPlaylistEzn) return false;
    void* playlist = nullptr;
    api.fieldGetValue(ezn, apiAudio.champPlaylistEzn, &playlist);
    return playlist != nullptr;
}

int SessionAudioActive() {
    const int focus = SessionFenetrePremierPlan();
    const bool hoteNeutre = HoteUnityNeutre();
    if (EstSessionSecondaire(focus) || (focus == 0 && !hoteNeutre)) return focus;
    const int precedent = audioFocus.PlaylistSession().value_or(SESSION_INDETERMINEE);
    if (EstSessionSecondaire(precedent)) return precedent;
    return hoteNeutre ? SESSION_INDETERMINEE : 0;
}


bool EstSessionAudioActive(int s) {
    if (HoteUnityNeutre() && s == 0) return false;
    if (!MondeSecondaireActif()) return true;
    const int active = SessionAudioActive();
    return EstSessionValide(active) && s == active;
}

} // namespace


void SynchroniseAudioFocus(int focus, std::uint64_t nowMs) {
    if (GetCurrentThreadId() != mainThread || audioArretMoteurActif || !apiAudio.mute || !AudioManagerReady()) return;

    const bool focusInterne = EstSessionSecondaire(focus) || (focus == 0 && !HoteUnityNeutre());
    if (audioAutoMutePreferenceChanged.load(std::memory_order_acquire)
        && audioAutoMutePreferenceChanged.exchange(false, std::memory_order_acq_rel)) {
        audioFocus.InvalidateInactivePreference();
    }
    const auto action = audioFocus.UpdateMixer(focusInterne ? std::optional{focus} : std::nullopt, nowMs);
    if (action == MixerFocusAction::RestoreForeground) {
        RestoreMixer();
    } else if (action == MixerFocusAction::ApplyInactivePreference) {
        apiAudio.mute(apiAudio.getAutoMute && apiAudio.getAutoMute(nullptr), nullptr);
    }

    // Menu music can outlive character selection when the focused session enters the game.
    if (focusInterne && MusicPlaying() && guidMenuMusiqueObserve) {
        auto& music = audioSessions[focus].music;
        void* eznActif = AudioHandleTarget(audioSessions[focus].serviceHandle);
        void* guidActif = ActiveMusicGuid();
        void* guidMenu = vueApi.target(guidMenuMusiqueObserve);
        if (eznActif && guidActif && guidMenu && ChainesAudioEgales(guidActif, guidMenu)
            && EstSessionEnJeuEzn(eznActif, focus)) {
            const auto avant = EntreContexteVisuel(focus);
            __try {
                void* playlistActif = nullptr;
                if (apiAudio.champPlaylistEzn) {
                    api.fieldGetValue(eznActif, apiAudio.champPlaylistEzn, &playlistActif);
                }
                void* guidPl = LitGuidPlaylist(playlistActif, apiAudio.champPlaylistMusique);
                void* guidCible = EstChaineAudioNonVide(guidPl) ? guidPl : nullptr;
                if (ChainesAudioEgales(AudioHandleTarget(music.guidHandle), guidMenu)) {
                    ReleaseAudioHandle(music.guidHandle);
                    music.known = false;
                }
                if (guidCible) EnregistreGuidAudioSouhaite(focus, guidCible, false);
                AppliquePisteActiveFmod(eznActif, guidCible, false);
            } __finally {
                QuitteContexteVisuel(avant);
            }
        }
    }

    if (focusInterne && audioFocus.SelectPlaylist(focus, nowMs)) {
        auto& session = audioSessions[focus];
        void* eznNouveau = AudioHandleTarget(session.serviceHandle);

        if (eznNouveau) {
            const auto avant = EntreContexteVisuel(focus);
            __try {
                if (apiAudio.appliqueVolumesEzn) {
                    apiAudio.appliqueVolumesEzn(eznNouveau, nullptr);
                }

                void* playlistNouveau = nullptr;
                if (apiAudio.champPlaylistEzn) {
                    api.fieldGetValue(eznNouveau, apiAudio.champPlaylistEzn, &playlistNouveau);
                }

                const bool nouveauEnJeu = EstSessionEnJeuEzn(eznNouveau, focus);
                void* guidMenu = guidMenuMusiqueObserve ? vueApi.target(guidMenuMusiqueObserve) : nullptr;
                void* guidActif = ActiveMusicGuid();
                void* guidMusCible = session.music.known
                    ? AudioHandleTarget(session.music.guidHandle)
                    : LitGuidPlaylist(playlistNouveau, apiAudio.champPlaylistMusique);

                // A cached menu GUID may survive the transition into the game.
                if (nouveauEnJeu && guidMenu != nullptr && ChainesAudioEgales(guidMusCible, guidMenu)) {
                    if (ChainesAudioEgales(AudioHandleTarget(session.music.guidHandle), guidMenu)) {
                        ReleaseAudioHandle(session.music.guidHandle);
                        session.music.known = false;
                    }
                    void* guidPl = LitGuidPlaylist(playlistNouveau, apiAudio.champPlaylistMusique);
                    guidMusCible = EstChaineAudioNonVide(guidPl) ? guidPl : nullptr;
                    if (guidMusCible) EnregistreGuidAudioSouhaite(focus, guidMusCible, false);
                }

                void* guidAmbCible = session.ambience.known
                    ? AudioHandleTarget(session.ambience.guidHandle)
                    : LitGuidPlaylist(playlistNouveau, apiAudio.champPlaylistAmbiance);

                bool aChangePiste = false;
                bool aConservePiste = false;

                if (HasTrackPlayer()) {
                    // Keep the current track while the new session waits for its own music GUID.
                    const bool actifEstMenu = (MusicPlaying() && guidMenu != nullptr
                        && ChainesAudioEgales(guidActif, guidMenu));
                    if (EstChaineAudioNonVide(guidMusCible)) {
                        if (AppliquePisteActiveFmod(eznNouveau, guidMusCible, false)) aChangePiste = true;
                        else if (MusicPlaying()) aConservePiste = true;
                    } else if (nouveauEnJeu && actifEstMenu) {
                        if (AppliquePisteActiveFmod(eznNouveau, nullptr, false)) aChangePiste = true;
                    } else if (MusicPlaying()) {
                        aConservePiste = true;
                    }

                    if (EstChaineAudioNonVide(guidAmbCible)) {
                        if (AppliquePisteActiveFmod(eznNouveau, guidAmbCible, true)) aChangePiste = true;
                        else if (AmbiencePlaying()) aConservePiste = true;
                    } else if (AmbiencePlaying()) {
                        aConservePiste = true;
                    }
                } else if (playlistNouveau && apiAudio.appliquePlaylistEzn) {
                    // isFight is false for exploration.
                    apiAudio.appliquePlaylistEzn(eznNouveau, playlistNouveau, false, nullptr);
                    aChangePiste = true;
                }

                if (aChangePiste && !audioFocusSwitchObserve) {
                    audioFocusSwitchObserve = true;
                    LogVerbose("audio=focus_music_switch");
                } else if (!aChangePiste && aConservePiste && !audioBasculeContinueObservee) {
                    audioBasculeContinueObservee = true;
                    LogVerbose("audio=focus_music_continued");
                }

                if (!audioEtatFocusObserve) {
                    audioEtatFocusObserve = true;
                    std::uint8_t fmodMute = 0;
                    const bool luMute = apiAudio.tryGetMute && apiAudio.tryGetMute(&fmodMute, nullptr);
                    std::uint8_t dguo = 0;
                    if (apiAudio.champDguoEzn) {
                        api.fieldGetValue(eznNouveau, apiAudio.champDguoEzn, &dguo);
                    }
                    char msg[160]{};
                    _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                                "audio=focus_state session=%c status=%d fmod_mute=%d active=%u",
                                LettreSession(focus), apiAudio.getStatus(nullptr),
                                luMute ? static_cast<int>(fmodMute != 0) : -1,
                                static_cast<unsigned>(dguo));
                    LogVerbose(msg);
                }
            } __finally {
                QuitteContexteVisuel(avant);
            }
        }
    }
}


void ReappliqueVolumesAudioSession(int s) {
    if (GetCurrentThreadId() != mainThread || audioArretMoteurActif || !EstSessionValide(s)
        || !AudioManagerReady() || !FenetreSecondaireAuPremierPlan()) {
        return;
    }
    RestoreMixer();
    if (!apiAudio.appliqueVolumesEzn) return;
    if (void* service = AudioHandleTarget(audioSessions[s].serviceHandle)) {
        const auto avant = EntreContexteVisuel(s);
        __try {
            apiAudio.appliqueVolumesEzn(service, nullptr);
        } __finally {
            QuitteContexteVisuel(avant);
        }
    }
}


void CoupeAudioSessionFermee(int s) {
    if (GetCurrentThreadId() != mainThread || !EstSessionValide(s)) return;
    auto& session = audioSessions[s];
    if (apiAudioPrete) {
        if (void* eznCible = AudioHandleTarget(session.serviceHandle)) {
            const auto avant = EntreContexteVisuel(s);
            __try {
                if (apiAudio.champAmbianceEzn) {
                    std::uint64_t zero = 0;
                    apiAmorcage.ecritChamp(eznCible, apiAudio.champAmbianceEzn, &zero);
                }
                if (apiAudio.champMusiqueEzn) {
                    std::uint64_t zero = 0;
                    apiAmorcage.ecritChamp(eznCible, apiAudio.champMusiqueEzn, &zero);
                }
                if (apiAudio.champGuidMusiqueEzn) {
                    apiAmorcage.ecritReference(eznCible, apiAudio.champGuidMusiqueEzn, nullptr);
                }
                if (apiAudio.champGuidAmbianceEzn) {
                    apiAmorcage.ecritReference(eznCible, apiAudio.champGuidAmbianceEzn, nullptr);
                }
                if (apiAudio.stopSonsLocalisesEzn) {
                    apiAudio.stopSonsLocalisesEzn(eznCible, nullptr);
                }
            } __finally {
                QuitteContexteVisuel(avant);
            }
        }
    }
    ResetAudioSession(session);
    audioEvents.ForgetSession(s, vueApi.release);
    audioFocus.ForgetSession(s);
}


void RelacheServiceAudioSession(int s) {
    if (GetCurrentThreadId() == mainThread && EstSessionValide(s)) {
        ReleaseAudioHandle(audioSessions[s].serviceHandle);
    }
}


void CoupeAudioArretMoteur() {
    if (GetCurrentThreadId() != mainThread || audioArretMoteurActif) return;
    audioArretMoteurActif = true;
    StopActiveTracks();
    ReleaseAudioHandle(guidMenuMusiqueObserve);
    audioEvents.Clear(vueApi.release);
    for (auto& session : audioSessions) ResetAudioSession(session);
    if (AudioManagerReady()) {
        if (apiAudio.mute) apiAudio.mute(true, nullptr);
        if (apiAudio.pause) apiAudio.pause(true, nullptr);
    }
}


std::uintptr_t AppelInitAudioManager(void* settings, void* runtimeSettings,
                                     const void* original, const void* methode) {
    // AudioManager initializes once per process. A second call throws and aborts the
    // session's coroutine. An empty enumerator lets it complete without reinitializing FMOD.
    if (GetCurrentThreadId() == mainThread && apiAudioPrete && apiAudio.getStatus
        && apiAudio.getStatus(nullptr) != 0) {
        void* tabVide = apiAudio.tableauVideHandle ? vueApi.target(apiAudio.tableauVideHandle) : nullptr;
        if (tabVide && apiAudio.arrayGetEnumerator) {
            void* enumerator = apiAudio.arrayGetEnumerator(tabVide, nullptr);
            if (enumerator) {
                if (!audioInitSecondaireObservee) {
                    audioInitSecondaireObservee = true;
                    LogVerbose("audio=manager_shared");
                }
                return reinterpret_cast<std::uintptr_t>(enumerator);
            }
        }
    }
    return reinterpret_cast<std::uintptr_t (*)(void*, void*, const void*)>(original)(settings, runtimeSettings, methode);
}


void AppelAutomateAudioInitEzn(void* automate, const void* original, const void* methode) {
    int s = SESSION_INDETERMINEE;
    if (GetCurrentThreadId() == mainThread && automate) {
        void* service = nullptr;
        std::memcpy(&service, static_cast<const char*>(automate) + 0x18, sizeof(service));
        s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
    }
    const auto avant = EntreContexteVisuel(s);
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(automate, methode);
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


void AppelAutomateAudioMenuEzn(void* automate, const void* original, const void* methode) {
    int s = SESSION_INDETERMINEE;
    void* service = nullptr;
    if (GetCurrentThreadId() == mainThread && automate) {
        std::memcpy(&service, static_cast<const char*>(automate) + 0x10, sizeof(service));
        s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
        if (HoteUnityNeutre() && s == 0) return;
        // PlayMenuWhenDoneInit can finish after the session has entered the game.
        if (EstSessionEnJeuEzn(service, s)) return;
    }
    const auto avant = EntreContexteVisuel(s);
    const bool prevMenu = dansAutomateAudioMenu;
    dansAutomateAudioMenu = true;
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(automate, methode);
    } __finally {
        dansAutomateAudioMenu = prevMenu;
        QuitteContexteVisuel(avant);
    }
}


void AppelAutomateAudioInitEzn10(void* automate, const void* original, const void* methode) {
    int s = SESSION_INDETERMINEE;
    if (GetCurrentThreadId() == mainThread && automate) {
        void* service = nullptr;
        std::memcpy(&service, static_cast<const char*>(automate) + 0x10, sizeof(service));
        s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
    }
    const auto avant = EntreContexteVisuel(s);
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(automate, methode);
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


void AppelPauseAudioApplication(void* source, bool enPause, const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread && enPause && (HoteUnityNeutre() || MondeSecondaireActif() || FenetreSecondaireAuPremierPlan())) {
        return;
    }
    reinterpret_cast<void (*)(void*, bool, const void*)>(original)(source, enPause, methode);
}


void AppelFocusAudioApplication(void* source, bool aLeFocus, const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread && !aLeFocus && (HoteUnityNeutre() || MondeSecondaireActif() || FenetreSecondaireAuPremierPlan())) {
        static bool journalise = false;
        if (!journalise) {
            journalise = true;
            LogVerbose("audio=focus_mute_ignored");
        }
        return;
    }
    reinterpret_cast<void (*)(void*, bool, const void*)>(original)(source, aLeFocus, methode);
}


void AppelAutoMuteAudioInactif(bool valeur, const void* original, const void* methode) {
    // The hidden host never has focus, so Unity's auto-mute setter would mute every view.
    reinterpret_cast<void (*)(bool, const void*)>(original)(valeur, methode);
    audioAutoMutePreferenceChanged.store(true, std::memory_order_release);
    if (GetCurrentThreadId() == mainThread && valeur && AudioManagerReady() && apiAudio.mute
        && FenetreSecondaireAuPremierPlan()) {
        apiAudio.mute(false, nullptr);
    }
}


void AppelVolumeGlobalAudioEzn(void* service, void* message, const void* original, const void* methode) {
    int s = SESSION_INDETERMINEE;
    if (GetCurrentThreadId() == mainThread && service) {
        s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
        if (HoteUnityNeutre() && s == 0) return;
    }
    const auto avant = EntreContexteVisuel(s);
    __try {
        reinterpret_cast<void (*)(void*, void*, const void*)>(original)(service, message, methode);
        if (GetCurrentThreadId() == mainThread && EstSessionSecondaire(s) && !audioVolumeGlobalObserve) {
            audioVolumeGlobalObserve = true;
            int muteVal = -1;
            int volVal = -1;
            if (message && apiEtatOptionsPrete && apiEtatOptions.champSliderMute && apiEtatOptions.champSliderValue) {
                void* slider = nullptr;
                std::memcpy(&slider, static_cast<const char*>(message) + 0x18, sizeof(slider));
                if (slider) {
                    std::uint8_t m = 0;
                    std::int32_t v = 0;
                    api.fieldGetValue(slider, apiEtatOptions.champSliderMute, &m);
                    api.fieldGetValue(slider, apiEtatOptions.champSliderValue, &v);
                    muteVal = m ? 1 : 0;
                    volVal = v;
                }
            }
            std::uint8_t fmodMute = 0;
            const bool luMute = apiAudioPrete && apiAudio.tryGetMute && apiAudio.tryGetMute(&fmodMute, nullptr);
            char msg[160]{};
            _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                        "audio=global_volume_applied session=%c mute=%d val=%d fmod_mute=%d",
                        LettreSession(s), muteVal, volVal,
                        luMute ? static_cast<int>(fmodMute != 0) : -1);
            LogVerbose(msg);
        }
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


void AppelAudioMasterEyo(void* service, const void* original, const void* methode) {
    // FMOD's master snapshot affects the entire process. Losing the local audio
    // election to the hidden host would silence every session.
    if (GetCurrentThreadId() == mainThread && service && (HoteUnityNeutre() || MondeSecondaireActif())) {
        const std::uint8_t vrai = 1;
        if (apiAudioPrete && apiAudio.champIsMasterEyo && apiAmorcagePrete) {
            apiAmorcage.ecritChamp(service, apiAudio.champIsMasterEyo, const_cast<std::uint8_t*>(&vrai));
        } else {
            std::memcpy(static_cast<char*>(service) + 0x50, &vrai, sizeof(vrai));
        }
        if (!audioSnapshotMasterNeutralise) {
            audioSnapshotMasterNeutralise = true;
            LogVerbose("audio=master_snapshot_neutralized");
        }
        return;
    }
    reinterpret_cast<void (*)(void*, const void*)>(original)(service, methode);
}


void AppelAppliqueVolumesAudioEzn(void* service, const void* original, const void* methode) {
    int s = SESSION_INDETERMINEE;
    if (GetCurrentThreadId() == mainThread && service) {
        s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
        if (HoteUnityNeutre() && s == 0) return;
    }
    const auto avant = EntreContexteVisuel(s);
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(service, methode);
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


void AppelJoueMusiqueAudioEzn(void* service, void* guid, bool estAmbiance, const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread) {
        if (audioArretMoteurActif) return;
        if (service) {
            const int s = SessionDeEzn(service);
            EnregistreEznSession(service, s);
            if (EstSessionValide(s)) {
                if (EstChaineAudioNonVide(guid)) {
                    EnregistreGuidAudioSouhaite(s, guid, estAmbiance);
                }
                if (!EstSessionAudioActive(s)) {
                    void* champGuid = estAmbiance ? apiAudio.champGuidAmbianceEzn : apiAudio.champGuidMusiqueEzn;
                    if (EstChaineAudioNonVide(guid) && champGuid) {
                        apiAmorcage.ecritReference(service, champGuid, guid);
                    }
                    return;
                }
            }
        }
    }
    reinterpret_cast<void (*)(void*, void*, const void*)>(original)(service, guid, methode);
}


void AppelJouePisteAudioEzn(void* service, void* guid, bool estAmbiance, const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread) {
        if (audioArretMoteurActif) return;
        RememberTrackPlayer(estAmbiance, original, methode);
        if (service) {
            const int s = SessionDeEzn(service);
            EnregistreEznSession(service, s);
            const bool enJeu = EstSessionEnJeuEzn(service, s);
            // Learn the menu GUID before gameplay or during PlayMenuWhenDoneInit.
            if (!estAmbiance && EstChaineAudioNonVide(guid) && (dansAutomateAudioMenu || !enJeu)) {
                MetAJourGuidActifFmod(guidMenuMusiqueObserve, guid);
            }
            if (dansAutomateAudioMenu && !estAmbiance && enJeu) {
                return;
            }
            if (EstSessionValide(s)) {
                if (EstChaineAudioNonVide(guid)) {
                    EnregistreGuidAudioSouhaite(s, guid, estAmbiance);
                }
                if (!EstSessionAudioActive(s)) return;
            }
            AppliquePisteActiveFmod(service, guid, estAmbiance);
            return;
        }
    }
    reinterpret_cast<void (*)(void*, void*, const void*)>(original)(service, guid, methode);
}


void AppelSonsCarteAudioEzn(void* service, void* arg, const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread && service) {
        const int s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
        if (EstSessionValide(s) && !EstSessionAudioActive(s)) return;
    }
    reinterpret_cast<void (*)(void*, void*, const void*)>(original)(service, arg, methode);
}


void AppelSonsPositionAudioEzn(void* service, void* guid, void* position,
                               const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread && service) {
        const int s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
        if (EstSessionValide(s) && !EstSessionAudioActive(s)) return;
    }
    reinterpret_cast<void (*)(void*, void*, void*, const void*)>(original)(service, guid, position, methode);
}


void AppelAutomateSonEventEzn(void* automate, const void* original, const void* methode) {
    int s = SESSION_INDETERMINEE;
    if (GetCurrentThreadId() == mainThread && automate) {
        void* service = nullptr;
        std::memcpy(&service, static_cast<const char*>(automate) + 0x20, sizeof(service));
        s = SessionDeEzn(service);
        EnregistreEznSession(service, s);
    }
    const auto avant = EntreContexteVisuel(s);
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(automate, methode);
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


void AppelAutomateSonAnimeEzn(void* automate, const void* original, const void* methode) {
    // Animator2D invokes a static delegate outside the view context. Resolve the session
    // from the emitter's scene (+0x38) before assigning the coroutine receiver (+0x20).
    int s = SESSION_INDETERMINEE;
    if (GetCurrentThreadId() == mainThread && automate) {
        void* service = nullptr;
        void* emitter = nullptr;
        std::memcpy(&service, static_cast<const char*>(automate) + 0x20, sizeof(service));
        std::memcpy(&emitter, static_cast<const char*>(automate) + 0x38, sizeof(emitter));
        if (emitter && apiMondePrete) {
            void* obj = apiMonde.objetComposant(emitter, nullptr);
            if (vueApi.isAlive(obj, nullptr)) {
                const int sEmitter = SessionDeScene(apiMonde.sceneObjet(obj, nullptr));
                if (EstSessionSecondaire(sEmitter)) {
                    if (void* eznCible = AudioHandleTarget(audioSessions[sEmitter].serviceHandle)) {
                        if (eznCible != service) {
                            if (apiCompositionVuePrete && apiCompositionVue.ecritElement) {
                                apiCompositionVue.ecritElement(
                                    automate,
                                    reinterpret_cast<void**>(static_cast<char*>(automate) + 0x20),
                                    eznCible);
                            } else {
                                std::memcpy(static_cast<char*>(automate) + 0x20, &eznCible, sizeof(eznCible));
                            }
                            if (!audioSonAnimeRerouteObserve) {
                                audioSonAnimeRerouteObserve = true;
                                LogVerbose("audio=animated_sound_rerouted");
                            }
                        }
                        s = sEmitter;
                    }
                } else if (sEmitter == 0) {
                    s = 0;
                }
            }
        }
        if (!EstSessionValide(s)) {
            s = SessionDeEzn(service);
            EnregistreEznSession(service, s);
        }
    }
    const auto avant = EntreContexteVisuel(s);
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(automate, methode);
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


std::uintptr_t AppelJoueSonEventBbsz(void* guid, void* transform, void* outEvent, void* automate,
                                     const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread && automate) {
        void* service = nullptr;
        // PlaySoundEventInstance stores the source at +0x28 (1 for PlaySound, 0 for
        // RequestAnimatedSound) and the independent playWhenUnfocused flag at +0x29.
        std::uint8_t playWhenUnfocused = 0;
        std::memcpy(&service, static_cast<const char*>(automate) + 0x20, sizeof(service));
        std::memcpy(&playWhenUnfocused, static_cast<const char*>(automate) + 0x29, sizeof(playWhenUnfocused));
        int s = SessionDeEzn(service);
        if (!EstSessionValide(s)) s = sessionVisuelle;
        const bool estActif = EstSessionAudioActive(s);
        const bool partage = MondeSecondaireActif() && EstSessionValide(s);
        const bool bloque = audioArretMoteurActif || (HoteUnityNeutre() && s == 0)
            || (partage && !estActif && playWhenUnfocused == 0);
        if (bloque) {
            if (outEvent) {
                std::uint64_t zero = 0;
                std::memcpy(outEvent, &zero, sizeof(zero));
            }
            return 0;
        }

        // A focus switch can replay alerts already heard in another window.
        if (partage && EstChaineAudioNonVide(guid)) {
            const ULONGLONG maintenant = GetTickCount64();
            const auto fenetreMs = audioFocus.DuplicateWindowMs(estActif, maintenant);
            if (fenetreMs != 0 && audioEvents.SuppressDuplicate(s, maintenant, fenetreMs, [guid](void* handle) {
                    return ChainesAudioEgales(vueApi.target(handle), guid);
                })) {
                static bool doublonFiltreObserve = false;
                if (!doublonFiltreObserve) {
                    doublonFiltreObserve = true;
                    LogVerbose("audio=duplicate_sound_filtered");
                }
                if (outEvent) {
                    std::uint64_t zero = 0;
                    std::memcpy(outEvent, &zero, sizeof(zero));
                }
                return 0;
            }
            if (void* evicted = audioEvents.Remember(s, maintenant, vueApi.keep(guid, false))) {
                vueApi.release(evicted);
            }
        }
    }
    return reinterpret_cast<bool (*)(void*, void*, void*, const void*)>(original)(guid, transform, outEvent, methode);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
