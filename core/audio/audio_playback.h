#pragma once

namespace shared_engine::audio {

void* AudioHandleTarget(void* handle);
void ReleaseAudioHandle(void*& handle);
int SessionDeEzn(void* service);
bool ChainesAudioEgales(void* a, void* b);
bool EstChaineAudioNonVide(void* s);
void MetAJourGuidActifFmod(void*& handle, void* guid);

void RememberTrackPlayer(bool ambience, const void* original, const void* method);
bool HasTrackPlayer();
bool MusicPlaying();
bool AmbiencePlaying();
void* ActiveMusicGuid();
bool AppliquePisteActiveFmod(void* service, void* guid, bool ambience);
void StopActiveTracks();

} // namespace shared_engine::audio
