#pragma once

#include <cstdint>

namespace shared_engine {

void SynchroniseAudioFocus(int focus, std::uint64_t nowMs);
void ReappliqueVolumesAudioSession(int session);
void CoupeAudioSessionFermee(int session);
void RelacheServiceAudioSession(int session);
void CoupeAudioArretMoteur();

void AppelFocusAudioApplication(void* source, bool aLeFocus, const void* original, const void* methode);
void AppelPauseAudioApplication(void* source, bool enPause, const void* original, const void* methode);
void AppelAutoMuteAudioInactif(bool valeur, const void* original, const void* methode);
std::uintptr_t AppelInitAudioManager(void* settings, void* runtimeSettings, const void* original, const void* methode);
void AppelAutomateAudioInitEzn(void* automate, const void* original, const void* methode);
void AppelAutomateAudioInitEzn10(void* automate, const void* original, const void* methode);
void AppelAutomateAudioMenuEzn(void* automate, const void* original, const void* methode);
void AppelVolumeGlobalAudioEzn(void* service, void* message, const void* original, const void* methode);
void AppelAudioMasterEyo(void* service, const void* original, const void* methode);
void AppelAppliqueVolumesAudioEzn(void* service, const void* original, const void* methode);
void AppelJoueMusiqueAudioEzn(void* service, void* guid, bool estAmbiance, const void* original, const void* methode);
void AppelJouePisteAudioEzn(void* service, void* guid, bool estAmbiance, const void* original, const void* methode);
std::uintptr_t AppelLibereMusiqueAudio(std::uint64_t instance, const void* original, const void* methode);
void AppelSonsCarteAudioEzn(void* service, void* arg, const void* original, const void* methode);
void AppelSonsPositionAudioEzn(void* service, void* guid, void* position, const void* original, const void* methode);
void AppelAutomateSonEventEzn(void* automate, const void* original, const void* methode);
void AppelAutomateSonAnimeEzn(void* automate, const void* original, const void* methode);
std::uintptr_t AppelJoueSonEventBbsz(void* guid, void* transform, void* outEvent, void* automate,
                                    const void* original, const void* methode);

} // namespace shared_engine
