#include "audio_playback.h"
#include "audio_fmod.h"
#include "audio_bindings.h"
#include "presentation/view_api.h"
#include "sessions/session_state.h"
#include "world/world_state.h"
#include <cstdio>
#include <utility>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

const void* fnPlayMusicInnerEzn = nullptr;
const void* methodePlayMusicInnerEzn = nullptr;
const void* fnPlayAmbInnerEzn = nullptr;
const void* methodePlayAmbInnerEzn = nullptr;
const void* fnReleaseMusicInstanceOrig = nullptr;
const void* methodeReleaseMusicInstanceOrig = nullptr;
std::uint64_t fmodMusiqueActiveInst = 0;
void* fmodMusiqueActiveGuid = nullptr;
std::uint64_t fmodAmbianceActiveInst = 0;
void* fmodAmbianceActiveGuid = nullptr;
bool audioAutoriseReleaseInterne = false;
int nbLogsPisteAudio = 0;

void ExtraitPrefixeGuidAudio(void* str, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!str) {
        _snprintf_s(out, cap, _TRUNCATE, "null");
        return;
    }
    if (!apiMondePrete || !apiMonde.longueurChaine || !il2cppStringChars) {
        _snprintf_s(out, cap, _TRUNCATE, "?");
        return;
    }
    const int len = apiMonde.longueurChaine(str);
    if (len <= 0 || len > 128) {
        _snprintf_s(out, cap, _TRUNCATE, "len=%d", len);
        return;
    }
    const wchar_t* chars = il2cppStringChars(str);
    if (!chars) return;
    size_t n = 0;
    for (int i = 0; i < len && n + 1 < cap && n < 12; ++i) {
        const wchar_t c = chars[i];
        out[n++] = (c >= 32 && c < 127) ? static_cast<char>(c) : '?';
    }
    out[n] = '\0';
}

void LibereInstanceFmodDirecte(std::uint64_t inst) {
    if (inst == 0) return;
    const bool prev = audioAutoriseReleaseInterne;
    audioAutoriseReleaseInterne = true;
    __try {
        if (fnReleaseMusicInstanceOrig) {
            reinterpret_cast<void (*)(std::uint64_t, const void*)>(fnReleaseMusicInstanceOrig)(
                inst, methodeReleaseMusicInstanceOrig);
        } else if (apiAudio.releaseMusicInstance) {
            apiAudio.releaseMusicInstance(inst, nullptr);
        }
    } __finally {
        audioAutoriseReleaseInterne = prev;
    }
}

} // namespace

namespace audio {

void* AudioHandleTarget(void* handle) {
    return handle ? vueApi.target(handle) : nullptr;
}

void ReleaseAudioHandle(void*& handle) {
    if (handle) vueApi.release(std::exchange(handle, nullptr));
}

int SessionDeEzn(void* service) {
    if (!service || !apiAudioPrete || !apiAudio.champBusEzn) return SESSION_INDETERMINEE;
    void* bus = nullptr;
    api.fieldGetValue(service, apiAudio.champBusEzn, &bus);
    if (!bus) return SESSION_INDETERMINEE;
    return SessionDuBusVisuel(bus);
}

bool ChainesAudioEgales(void* a, void* b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return apiAmorcagePrete && apiAmorcage.chainesEgales
        && apiAmorcage.chainesEgales(a, b, nullptr);
}

bool EstChaineAudioNonVide(void* s) {
    if (!s) return false;
    if (apiMondePrete && apiMonde.longueurChaine) {
        return apiMonde.longueurChaine(s) > 0;
    }
    return true;
}

void MetAJourGuidActifFmod(void*& handle, void* guid) {
    if (AudioHandleTarget(handle) == guid) return;
    ReleaseAudioHandle(handle);
    if (guid) {
        handle = vueApi.keep(guid, false);
    }
}

void RememberTrackPlayer(bool ambience, const void* original, const void* method) {
    auto& player = ambience ? fnPlayAmbInnerEzn : fnPlayMusicInnerEzn;
    auto& metadata = ambience ? methodePlayAmbInnerEzn : methodePlayMusicInnerEzn;
    if (!player) {
        player = original;
        metadata = method;
    }
}

bool HasTrackPlayer() { return fnPlayMusicInnerEzn || fnPlayAmbInnerEzn; }
bool MusicPlaying() { return fmodMusiqueActiveInst != 0; }
bool AmbiencePlaying() { return fmodAmbianceActiveInst != 0; }
void* ActiveMusicGuid() { return AudioHandleTarget(fmodMusiqueActiveGuid); }

// Each FMOD track is shared. Reusing its handle avoids restarting playback.
// Return true only when playback changes.
bool AppliquePisteActiveFmod(void* ezn, void* guid, bool estAmbiance) {
    std::uint64_t& activeInst = estAmbiance ? fmodAmbianceActiveInst : fmodMusiqueActiveInst;
    void*& activeGuidHandle = estAmbiance ? fmodAmbianceActiveGuid : fmodMusiqueActiveGuid;
    void* champInst = estAmbiance ? apiAudio.champAmbianceEzn : apiAudio.champMusiqueEzn;
    void* champGuid = estAmbiance ? apiAudio.champGuidAmbianceEzn : apiAudio.champGuidMusiqueEzn;
    const void* fnPlay = estAmbiance ? fnPlayAmbInnerEzn : fnPlayMusicInnerEzn;
    const void* methodePlay = estAmbiance ? methodePlayAmbInnerEzn : methodePlayMusicInnerEzn;

    void* activeGuid = activeGuidHandle ? vueApi.target(activeGuidHandle) : nullptr;
    const bool guidNonVide = EstChaineAudioNonVide(guid);
    if (guidNonVide && activeInst != 0 && ChainesAudioEgales(activeGuid, guid)) {
        if (ezn && champInst) {
            std::uint64_t copie = activeInst;
            apiAmorcage.ecritChamp(ezn, champInst, &copie);
        }
        if (ezn && champGuid) {
            apiAmorcage.ecritReference(ezn, champGuid, activeGuid);
        }
        return false;
    }

    const std::uint64_t oldInst = activeInst;
    if (!guidNonVide) {
        activeInst = 0;
        MetAJourGuidActifFmod(activeGuidHandle, nullptr);
        if (oldInst != 0) LibereInstanceFmodDirecte(oldInst);
        if (ezn && champInst) {
            std::uint64_t zero = 0;
            apiAmorcage.ecritChamp(ezn, champInst, &zero);
        }
        if (ezn && champGuid) {
            apiAmorcage.ecritReference(ezn, champGuid, nullptr);
        }
        return oldInst != 0;
    }

    if (!ezn || !fnPlay) return false;
    if (champGuid) {
        apiAmorcage.ecritReference(ezn, champGuid, guid);
    }
    // Retaining the new track may release the last reference to the old GUID.
    const bool logMusic = !estAmbiance && nbLogsPisteAudio < 16;
    char gOld[20]{};
    if (logMusic) ExtraitPrefixeGuidAudio(activeGuid, gOld, sizeof(gOld));
    reinterpret_cast<void (*)(void*, void*, const void*)>(fnPlay)(ezn, guid, methodePlay);
    std::uint64_t newInst = 0;
    if (champInst) {
        api.fieldGetValue(ezn, champInst, &newInst);
    }
    if (newInst != 0) {
        activeInst = newInst;
        MetAJourGuidActifFmod(activeGuidHandle, guid);
        if (oldInst != 0 && oldInst != newInst) {
            LibereInstanceFmodDirecte(oldInst);
        }
    }
    if (logMusic) {
        ++nbLogsPisteAudio;
        char gNew[20]{};
        ExtraitPrefixeGuidAudio(guid, gNew, sizeof(gNew));
        const int sLog = SessionDeEzn(ezn);
        char msg[192]{};
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    "audio=music_track session=%c old=%s(%llu) new=%s(%llu)",
                    EstSessionValide(sLog) ? LettreSession(sLog) : '?',
                    gOld, static_cast<unsigned long long>(oldInst),
                    gNew, static_cast<unsigned long long>(newInst));
        LogVerbose(msg);
    }
    return newInst != 0;
}

void StopActiveTracks() {
    if (fmodMusiqueActiveInst != 0) {
        const std::uint64_t inst = fmodMusiqueActiveInst;
        fmodMusiqueActiveInst = 0;
        MetAJourGuidActifFmod(fmodMusiqueActiveGuid, nullptr);
        LibereInstanceFmodDirecte(inst);
    }
    if (fmodAmbianceActiveInst != 0) {
        const std::uint64_t inst = fmodAmbianceActiveInst;
        fmodAmbianceActiveInst = 0;
        MetAJourGuidActifFmod(fmodAmbianceActiveGuid, nullptr);
        LibereInstanceFmodDirecte(inst);
    }
}

} // namespace audio

std::uintptr_t AppelLibereMusiqueAudio(std::uint64_t instance, const void* original, const void* methode) {
    if (GetCurrentThreadId() == mainThread) {
        if (!fnReleaseMusicInstanceOrig) {
            fnReleaseMusicInstanceOrig = original;
            methodeReleaseMusicInstanceOrig = methode;
        }
        if (instance == 0) return 0;
        if (!audioAutoriseReleaseInterne
            && (instance == fmodMusiqueActiveInst || instance == fmodAmbianceActiveInst)) {
            return 1;
        }
    }
    return reinterpret_cast<std::uint8_t (*)(std::uint64_t, const void*)>(original)(instance, methode);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
