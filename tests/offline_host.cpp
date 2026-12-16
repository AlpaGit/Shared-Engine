#include "host/host_hooks.h"
#include <cstdlib>
#include <iostream>

namespace shared_engine {

[[noreturn]] static void UnexpectedHostCall(const char* function) {
    std::cerr << "Unexpected host call: " << function << '\n';
    std::exit(EXIT_FAILURE);
}

static HWND surface{};

void SetOfflineSurface(HWND window) { surface = window; }

const HostConfig& GetHostConfig() {
    static const HostConfig config = [] {
        HostConfig value{};
        value.secondaryWindowClass = L"SharedEngine.OfflineSecondary";
        return value;
    }();
    return config;
}

void OnHotAttachServerStarted() { UnexpectedHostCall(__func__); }
bool IsAuthorizedHotAttachClientExe(const wchar_t*, const wchar_t*) { UnexpectedHostCall(__func__); }
bool HasExtraSecondarySessionEnv() { UnexpectedHostCall(__func__); }
void ReadHostSecondarySessionsFromEnv() { UnexpectedHostCall(__func__); }

bool HoteUnityNeutre() {
    if (!surface) UnexpectedHostCall(__func__);
    return true;
}
bool ValidationMoteurNeutre() { UnexpectedHostCall(__func__); }
void ObserveDemarrageMoteurNeutre() { UnexpectedHostCall(__func__); }
HWND SurfaceHoteUnity() {
    if (!surface) UnexpectedHostCall(__func__);
    return surface;
}
bool PrepareSurfaceHoteUnity() { UnexpectedHostCall(__func__); }
void AvanceHoteUnityNeutre() { UnexpectedHostCall(__func__); }
void SignaleFermetureHoteUnityNeutre(int) { UnexpectedHostCall(__func__); }
int ReadRequestedAccountRevision() { UnexpectedHostCall(__func__); }

bool LieApiComptes(HMODULE) { UnexpectedHostCall(__func__); }
int CompteDuBus(void*) { UnexpectedHostCall(__func__); }
bool LoadAddedAccountProfile(int, const AddedAccountLaunch&) { UnexpectedHostCall(__func__); }
bool ChargeContextesComptes() { UnexpectedHostCall(__func__); }
bool ReadPendingAccounts(std::uint16_t&, AddedAccountLaunch*) { UnexpectedHostCall(__func__); }
bool PrepareReseauSecondaire() { UnexpectedHostCall(__func__); }
void OnSessionSlotClosed(int) { UnexpectedHostCall(__func__); }
void* ConfigurationEnCache(void*) { UnexpectedHostCall(__func__); }
void RattacheReseauChat(void*, int) { UnexpectedHostCall(__func__); }
void AppelUrlVideoPartagee(void*, void*, const void*, const void*) { UnexpectedHostCall(__func__); }
std::uintptr_t AppelHttpCompte(void*, std::uintptr_t, void*, AppelSession, const void*, const void*, void*) {
    UnexpectedHostCall(__func__);
}
std::uintptr_t AppelRequeteWebPartagee(void*, const void*, const void*) { UnexpectedHostCall(__func__); }
std::uintptr_t AppelConfiguration(void*, void*, AppelSession, const void*, const void*) { UnexpectedHostCall(__func__); }
std::uintptr_t AppelCompte(void*, std::uintptr_t, void*, AppelSession, const void*, const void*, void*) {
    UnexpectedHostCall(__func__);
}

} // namespace shared_engine
