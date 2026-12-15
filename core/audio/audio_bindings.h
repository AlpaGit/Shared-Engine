#pragma once

#include "runtime/runtime_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

struct ApiAudio {
    void* classeAudioManager;
    void* classeEzn;
    void* champBusEzn;
    void* champAmbianceEzn;      // Active ambience instance (8 bytes)
    void* champMusiqueEzn;       // Active music instance (8 bytes)
    void* champPlaylistEzn;      // Current PlaylistSet
    void* champDguoEzn;          // Service mute flag
    void* champIsMasterEyo;      // Audio master flag
    void* champGuidMusiqueEzn;   // Music GUID string
    void* champGuidAmbianceEzn;  // Ambience GUID string
    void* champPlaylistMusique;  // PlaylistSet.musicPlaylist
    void* champPlaylistAmbiance; // PlaylistSet.ambiantPlaylist
    void* champPlaylistSnapshot; // PlaylistSet.snapshot
    void* champPlaylistGuid;     // Playlist.fmodEventGuid
    int (*getStatus)(const void*);
    bool (*getAutoMute)(const void*);
    bool (*mute)(bool, const void*);
    void (*pause)(bool, const void*);
    bool (*tryGetMute)(std::uint8_t*, const void*);
    void (*releaseMusicInstance)(std::uint64_t, const void*);
    void (*appliqueVolumesEzn)(void*, const void*);
    void (*appliquePlaylistEzn)(void*, void*, bool, const void*);
    void (*stopSonsLocalisesEzn)(void*, const void*);
    void* (*arrayGetEnumerator)(void*, const void*);
    void* tableauVideHandle;
};

inline ApiAudio apiAudio{};
inline bool apiAudioPrete = false;

bool LieApiAudio(HMODULE jeu);

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
