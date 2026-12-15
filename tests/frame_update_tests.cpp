#include "presentation/view_state.h"
#include "presentation/win32_view.h"
#include "runtime/perf_telemetry.h"
#include "test_check.h"

namespace {
int reports = 0;
int presentTimed = 0;
char lastFocus = '?';
int stopped = 0;
std::array<int, shared_engine::MAX_SESSIONS> updates{};
}

namespace shared_engine {
void PerfDebutTrame(char focus, int windows, int visible, int rate, int sync) {
    CHECK(windows == 3 && visible == 2);
    CHECK(rate == 120 && sync == 1);
    lastFocus = focus;
    ++reports;
}

void PerfAjouteSection(SectionPerf section, std::uint64_t debutTicks) {
    CHECK(section == SectionPerf::PresentViews && debutTicks != 0);
    ++presentTimed;
}

void ActualiseVue(int slot, const ViewFrame&) {
    CHECK(EstSessionSecondaire(slot));
    ++updates[slot];
    if (slot == 2) RaiseException(0xe0420001, 0, 0, nullptr);
}

void ArreteVueSurException(int slot) {
    CHECK(slot == 2);
    ++stopped;
    vues[slot].textureHandle = nullptr;
}
} // namespace shared_engine

int main() {
    using namespace shared_engine;
    ViewFrame frame{};
    PresentViewFrame(frame);
    CHECK(reports == 0 && presentTimed == 0 && stopped == 0);
    vueApi.cadenceCible = [](const void*) { return 120; };
    vueApi.vsyncActuel = [](const void*) { return 1; };
    frame.hasViews = true;
    vues[1].textureHandle = &updates[1];
    PresentViewFrame(frame);
    CHECK(updates[1] == 1 && reports == 0 && presentTimed == 0 && stopped == 0);
    updates.fill(0);
    for (int slot : {1, 2, MAX_SESSIONS - 1}) vues[slot].textureHandle = &updates[slot];
    frame.hasViews = frame.hasFirstFrame = true;
    frame.focusedSession = 1;
    frame.windowCount = 3;
    frame.presentation.visibleCount = 2;
    PresentViewFrame(frame);
    CHECK(reports == 1 && presentTimed == 1 && lastFocus == 'B' && stopped == 1);
    CHECK(updates[1] == 1 && updates[2] == 1 && updates.back() == 1);
    frame.focusedSession = SESSION_INDETERMINEE;
    PresentViewFrame(frame);
    CHECK(reports == 2 && presentTimed == 2 && lastFocus == '-' && stopped == 1);
    CHECK(updates[1] == 2 && updates[2] == 1 && updates.back() == 2);
    for (int index = 3; index < MAX_SESSIONS - 1; ++index) CHECK(updates[index] == 0);
}
