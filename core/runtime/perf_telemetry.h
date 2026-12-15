#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <windows.h>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

enum class SectionPerf : std::size_t {
    BasculeStatiques = 0,
    BasculeFabrique,
    BasculeSouris,
    BasculeTotale,
    SynchroCouchesB,
    SynchroPoolA,
    SelectionCellules,
    MondePhysique,
    TickB,
    RenduCameraA,
    RenduCameraB,
    RenduPanneauB,
    CompositeurA,
    CompositeurB,
    SynchroEntitesActives,
    MapLoad,
    DeferredPopulation,
    UiLoad,
    NetGzk,
    EntPop,
    AssetCleanup,
    PreFrame,
    PresentViews,
    Nombre
};

enum class OrigineBascule : std::size_t {
    CycleCompositeur = 0,
    EvenementLocal,
    EvenementReseau,
    AutomateReseau,
    MiseAJourCarte,
    RenduCamera,
    PointeurUi,
    SelectionCellules,
    Combat,
    Autres,
    Nombre
};

enum class OrigineSynchroCouches : std::size_t {
    SceneActive = 0,
    RacineCarte,
    AutomateCarte,
    InstanceVue,
    EntiteB,
    Timer500ms,
    Nombre
};

inline std::uint64_t PerfHorloge() {
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<std::uint64_t>(c.QuadPart);
}

void PerfInitialise();
void PerfFerme();
bool PerfActif() noexcept;
void PerfDebutTrame(char focusLettre, int nbFenetres, int nbVisibles, int cadenceCible, int vsync);
void PerfAjouteSection(SectionPerf section, std::uint64_t debutTicks);
void PerfNoteOperationLente(const char* phase, int session, const char* detail,
                            std::uint64_t debutTicks, std::uint32_t seuilMs = 15);
void PerfCompteBascule(OrigineBascule origine);
void PerfCompteSynchroCouches(OrigineSynchroCouches origine);
void PerfEnregistreRenderThreadD3D12(std::uint64_t totalTicks, std::uint64_t presentTicks);
void PerfEnregistreSkipD3D12(bool gpuBusy = false);

struct GardeSectionPerf {
    SectionPerf section;
    std::uint64_t debut;
    bool actif;

    explicit GardeSectionPerf(SectionPerf s, bool active = true)
        : section(s), debut(active ? PerfHorloge() : 0), actif(active) {}
    ~GardeSectionPerf() {
        if (actif) PerfAjouteSection(section, debut);
    }
    GardeSectionPerf(const GardeSectionPerf&) = delete;
    GardeSectionPerf& operator=(const GardeSectionPerf&) = delete;
};

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
