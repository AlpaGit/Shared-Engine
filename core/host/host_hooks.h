#pragma once
// The host supplies these services at link time.
#include <cstdint>
#include <windows.h>

namespace shared_engine {

enum class AppelSession : unsigned;
struct AddedAccountLaunch;

struct HostConfig {
    const wchar_t* hotAttachPipeName;
    const wchar_t* hotAttachMutexName;
    const char* hotAttachEnvVarA;
    const wchar_t* hotAttachEnvVarW;
    const wchar_t* perfTelemetryEnvVarW;
    bool perfOptInByDefault;
    const wchar_t* secondaryWindowClass;
    const char* inputMouseLayoutName;
    const char* inputMouseLayoutJson;
    const char* inputKeyboardLayoutName;
    const char* inputKeyboardLayoutJson;
    const wchar_t* journalFilenameFmt;
    const wchar_t* perfFilenameFmt;
    HANDLE (*openProcessLog)(HMODULE, const wchar_t*) noexcept = nullptr;
    bool timestampLogEvents = false;
};

const HostConfig& GetHostConfig();

// Host lifetime and hot attach.
void OnHotAttachServerStarted();
bool IsAuthorizedHotAttachClientExe(const wchar_t* fullPath, const wchar_t* hostDirectory);
bool HasExtraSecondarySessionEnv();
void ReadHostSecondarySessionsFromEnv();

// Render host lifetime and windows.
bool HoteUnityNeutre();
bool ValidationMoteurNeutre();
void ObserveDemarrageMoteurNeutre();
HWND SurfaceHoteUnity();
bool PrepareSurfaceHoteUnity();
void AvanceHoteUnityNeutre();
void SignaleFermetureHoteUnityNeutre(int s);
int ReadRequestedAccountRevision();

// Session and network services.
bool LieApiComptes(HMODULE game);
int CompteDuBus(void* bus);
bool LoadAddedAccountProfile(int slot, const AddedAccountLaunch& account);
bool ChargeContextesComptes();
bool ReadPendingAccounts(std::uint16_t& outSlotMask, AddedAccountLaunch* outAccounts);
bool PrepareReseauSecondaire();
void OnSessionSlotClosed(int s);
void* ConfigurationEnCache(void* url);
void RattacheReseauChat(void* connexion, int compte);
void AppelUrlVideoPartagee(void* composant, void* url, const void* original, const void* methode);
std::uintptr_t AppelHttpCompte(void* argument, std::uintptr_t suivant, void* proprietaire, AppelSession appel,
                               const void* original, const void* methode, void* troisieme);
std::uintptr_t AppelRequeteWebPartagee(void* url, const void* original, const void* methode);
std::uintptr_t AppelConfiguration(void* argument, void* proprietaire, AppelSession appel,
                                  const void* original, const void* methode);
std::uintptr_t AppelCompte(void* argument, std::uintptr_t suivant, void* proprietaire, AppelSession appel,
                           const void* original, const void* methode, void* troisieme);

} // namespace shared_engine
