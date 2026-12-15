#include "world/map_state.h"
#include "host/host_hooks.h"
#include "log_files.h"
#include "perf_telemetry.h"
#include "performance_metrics.h"
#include "frame_diagnostics.h"
#include "retention.h"
#include "stall_sampler.h"
#include "shared_core_build_generated.h"
#include <algorithm>
#include <cstdio>
#include <psapi.h>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

constexpr std::size_t NB_SECTIONS = static_cast<std::size_t>(SectionPerf::Nombre);
constexpr std::size_t NB_ORIGINES_BASCULE = static_cast<std::size_t>(OrigineBascule::Nombre);
constexpr std::size_t NB_ORIGINES_SYNCHRO = static_cast<std::size_t>(OrigineSynchroCouches::Nombre);
constexpr std::uint64_t SEUIL_PIC_US = 28000;
constexpr std::uint64_t SEUIL_PIC_FORT_US = 50000;

struct EtatPerf {
    HANDLE fichier = INVALID_HANDLE_VALUE;
    std::uint64_t frequence = 0;
    std::atomic<bool> active{false};
    bool initialise = false;

    // Only the main thread updates frame state.
    std::uint64_t firstFrameTicks = 0;
    std::uint64_t debutTramePrecedente = 0;
    std::uint64_t previousThreadCpu = 0;
    FrameIntervals<NB_SECTIONS> sections{};
    std::uint64_t previousReportUs = 0;
    unsigned limitedFrames = 0;
    FrameWaitGap waitGap{};
    std::array<std::uint32_t, NB_SECTIONS> trameAppels{};
    std::uint32_t trameBascules = 0;

    // Five-second reporting window.
    std::uint64_t debutFenetreTicks = 0;
    std::uint32_t nbTrames = 0;
    std::array<std::uint32_t, 10> nbTramesParFocus{}; // 0..8 = A..I, 9 = no game window focused
    int dernierNbFenetres = 1;
    int dernierNbVisibles = 1;
    std::uint64_t dernierCpu100ns = 0;
    unsigned nbCoeursLogiques = 1;
    std::int64_t (*gcHeapSize)() = nullptr;
    std::int64_t (*gcUsedSize)() = nullptr;
    bool (*gcIsIncremental)() = nullptr;
    std::int64_t (*gcMaxSliceNs)() = nullptr;
    std::int64_t dernierGcUsed = 0;
    std::uint32_t nbPics28 = 0;
    std::uint32_t nbPics50 = 0;
    SpikeBudget spikes{};
    ManagedDrop largestDrop{};
    RetentionSampler retention;
    std::uint32_t totalBascules = 0;
    std::uint32_t maxBasculesTrame = 0;
    FrameTimes frameTimes;
    std::uint64_t sommeDtUs = 0;
    std::uint32_t maxDtUs = 0;

    std::array<std::uint64_t, NB_SECTIONS> fenetreTicks{};
    std::array<std::uint64_t, NB_SECTIONS> fenetreMaxTrameTicks{};
    std::array<std::uint32_t, NB_SECTIONS> fenetreAppels{};
    std::array<std::uint32_t, NB_ORIGINES_BASCULE> basculesParOrigine{};
    std::array<std::uint32_t, NB_ORIGINES_SYNCHRO> synchrosParOrigine{};

    // The D3D12 render thread updates these counters concurrently.
    std::atomic<std::uint64_t> rtTotalTicks{0};
    std::atomic<std::uint64_t> rtPresentTicks{0};
    std::atomic<std::uint64_t> rtMaxTotalTicks{0};
    std::atomic<std::uint64_t> rtMaxPresentTicks{0};
    std::atomic<std::uint32_t> rtFrames{0};
    std::atomic<std::uint32_t> rtGpuBusySkips{0};
    std::atomic<std::uint32_t> rtSkips{0};
    std::uint32_t slowOpLogs = 0;

    // Main-thread stall sampling requires PERF=1.
    std::atomic<std::uint64_t> samplerFrameStartTicks{0};
    std::atomic<std::uint64_t> samplerFrameSeq{0};
    std::atomic<std::uint64_t> samplerFirstFrameTicks{0};
    std::atomic<bool> samplerStop{false};
    HANDLE samplerStopEvent = nullptr;
    HANDLE samplerMainThread = nullptr;
    HANDLE samplerThread = nullptr;
    StallModuleTable samplerModules{};
};

EtatPerf perf{};
std::atomic_flag frameThreadClaimed = ATOMIC_FLAG_INIT;
thread_local bool frameThread = false;

const char* NomPhasePerf(std::size_t phase) noexcept {
    if (phase == FrameWaitGap::FrameBoundary) return "frame";
    switch (static_cast<SectionPerf>(phase)) {
    case SectionPerf::BasculeStatiques: return "sw_stat";
    case SectionPerf::BasculeFabrique: return "sw_fab";
    case SectionPerf::BasculeSouris: return "sw_sou";
    case SectionPerf::BasculeTotale: return "sw";
    case SectionPerf::SynchroCouchesB: return "syncB";
    case SectionPerf::SynchroPoolA: return "poolA";
    case SectionPerf::SelectionCellules: return "selCell";
    case SectionPerf::MondePhysique: return "physB";
    case SectionPerf::TickB: return "tickB";
    case SectionPerf::RenduCameraA: return "camA";
    case SectionPerf::RenduCameraB: return "camB";
    case SectionPerf::RenduPanneauB: return "uiB";
    case SectionPerf::CompositeurA: return "compA";
    case SectionPerf::CompositeurB: return "compB";
    case SectionPerf::SynchroEntitesActives: return "syncEnt";
    case SectionPerf::MapLoad: return "map_load";
    case SectionPerf::DeferredPopulation: return "def_pop";
    case SectionPerf::UiLoad: return "ui_load";
    case SectionPerf::NetGzk: return "net_gzk";
    case SectionPerf::EntPop: return "ent_pop";
    case SectionPerf::AssetCleanup: return "asset_clean";
    case SectionPerf::PreFrame: return "pre_frame";
    case SectionPerf::PresentViews: return "present";
    case SectionPerf::Nombre: break;
    }
    return "?";
}

void EcritPerf(const char* ligne) {
    WriteLogLine(perf.fichier, ligne, GetHostConfig().timestampLogEvents);
}

std::uint64_t TicksEnUs(std::uint64_t ticks);

#ifdef _WIN64
std::size_t CapturePileThreadPrincipal(std::uint64_t expectedSeq, std::uintptr_t* outFrames, std::size_t maxFrames) noexcept {
    if (!perf.samplerMainThread || !outFrames || maxFrames == 0) return 0;
    const DWORD susp = SuspendThread(perf.samplerMainThread);
    if (susp == static_cast<DWORD>(-1)) return 0;
    std::size_t depth = 0;
    __try {
        if (perf.samplerFrameSeq.load(std::memory_order_acquire) == expectedSeq) {
            alignas(16) CONTEXT ctx{};
            ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            if (GetThreadContext(perf.samplerMainThread, &ctx)) {
                depth = UnwindContextLockFree(perf.samplerModules, ctx, outFrames, maxFrames);
            }
        }
    } __finally {
        ResumeThread(perf.samplerMainThread);
    }
    return depth;
}

DWORD WINAPI ThreadSamplerStall(LPVOID) {
    StallSamplingState state{};
    std::array<std::uintptr_t, 16> frames{};
    char line[768]{};
    for (;;) {
        const DWORD wait = WaitForSingleObject(perf.samplerStopEvent, 15);
        if (wait == WAIT_OBJECT_0 || perf.samplerStop.load(std::memory_order_acquire)
            || !perf.active.load(std::memory_order_acquire)) {
            break;
        }
        const std::uint64_t startTicks = perf.samplerFrameStartTicks.load(std::memory_order_acquire);
        const std::uint64_t seq = perf.samplerFrameSeq.load(std::memory_order_acquire);
        if (!startTicks || !seq) continue;
        const std::uint64_t nowTicks = PerfHorloge();
        if (nowTicks <= startTicks) continue;
        const std::uint64_t stallMs = TicksEnUs(nowTicks - startTicks) / 1000ULL;
        const std::uint64_t nowMs = GetTickCount64();
        if (!state.ShouldSample(seq, stallMs, nowMs)) continue;

        const std::size_t depth = CapturePileThreadPrincipal(seq, frames.data(), frames.size());
        if (depth == 0) continue;
        state.RecordSample(seq, nowMs);

        const std::uint64_t firstTicks = perf.samplerFirstFrameTicks.load(std::memory_order_acquire);
        const std::uint64_t elapsedMs = (firstTicks && nowTicks >= firstTicks)
            ? TicksEnUs(nowTicks - firstTicks) / 1000ULL : 0ULL;
        FormatStallStackLine(line, sizeof(line), seq, stallMs, elapsedMs,
                             perf.samplerModules, frames.data(), depth);
        EcritPerf(line);
    }
    return 0;
}

void DemarreSamplerStall() noexcept {
    if (perf.samplerThread || !perf.active.load(std::memory_order_acquire)) return;
    HANDLE hMain = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                              FALSE, GetCurrentThreadId());
    if (!hMain) return;
    HANDLE hStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!hStop) {
        CloseHandle(hMain);
        return;
    }
    perf.samplerModules.Refresh(moduleHandle);
    perf.samplerStop.store(false, std::memory_order_release);
    perf.samplerMainThread = hMain;
    perf.samplerStopEvent = hStop;
    HANDLE hThread = CreateThread(nullptr, 0, &ThreadSamplerStall, nullptr, 0, nullptr);
    if (!hThread) {
        CloseHandle(hStop);
        CloseHandle(hMain);
        perf.samplerStopEvent = nullptr;
        perf.samplerMainThread = nullptr;
        return;
    }
    perf.samplerThread = hThread;
}

void ArreteSamplerStall() noexcept {
    perf.samplerStop.store(true, std::memory_order_release);
    if (perf.samplerStopEvent) SetEvent(perf.samplerStopEvent);
    if (perf.samplerThread) {
        WaitForSingleObject(perf.samplerThread, 1000);
        CloseHandle(perf.samplerThread);
        perf.samplerThread = nullptr;
    }
    if (perf.samplerStopEvent) {
        CloseHandle(perf.samplerStopEvent);
        perf.samplerStopEvent = nullptr;
    }
    if (perf.samplerMainThread) {
        CloseHandle(perf.samplerMainThread);
        perf.samplerMainThread = nullptr;
    }
    perf.samplerFrameStartTicks.store(0, std::memory_order_release);
    perf.samplerFrameSeq.store(0, std::memory_order_release);
}
#else
void DemarreSamplerStall() noexcept {}
void ArreteSamplerStall() noexcept {}
#endif

std::uint64_t TicksEnUs(std::uint64_t ticks) {
    if (!perf.frequence) return 0;
    // Split whole seconds before scaling to avoid overflowing the tick count.
    const std::uint64_t sec = ticks / perf.frequence;
    const std::uint64_t reste = ticks % perf.frequence;
    return sec * 1000000ULL + (reste * 1000000ULL) / perf.frequence;
}

void MetAJourMaxAtomique(std::atomic<std::uint64_t>& cible, std::uint64_t valeur) {
    auto actuel = cible.load(std::memory_order_relaxed);
    while (valeur > actuel && !cible.compare_exchange_weak(actuel, valeur, std::memory_order_relaxed)) {}
}

std::uint64_t CpuTime100ns(bool thread) {
    FILETIME creation{}, sortie{}, noyau{}, utilisateur{};
    const BOOL ok = thread
        ? GetThreadTimes(GetCurrentThread(), &creation, &sortie, &noyau, &utilisateur)
        : GetProcessTimes(GetCurrentProcess(), &creation, &sortie, &noyau, &utilisateur);
    if (!ok) return 0;
    ULARGE_INTEGER k{}, u{};
    k.LowPart = noyau.dwLowDateTime;
    k.HighPart = noyau.dwHighDateTime;
    u.LowPart = utilisateur.dwLowDateTime;
    u.HighPart = utilisateur.dwHighDateTime;
    return k.QuadPart + u.QuadPart;
}

void EmetRapportFenetre(std::uint64_t maintenant, int cadenceCible, int vsync) {
    if (perf.nbTrames == 0) return;
    const double dureeSec = static_cast<double>(maintenant - perf.debutFenetreTicks) / static_cast<double>(perf.frequence);
    const double fps = dureeSec > 0.01 ? static_cast<double>(perf.nbTrames) / dureeSec : 0.0;

    const auto [p50, p95, p99] = perf.frameTimes.Finish();
    const double dtMoyMs = static_cast<double>(perf.sommeDtUs) / (1000.0 * static_cast<double>(perf.nbTrames));
    std::size_t meilleurIdx = 9;
    std::uint32_t meilleurCompte = 0;
    for (std::size_t i = 0; i < perf.nbTramesParFocus.size(); ++i) {
        if (perf.nbTramesParFocus[i] > meilleurCompte) {
            meilleurCompte = perf.nbTramesParFocus[i];
            meilleurIdx = i;
        }
    }
    const char focusDominant = (meilleurIdx < 9) ? static_cast<char>('A' + meilleurIdx) : '-';

    // Process-wide memory and CPU usage across all views.
    double ramWsMb = -1.0, ramPrivMb = -1.0, residentPrivateMb = -1.0;
    // EX2 extends EX on recent Windows versions. Older SDKs lack its declaration.
    struct ExtendedCounters {
        PROCESS_MEMORY_COUNTERS_EX base;
        SIZE_T privateWorkingSet;
        ULONG64 sharedCommit;
    } memory{};
    auto& pmc = memory.base;
    auto query = [&](DWORD size) {
        pmc.cb = size;
        return K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), size);
    };
    const bool extended = query(sizeof(memory));
    if (extended || query(sizeof(pmc))) {
        ramWsMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        ramPrivMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
        if (extended && memory.privateWorkingSet && memory.privateWorkingSet <= pmc.WorkingSetSize)
            residentPrivateMb = static_cast<double>(memory.privateWorkingSet) / (1024.0 * 1024.0);
    }
    DWORD handles = 0;
    const bool haveHandles = GetProcessHandleCount(GetCurrentProcess(), &handles) != FALSE;
    const std::uint64_t cpuCourant = CpuTime100ns(false);
    const auto [cpuNormPct, cpuTotalPct] = MeasureCpu(perf.dernierCpu100ns, cpuCourant,
                                                      dureeSec, perf.nbCoeursLogiques);
    perf.dernierCpu100ns = cpuCourant;

    const std::uint32_t rtFrames = perf.rtFrames.exchange(0, std::memory_order_relaxed);
    const std::uint32_t gpuBusySkips = perf.rtGpuBusySkips.exchange(0, std::memory_order_relaxed);
    const std::uint32_t rtSkips = perf.rtSkips.exchange(0, std::memory_order_relaxed);
    const std::uint64_t rtTotalUs = TicksEnUs(perf.rtTotalTicks.exchange(0, std::memory_order_relaxed));
    const std::uint64_t rtPresentUs = TicksEnUs(perf.rtPresentTicks.exchange(0, std::memory_order_relaxed));
    const std::uint64_t rtMaxUs = TicksEnUs(perf.rtMaxTotalTicks.exchange(0, std::memory_order_relaxed));
    const std::uint64_t rtMaxPresentUs = TicksEnUs(perf.rtMaxPresentTicks.exchange(0, std::memory_order_relaxed));

    auto moyUs = [](SectionPerf s) -> double {
        const auto i = static_cast<std::size_t>(s);
        return perf.nbTrames ? static_cast<double>(TicksEnUs(perf.fenetreTicks[i])) / static_cast<double>(perf.nbTrames) : 0.0;
    };
    auto maxUs = [](SectionPerf s) -> std::uint64_t {
        return TicksEnUs(perf.fenetreMaxTrameTicks[static_cast<std::size_t>(s)]);
    };
    auto appels = [](SectionPerf s) -> std::uint32_t {
        return perf.fenetreAppels[static_cast<std::size_t>(s)];
    };

    const double gcHeapMb = perf.gcHeapSize ? static_cast<double>(perf.gcHeapSize()) / (1024.0 * 1024.0) : 0.0;
    const double gcUsedMb = perf.gcUsedSize ? static_cast<double>(perf.dernierGcUsed) / (1024.0 * 1024.0) : 0.0;

    LogSample sample(perf.fichier, GetHostConfig().timestampLogEvents);
    char ligne[1024]{};
    _snprintf_s(ligne, sizeof(ligne), _TRUNCATE,
        "PERF_WIN wins=%d vis=%d focus=%c trames=%u fps=%.1f dt_ms(avg=%.2f p50=%.2f p95=%.2f p99=%.2f max=%.2f) "
        "pics(>28ms=%u >50ms=%u) target=%d vsync=%d RAM_MB(ws=%.0f priv=%.0f) GC_MB(heap=%.0f used=%.0f) CPU(proc=%.1f%% cores=%.1f%%) elapsed_ms=%llu "
        "private_ws_mb=%.0f handles=%ld omitted_spikes=%u limited_frames=%u",
        perf.dernierNbFenetres, perf.dernierNbVisibles, focusDominant, perf.nbTrames, fps, dtMoyMs,
        p50 / 1000.0, p95 / 1000.0, p99 / 1000.0, perf.maxDtUs / 1000.0,
        perf.nbPics28, perf.nbPics50, cadenceCible, vsync,
        ramWsMb, ramPrivMb, gcHeapMb, gcUsedMb, cpuNormPct, cpuTotalPct, TicksEnUs(maintenant - perf.firstFrameTicks) / 1000,
        residentPrivateMb, haveHandles ? static_cast<long>(handles) : -1L, perf.spikes.omitted, perf.limitedFrames);
    sample.Append(ligne);

    const auto& drop = perf.largestDrop;
    if (drop.bytes) {
        _snprintf_s(ligne, sizeof(ligne), _TRUNCATE,
            "  MANAGED_DROP decrease_mb=%.1f remaining_mb=%.1f frame_ms=%.2f thread_cpu_ms=%.2f",
            static_cast<double>(drop.bytes) / 1048576.0, static_cast<double>(drop.remaining) / 1048576.0,
            static_cast<double>(drop.frameUs) / 1000.0, drop.threadMs);
        sample.Append(ligne);
    }

    const double swParTrame = static_cast<double>(perf.totalBascules) / static_cast<double>(perf.nbTrames);
    _snprintf_s(ligne, sizeof(ligne), _TRUNCATE,
        "  CPU_US/trame bascule=%.0f(max=%llu sw=%.1f/f maxSw=%u | stat=%.0f fab=%.0f sou=%.0f) "
        "syncB=%.0f(n=%u max=%llu) poolA=%.0f(n=%u max=%llu) selCell=%.0f(n=%u max=%llu) "
        "syncEnt=%.0f(n=%u max=%llu)",
        moyUs(SectionPerf::BasculeTotale), maxUs(SectionPerf::BasculeTotale), swParTrame, perf.maxBasculesTrame,
        moyUs(SectionPerf::BasculeStatiques), moyUs(SectionPerf::BasculeFabrique), moyUs(SectionPerf::BasculeSouris),
        moyUs(SectionPerf::SynchroCouchesB), appels(SectionPerf::SynchroCouchesB), maxUs(SectionPerf::SynchroCouchesB),
        moyUs(SectionPerf::SynchroPoolA), appels(SectionPerf::SynchroPoolA), maxUs(SectionPerf::SynchroPoolA),
        moyUs(SectionPerf::SelectionCellules), appels(SectionPerf::SelectionCellules), maxUs(SectionPerf::SelectionCellules),
        moyUs(SectionPerf::SynchroEntitesActives), appels(SectionPerf::SynchroEntitesActives), maxUs(SectionPerf::SynchroEntitesActives));
    sample.Append(ligne);

    _snprintf_s(ligne, sizeof(ligne), _TRUNCATE,
        "  FRAME_US/trame compA=%.0f compB=%.0f camA=%.0f camB=%.0f uiB=%.0f(max=%llu) physB=%.0f tickB=%.0f | "
        "D3D12_RT(n=%u skip=%u avg=%.0fus max=%lluus fence=0/0us pres=%.0fus maxP=%lluus) "
        "gpu_busy=%u map_load=%.0f(max=%llu) deferred_population=%.0f(max=%llu) "
        "ui_load=%.0f(max=%llu) net_gzk=%.0f(max=%llu) ent_pop=%.0f(max=%llu) asset_clean=%.0f(max=%llu)",
        moyUs(SectionPerf::CompositeurA), moyUs(SectionPerf::CompositeurB),
        moyUs(SectionPerf::RenduCameraA), moyUs(SectionPerf::RenduCameraB),
        moyUs(SectionPerf::RenduPanneauB), maxUs(SectionPerf::RenduPanneauB),
        moyUs(SectionPerf::MondePhysique), moyUs(SectionPerf::TickB),
        rtFrames, rtSkips,
        rtFrames ? static_cast<double>(rtTotalUs) / static_cast<double>(rtFrames) : 0.0,
        rtMaxUs,
        rtFrames ? static_cast<double>(rtPresentUs) / static_cast<double>(rtFrames) : 0.0,
        rtMaxPresentUs, gpuBusySkips,
        moyUs(SectionPerf::MapLoad), maxUs(SectionPerf::MapLoad),
        moyUs(SectionPerf::DeferredPopulation), maxUs(SectionPerf::DeferredPopulation),
        moyUs(SectionPerf::UiLoad), maxUs(SectionPerf::UiLoad),
        moyUs(SectionPerf::NetGzk), maxUs(SectionPerf::NetGzk),
        moyUs(SectionPerf::EntPop), maxUs(SectionPerf::EntPop),
        moyUs(SectionPerf::AssetCleanup), maxUs(SectionPerf::AssetCleanup));
    sample.Append(ligne);

    _snprintf_s(ligne, sizeof(ligne), _TRUNCATE,
        "  BASCULES_ORIG comp=%u loc=%u net=%u gzk=%u map=%u cam=%u ui=%u cell=%u cbt=%u aut=%u | "
        "SYNC_ORIG sceneAct=%u rac=%u auto=%u vue=%u ent=%u tmr=%u",
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::CycleCompositeur)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::EvenementLocal)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::EvenementReseau)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::AutomateReseau)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::MiseAJourCarte)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::RenduCamera)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::PointeurUi)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::SelectionCellules)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::Combat)],
        perf.basculesParOrigine[static_cast<std::size_t>(OrigineBascule::Autres)],
        perf.synchrosParOrigine[static_cast<std::size_t>(OrigineSynchroCouches::SceneActive)],
        perf.synchrosParOrigine[static_cast<std::size_t>(OrigineSynchroCouches::RacineCarte)],
        perf.synchrosParOrigine[static_cast<std::size_t>(OrigineSynchroCouches::AutomateCarte)],
        perf.synchrosParOrigine[static_cast<std::size_t>(OrigineSynchroCouches::InstanceVue)],
        perf.synchrosParOrigine[static_cast<std::size_t>(OrigineSynchroCouches::EntiteB)],
        perf.synchrosParOrigine[static_cast<std::size_t>(OrigineSynchroCouches::Timer500ms)]);
    sample.Append(ligne);

    FormateDiagnosticMemoireAssets(ligne, sizeof(ligne));
    if (ligne[0] != '\0') sample.Append(ligne);
    const auto seconds = static_cast<std::uint32_t>((maintenant - perf.firstFrameTicks) / perf.frequence);
    if (perf.retention.BeginWindow(seconds, drop.bytes != 0)) {
        auto emit = [&](const char* line) { sample.Append(line); };
        auto one = [](const auto&) { return 1u; };
        perf.retention.Report("animation", assetsAnimesDifferees,
            [](const AssetAnimeDiffere& item) { return (std::max)(0, item.compte); }, emit);
        perf.retention.Report("map", cartesUuDifferees, one, emit);
        perf.retention.Report("texture", texturesCarteDifferees, one, emit);
        FormateDiagnosticTasManage(ligne, sizeof(ligne));
        if (ligne[0] != '\0') sample.Append(ligne);
    }
    sample.Flush();

    perf.debutFenetreTicks = maintenant;
    perf.nbTrames = 0;
    perf.nbTramesParFocus = {};
    perf.nbPics28 = 0;
    perf.nbPics50 = 0;
    perf.spikes = {};
    perf.largestDrop = {};
    perf.limitedFrames = 0;
    perf.totalBascules = 0;
    perf.maxBasculesTrame = 0;
    perf.sommeDtUs = 0;
    perf.maxDtUs = 0;
    perf.fenetreTicks = {};
    perf.fenetreMaxTrameTicks = {};
    perf.fenetreAppels = {};
    perf.basculesParOrigine = {};
    perf.synchrosParOrigine = {};
}

} // namespace

void PerfInitialise() {
    if (perf.initialise) return;
    perf.initialise = true;
    const auto& cfg = GetHostConfig();
    wchar_t valeurPerf[8]{};
    const DWORD perfLen = GetEnvironmentVariableW(cfg.perfTelemetryEnvVarW, valeurPerf,
                                                  static_cast<DWORD>(std::size(valeurPerf)));
    if (cfg.perfOptInByDefault ? (perfLen == 0 || valeurPerf[0] != L'1') : (perfLen > 0 && valeurPerf[0] == L'0')) {
        perf.active = false;
        return;
    }
    LARGE_INTEGER freq{};
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return;
    perf.frequence = static_cast<std::uint64_t>(freq.QuadPart);

    perf.fichier = OpenProcessLog(moduleHandle, cfg, cfg.perfFilenameFmt);
    if (perf.fichier == INVALID_HANDLE_VALUE) return;
    perf.active = true;
    perf.nbCoeursLogiques = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (HMODULE ga = GetModuleHandleW(L"GameAssembly.dll")) {
        Resolve(ga, "il2cpp_gc_get_heap_size", perf.gcHeapSize);
        Resolve(ga, "il2cpp_gc_get_used_size", perf.gcUsedSize);
        Resolve(ga, "il2cpp_gc_is_incremental", perf.gcIsIncremental);
        Resolve(ga, "il2cpp_gc_get_max_time_slice_ns", perf.gcMaxSliceNs);
    }
    if (perf.gcUsedSize) perf.dernierGcUsed = perf.gcUsedSize();
    char gcDiv[16]{}, gcEntire[16]{}, gcInit[32]{};
    if (GetEnvironmentVariableA("GC_FREE_SPACE_DIVISOR", gcDiv, static_cast<DWORD>(sizeof(gcDiv))) == 0) {
        strcpy_s(gcDiv, "def");
    }
    if (GetEnvironmentVariableA("GC_USE_ENTIRE_HEAP", gcEntire, static_cast<DWORD>(sizeof(gcEntire))) == 0) {
        strcpy_s(gcEntire, "def");
    }
    if (GetEnvironmentVariableA("GC_INITIAL_HEAP_SIZE", gcInit, static_cast<DWORD>(sizeof(gcInit))) == 0) {
        strcpy_s(gcInit, "def");
    }
    const double gcHeapBootMb = perf.gcHeapSize
        ? static_cast<double>(perf.gcHeapSize()) / (1024.0 * 1024.0) : 0.0;
    char entete[320]{};
    _snprintf_s(entete, sizeof(entete), _TRUNCATE,
        "PERF_INIT version=v39-gc-tune seuil_pic_ms=28 fenetre_s=5 layer_slicing=1 stall_sampler=1 gc_inc=%d gc_slice_ns=%lld "
        "gc_div=%s gc_entire=%s gc_init=%s gc_boot_mb=%.0f",
        perf.gcIsIncremental ? (perf.gcIsIncremental() ? 1 : 0) : -1,
        perf.gcMaxSliceNs ? static_cast<long long>(perf.gcMaxSliceNs()) : -1LL,
        gcDiv, gcEntire, gcInit, gcHeapBootMb);
    EcritPerf(entete);
    EcritPerf(CoreBuildLogLine);
    Log("perf=enabled");
}

void PerfFerme() {
    perf.active.store(false, std::memory_order_release);
    ArreteSamplerStall();
    if (perf.fichier != INVALID_HANDLE_VALUE) {
        CloseHandle(perf.fichier);
        perf.fichier = INVALID_HANDLE_VALUE;
    }
}

bool PerfActif() noexcept {
    return perf.active.load(std::memory_order_relaxed);
}

void PerfDebutTrame(char focusLettre, int nbFenetres, int nbVisibles, int cadenceCible, int vsync) {
    if (!perf.active) return;
    if (!frameThread) {
        if (frameThreadClaimed.test_and_set(std::memory_order_relaxed)) return;
        frameThread = true;
    }
    const int previousVisible = perf.dernierNbVisibles;
    perf.dernierNbFenetres = nbFenetres > 0 ? nbFenetres : 1;
    perf.dernierNbVisibles = (std::max)(nbVisibles, 0);
    const std::uint64_t maintenant = PerfHorloge();
    perf.samplerFrameStartTicks.store(maintenant, std::memory_order_release);
    perf.samplerFrameSeq.fetch_add(1, std::memory_order_release);
    const auto threadCpu = CpuTime100ns(true);
    if (!perf.debutTramePrecedente) {
        perf.previousThreadCpu = threadCpu;
        perf.firstFrameTicks = maintenant;
        perf.samplerFirstFrameTicks.store(maintenant, std::memory_order_release);
        perf.debutTramePrecedente = maintenant;
        perf.debutFenetreTicks = maintenant;
        perf.waitGap.BeginFrame(maintenant);
        perf.dernierCpu100ns = CpuTime100ns(false);
        if (perf.gcUsedSize) perf.dernierGcUsed = perf.gcUsedSize();
        DemarreSamplerStall();
        return;
    }
    perf.waitGap.EndFrame(maintenant);
    const auto lastCpu = perf.previousThreadCpu;
    const double cpuMs = lastCpu && threadCpu >= lastCpu
        ? static_cast<double>(threadCpu - lastCpu) / 10000.0 : -1.0;
    perf.previousThreadCpu = threadCpu;
    const std::uint64_t dtUs64 = TicksEnUs(maintenant - perf.debutTramePrecedente);
    perf.debutTramePrecedente = maintenant;
    const auto dtUs = static_cast<std::uint32_t>((std::min)(dtUs64, static_cast<std::uint64_t>(UINT32_MAX)));

    ++perf.nbTrames;
    const std::size_t idxFocus = (focusLettre >= 'A' && focusLettre <= 'I')
        ? static_cast<std::size_t>(focusLettre - 'A') : 9u;
    ++perf.nbTramesParFocus[idxFocus];
    const std::int64_t gcUsedActuel = perf.gcUsedSize ? perf.gcUsedSize() : 0;
    const std::int64_t gcDeltaUsed = perf.gcUsedSize ? (gcUsedActuel - perf.dernierGcUsed) : 0;
    perf.largestDrop.Observe(perf.dernierGcUsed, gcUsedActuel, dtUs64, cpuMs);
    perf.dernierGcUsed = gcUsedActuel;
    perf.sommeDtUs += dtUs;
    if (dtUs > perf.maxDtUs) perf.maxDtUs = dtUs;
    perf.frameTimes.Add(dtUs);

    perf.totalBascules += perf.trameBascules;
    if (perf.trameBascules > perf.maxBasculesTrame) perf.maxBasculesTrame = perf.trameBascules;

    const bool limited = perf.sections.Limited();
    for (std::size_t i = 0; i < NB_SECTIONS; ++i) {
        const auto ticks = perf.sections.Total(i);
        perf.fenetreTicks[i] += ticks;
        perf.fenetreAppels[i] += perf.trameAppels[i];
        if (ticks > perf.fenetreMaxTrameTicks[i]) {
            perf.fenetreMaxTrameTicks[i] = ticks;
        }
    }

    if (limited) ++perf.limitedFrames;
    if (dtUs >= SEUIL_PIC_US) {
        ++perf.nbPics28;
        if (dtUs >= SEUIL_PIC_FORT_US) ++perf.nbPics50;
        if (perf.spikes.Admit(dtUs64, gcDeltaUsed)) {
            auto tUs = [](SectionPerf s) { return TicksEnUs(perf.sections.Total(static_cast<std::size_t>(s))); };
            char pic[1024]{};
            const double gcHeapMb = perf.gcHeapSize ? static_cast<double>(perf.gcHeapSize()) / (1024.0 * 1024.0) : 0.0;
            const double gcDeltaMb = static_cast<double>(gcDeltaUsed) / (1024.0 * 1024.0);
            _snprintf_s(pic, sizeof(pic), _TRUNCATE,
                "PERF_SPIKE wins=%d focus=%c dt=%.2fms sw=%u(tot=%lluus stat=%lluus) syncB=%lluus(n=%u) "
                "poolA=%lluus(n=%u) selCell=%lluus(n=%u) compA=%lluus compB=%lluus camA=%lluus camB=%lluus uiB=%lluus physB=%lluus tickB=%lluus syncEnt=%lluus "
                "map_load=%lluus deferred_population=%lluus ui_load=%lluus net_gzk=%lluus ent_pop=%lluus asset_clean=%lluus "
                "pre_frame=%lluus present=%lluus wait_ms=%.2f(%s->%s) "
                "gc_heap=%.0fMB gc_dused=%+.1fMB elapsed_ms=%llu thread_cpu_ms=%.2f gc_used_mb=%.1f limited=%d "
                "vis_before=%d vis_after=%d report_us=%llu",
                perf.dernierNbFenetres, focusLettre, static_cast<double>(dtUs64) / 1000.0, perf.trameBascules,
                tUs(SectionPerf::BasculeTotale), tUs(SectionPerf::BasculeStatiques),
                tUs(SectionPerf::SynchroCouchesB), perf.trameAppels[static_cast<std::size_t>(SectionPerf::SynchroCouchesB)],
                tUs(SectionPerf::SynchroPoolA), perf.trameAppels[static_cast<std::size_t>(SectionPerf::SynchroPoolA)],
                tUs(SectionPerf::SelectionCellules), perf.trameAppels[static_cast<std::size_t>(SectionPerf::SelectionCellules)],
                tUs(SectionPerf::CompositeurA), tUs(SectionPerf::CompositeurB),
                tUs(SectionPerf::RenduCameraA), tUs(SectionPerf::RenduCameraB),
                tUs(SectionPerf::RenduPanneauB), tUs(SectionPerf::MondePhysique), tUs(SectionPerf::TickB),
                tUs(SectionPerf::SynchroEntitesActives), tUs(SectionPerf::MapLoad),
                tUs(SectionPerf::DeferredPopulation), tUs(SectionPerf::UiLoad),
                tUs(SectionPerf::NetGzk), tUs(SectionPerf::EntPop), tUs(SectionPerf::AssetCleanup),
                tUs(SectionPerf::PreFrame), tUs(SectionPerf::PresentViews),
                static_cast<double>(TicksEnUs(perf.waitGap.maxGapTicks)) / 1000.0,
                NomPhasePerf(perf.waitGap.gapAfter), NomPhasePerf(perf.waitGap.gapBefore),
                gcHeapMb, gcDeltaMb, TicksEnUs(maintenant - perf.firstFrameTicks) / 1000,
                cpuMs, perf.gcUsedSize ? static_cast<double>(gcUsedActuel) / 1048576.0 : -1.0, limited ? 1 : 0,
                previousVisible, perf.dernierNbVisibles, perf.previousReportUs);
            EcritPerf(pic);
        }
    }

    perf.sections.Reset();
    perf.trameAppels = {};
    perf.trameBascules = 0;
    perf.waitGap.BeginFrame(maintenant);

    perf.previousReportUs = 0;
    if (TicksEnUs(maintenant - perf.debutFenetreTicks) >= FrameTimes::WindowUs) {
        const auto reportStart = PerfHorloge();
        EmetRapportFenetre(maintenant, cadenceCible, vsync);
        perf.previousReportUs = TicksEnUs(PerfHorloge() - reportStart);
    }
}

void PerfAjouteSection(SectionPerf section, std::uint64_t debutTicks) {
    if (!perf.active || !frameThread || !debutTicks) return;
    const auto idx = static_cast<std::size_t>(section);
    const auto start = (std::max)(debutTicks, perf.debutTramePrecedente);
    const auto end = PerfHorloge();
    perf.sections.Add(idx, start, end);
    if (section != SectionPerf::BasculeStatiques
        && section != SectionPerf::BasculeFabrique
        && section != SectionPerf::BasculeSouris) {
        perf.waitGap.Observe(idx, start, end);
    }
    ++perf.trameAppels[idx];
}

void PerfNoteOperationLente(const char* phase, int session, const char* detail,
                            std::uint64_t debutTicks, std::uint32_t seuilMs) {
    if (!perf.active.load(std::memory_order_relaxed) || !frameThread || !debutTicks) return;
    const std::uint64_t fin = PerfHorloge();
    if (fin <= debutTicks) return;
    const std::uint64_t elapsedUs = TicksEnUs(fin - debutTicks);
    if (elapsedUs < static_cast<std::uint64_t>(seuilMs) * 1000ULL) return;
    constexpr std::uint32_t kMaxSlowOpLogs = 250;
    if (perf.slowOpLogs >= kMaxSlowOpLogs) return;
    ++perf.slowOpLogs;
    const char sessChar = (session >= 0 && session < 9) ? static_cast<char>('A' + session) : '-';
    const std::uint64_t sinceBootMs = perf.firstFrameTicks && fin >= perf.firstFrameTicks
        ? TicksEnUs(fin - perf.firstFrameTicks) / 1000ULL : 0ULL;
    char ligne[256]{};
    _snprintf_s(ligne, sizeof(ligne), _TRUNCATE,
        "PERF_SLOW_OP phase=%s session=%c ms=%.2f elapsed_ms=%llu detail=%s",
        phase ? phase : "?", sessChar, static_cast<double>(elapsedUs) / 1000.0,
        sinceBootMs, (detail && detail[0]) ? detail : "?");
    EcritPerf(ligne);
}

void PerfCompteBascule(OrigineBascule origine) {
    if (!perf.active || !frameThread) return;
    ++perf.trameBascules;
    ++perf.basculesParOrigine[static_cast<std::size_t>(origine)];
}

void PerfCompteSynchroCouches(OrigineSynchroCouches origine) {
    if (!perf.active || !frameThread) return;
    ++perf.synchrosParOrigine[static_cast<std::size_t>(origine)];
}

void PerfEnregistreRenderThreadD3D12(std::uint64_t totalTicks, std::uint64_t presentTicks) {
    if (!perf.active) return;
    perf.rtTotalTicks.fetch_add(totalTicks, std::memory_order_relaxed);
    perf.rtPresentTicks.fetch_add(presentTicks, std::memory_order_relaxed);
    MetAJourMaxAtomique(perf.rtMaxTotalTicks, totalTicks);
    MetAJourMaxAtomique(perf.rtMaxPresentTicks, presentTicks);
    perf.rtFrames.fetch_add(1, std::memory_order_relaxed);
}

void PerfEnregistreSkipD3D12(bool gpuBusy) {
    if (!perf.active) return;
    perf.rtSkips.fetch_add(1, std::memory_order_relaxed);
    if (gpuBusy) perf.rtGpuBusySkips.fetch_add(1, std::memory_order_relaxed);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
