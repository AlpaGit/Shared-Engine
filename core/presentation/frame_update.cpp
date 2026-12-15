#include "win32_view.h"
#include "view_state.h"
#include "runtime/perf_telemetry.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void PresentViewFrame(const ViewFrame& viewFrame) {
    if (viewFrame.hasFirstFrame) {
        const int focusS = viewFrame.focusedSession;
        const char focusChar = EstSessionValide(focusS) ? LettreSession(focusS) : '-';
        PerfDebutTrame(focusChar, viewFrame.windowCount, static_cast<int>(viewFrame.presentation.visibleCount),
                       vueApi.cadenceCible(nullptr), vueApi.vsyncActuel(nullptr));
    }
    const std::uint64_t tPresent = viewFrame.hasFirstFrame ? PerfHorloge() : 0;
    for (int s = 1; s < MAX_SESSIONS; ++s) {
        if (!vues[s].textureHandle) continue;
        __try {
            ActualiseVue(s, viewFrame);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ArreteVueSurException(s);
        }
    }
    if (tPresent) PerfAjouteSection(SectionPerf::PresentViews, tPresent);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
