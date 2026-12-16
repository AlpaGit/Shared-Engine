#include "session_cleanup_policy.h"
#include "session_state.h"
#include "presentation/view_state.h"
#include "sessions/ui_state.h"
#include "world/world_state.h"
#include <array>
#include <cstring>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void AppelEvenementReseau(void* bus, void* type, void* message, void* gyg, void* gyh, const void* original) {
    int session = SessionDuBusVisuel(bus);
    if (session != SESSION_INDETERMINEE && api.objectGetClass(bus) != apiInterface.classeBus) {
        session = SESSION_INDETERMINEE;
    }
    static thread_local int profondeurNetGzk = 0;
    const bool compteNet = GetCurrentThreadId() == mainThread && profondeurNetGzk == 0;
    const std::uint64_t tNet = compteNet ? PerfHorloge() : 0;
    if (GetCurrentThreadId() == mainThread) ++profondeurNetGzk;
    const auto avant = EntreContexteVisuel(session, OrigineBascule::EvenementReseau);
    __try {
        static bool journaliseB = false;
        if (EstSessionSecondaire(session) && !journaliseB) {
            journaliseB = true;
            LogVerbose("network=event_isolated");
        }
        reinterpret_cast<void (*)(void*, void*, void*, void*, void*, const void*)>(original)(
            bus, type, message, gyg, gyh, nullptr);
    } __finally {
        QuitteContexteVisuel(avant);
        if (GetCurrentThreadId() == mainThread && profondeurNetGzk > 0) --profondeurNetGzk;
        if (compteNet) PerfAjouteSection(SectionPerf::NetGzk, tNet);
        if (tNet && PerfActif()) {
            const char* nomMsg = message ? api.classGetName(api.objectGetClass(message)) : "?";
            PerfNoteOperationLente("net_evt", session, nomMsg, tNet, 15);
        }
    }
}


namespace {

struct FileReseauDifferee {
    void* busHandle;
    bool pauseParNous;
    int trameDebut;
};

std::array<FileReseauDifferee, MAX_SESSIONS> filesReseauDifferees{};
int trameBudgetNetGzk = -1;
std::uint64_t ticksNetGzkTrame = 0;
std::uint64_t seuilBudgetNetTicks = 0;
int curseurDrainReseau = 1;
bool drainReseauForceEnCours = false;

void ActualiseBudgetNetGzk(int trame) {
    if (seuilBudgetNetTicks == 0) {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        // Keep secondary network bursts under 2 ms/frame so group movements spread across frames
        // instead of stacking multi-session skin/entity updates in a single frame.
        seuilBudgetNetTicks = (freq.QuadPart > 0)
            ? (static_cast<std::uint64_t>(freq.QuadPart) * 2ULL / 1000ULL)
            : 20000ULL;
    }
    if (trame >= 0 && trame != trameBudgetNetGzk) {
        trameBudgetNetGzk = trame;
        ticksNetGzkTrame = 0;
    }
}

void AppelleRepriseBusSecurisee(void* bus) {
    const bool avantForce = drainReseauForceEnCours;
    drainReseauForceEnCours = true;
    __try {
        apiInterface.reprendBusReseau(bus, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    drainReseauForceEnCours = avantForce;
}

} // namespace


void LibereFileReseauDifferee(int s) {
    if (!EstSessionSecondaire(s)) return;
    auto& dif = filesReseauDifferees[s];
    if (dif.pauseParNous) {
        dif.pauseParNous = false;
        void* bus = dif.busHandle ? vueApi.target(dif.busHandle) : nullptr;
        if (bus && apiInterfacePrete && apiInterface.champPauseCountBus && apiAmorcagePrete
            && api.objectGetClass(bus) == apiInterface.classeBus) {
            std::int32_t pauseCount = 0;
            api.fieldGetValue(bus, apiInterface.champPauseCountBus, &pauseCount);
            if (pauseCount > 0 && pauseCount < 64) {
                --pauseCount;
                apiAmorcage.ecritChamp(bus, apiInterface.champPauseCountBus, &pauseCount);
            }
        }
    }
    if (dif.busHandle) {
        vueApi.release(dif.busHandle);
        dif.busHandle = nullptr;
    }
    dif.trameDebut = -1;
}


void DraineFilesReseauDifferees() {
    if (!apiInterfacePrete || !apiInterface.reprendBusReseau || !apiMondePrete
        || GetCurrentThreadId() != mainThread) {
        return;
    }
    const int trameNow = apiMonde.trame ? apiMonde.trame() : -1;
    ActualiseBudgetNetGzk(trameNow);
    const int focus = SessionFenetrePremierPlan();
    int reprisesArrierePlan = 0;

    auto draineUn = [&](int s, bool force) -> bool {
        auto& dif = filesReseauDifferees[s];
        if (!dif.pauseParNous) return false;
        void* bus = dif.busHandle ? vueApi.target(dif.busHandle) : nullptr;
        if (!bus || amorcages[s].etat == EtatAmorcage::Termine
            || amorcages[s].etat == EtatAmorcage::AArreter
            || api.objectGetClass(bus) != apiInterface.classeBus) {
            LibereFileReseauDifferee(s);
            return false;
        }
        const int age = (trameNow >= 0 && dif.trameDebut >= 0) ? (trameNow - dif.trameDebut) : 8;
        const NetworkDrainDecision drainDecision{
            force,
            age,
            ticksNetGzkTrame >= seuilBudgetNetTicks,
            reprisesArrierePlan,
        };
        if (!ShouldDrainDeferredNetworkSession(drainDecision)) {
            return false;
        }
        dif.pauseParNous = false;
        dif.trameDebut = -1;
        const std::uint64_t ticksAvant = ticksNetGzkTrame;
        const std::uint64_t tReprise = PerfHorloge();
        const auto avant = EntreContexteVisuel(s, OrigineBascule::AutomateReseau);
        __try {
            AppelleRepriseBusSecurisee(bus);
        } __finally {
            QuitteContexteVisuel(avant);
            const std::uint64_t fin = PerfHorloge();
            if (trameNow >= 0 && trameNow == trameBudgetNetGzk && fin > tReprise) {
                const std::uint64_t mesure = ticksAvant + (fin - tReprise);
                if (mesure > ticksNetGzkTrame) ticksNetGzkTrame = mesure;
            }
        }
        if (!force) ++reprisesArrierePlan;
        return true;
    };

    // Drain the foreground view before applying the background budget.
    if (EstSessionSecondaire(focus) && filesReseauDifferees[focus].pauseParNous) {
        draineUn(focus, true);
    }
    for (int step = 0; step < MAX_SECONDAIRES; ++step) {
        const int s = 1 + ((curseurDrainReseau - 1 + step) % MAX_SECONDAIRES);
        if (draineUn(s, false)) {
            curseurDrainReseau = 1 + (s % MAX_SECONDAIRES);
        }
    }
}


void AppelAutomateReseauGzk(void* cible, AppelSession appel, const void* original, const void* methode) {
    if (GetCurrentThreadId() != mainThread || !apiInterfacePrete || !cible) {
        reinterpret_cast<void (*)(void*, const void*)>(original)(cible, methode);
        return;
    }
    void* bus = cible;
    if (appel == AppelSession::AutomateReseauGzk10) {
        std::memcpy(&bus, static_cast<const char*>(cible) + 0x10, sizeof(bus));
    } else if (appel == AppelSession::AutomateReseauGzk18) {
        std::memcpy(&bus, static_cast<const char*>(cible) + 0x18, sizeof(bus));
    }
    int session = SessionDuBusVisuel(bus);
    if (session != SESSION_INDETERMINEE && api.objectGetClass(bus) != apiInterface.classeBus) {
        session = SESSION_INDETERMINEE;
    }
    static thread_local int profondeurAutomateNet = 0;
    const bool compteNet = profondeurAutomateNet == 0;
    const int trameNow = (compteNet && apiMondePrete && apiMonde.trame) ? apiMonde.trame() : -1;
    if (compteNet) {
        ActualiseBudgetNetGzk(trameNow);
        // The native pause counter preserves FIFO order until a later frame drains the bus.
        // Only active background maps are eligible. Login messages are order-sensitive.
        const bool estSecondaire = EstSessionSecondaire(session);
        const NetworkThrottleDecision decision{
            MondeSecondaireActif(),
            drainReseauForceEnCours,
            estSecondaire,
            estSecondaire && mondes[session].affiche,
            estSecondaire && rendusSessions[session].proprietaireCarte
                && vueApi.target(rendusSessions[session].proprietaireCarte) != nullptr,
            estSecondaire && amorcages[session].etat == EtatAmorcage::EnService,
            session == SessionFenetrePremierPlan(),
            ticksNetGzkTrame >= seuilBudgetNetTicks,
        };
        if (ShouldThrottleSecondaryNetworkBurst(decision)
            && apiInterface.reprendBusReseau && apiInterface.champPauseCountBus && apiAmorcagePrete && bus
            && (appel == AppelSession::AutomateReseauGzk18 || appel == AppelSession::AutomateReseauGzk10)) {
            auto& dif = filesReseauDifferees[session];
            if (!dif.pauseParNous) {
                std::int32_t pauseCount = 0;
                api.fieldGetValue(bus, apiInterface.champPauseCountBus, &pauseCount);
                if (pauseCount >= 0 && pauseCount < 64) {
                    ++pauseCount;
                    apiAmorcage.ecritChamp(bus, apiInterface.champPauseCountBus, &pauseCount);
                    if (!dif.busHandle || vueApi.target(dif.busHandle) != bus) {
                        if (dif.busHandle) vueApi.release(dif.busHandle);
                        dif.busHandle = vueApi.keepWeak(bus, false);
                    }
                    dif.pauseParNous = true;
                    dif.trameDebut = trameNow;
                    static bool etalementJournalise = false;
                    if (!etalementJournalise) {
                        etalementJournalise = true;
                        LogVerbose("network=packet_pacing_active");
                    }
                }
            }
        }
    }
    const std::uint64_t tNet = compteNet ? PerfHorloge() : 0;
    ++profondeurAutomateNet;
    const auto avant = EntreContexteVisuel(session, OrigineBascule::AutomateReseau);
    __try {
        static bool journaliseB = false;
        if (EstSessionSecondaire(session) && !journaliseB) {
            journaliseB = true;
            LogVerbose("network=bus_task_isolated");
        }
        reinterpret_cast<void (*)(void*, const void*)>(original)(cible, methode);
    } __finally {
        QuitteContexteVisuel(avant);
        if (profondeurAutomateNet > 0) --profondeurAutomateNet;
        if (compteNet) {
            const std::uint64_t fin = PerfHorloge();
            PerfAjouteSection(SectionPerf::NetGzk, tNet);
            if (trameNow >= 0 && trameNow == trameBudgetNetGzk && fin > tNet) {
                ticksNetGzkTrame += (fin - tNet);
            }
        }
    }
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
