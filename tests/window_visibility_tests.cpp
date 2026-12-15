#include "presentation/view_state.h"
#include "presentation/win32_view.h"
#include "presentation/window_reveal.h"
#include "presentation/renderers/d3d12_presenter.h"
#include "test_check.h"

namespace {
bool neutral = true;
int completed = 0;
}

namespace shared_engine {
bool HoteUnityNeutre() { return neutral; }
void ReleaseCompletedPresenters() { ++completed; }
void Log(const char*) {}
}

int main() {
    using namespace shared_engine;
    const auto empty = PrepareViewFrame(0);
    CHECK(!empty.hasViews && !empty.hasFirstFrame && empty.presentation.render.none());
    CHECK(completed == 1 && NombreFenetresActives() == 0);
    std::bitset<MAX_SESSIONS> active;
    constexpr int last = MAX_SESSIONS - 1;
    for (const int slot : {1, last}) {
        auto& view = vues[slot];
        view.window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
            WS_POPUP, -28000, -28000, 50, 50, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        CHECK(view.window && !IsWindowVisible(view.window));
        view.textureHandle = &view;
        active.set(slot);
    }
    const auto loading = PrepareViewFrame(1);
    CHECK(loading.hasViews && !loading.hasFirstFrame && loading.windowCount == 2);
    CHECK(loading.presentation.visibleCount == 0 && loading.presentation.render.count() == 2);
    CHECK(loading.presentation.render.test(0) && loading.presentation.render.test(last - 1));
    CHECK(!IsViewCovered(1) && !IsViewCovered(last));
    vues[1].hasFrame = true;
    CHECK(!AfficheVuesGroupees(active));
    CHECK(!IsWindowVisible(vues[1].window) && !IsWindowVisible(vues[last].window));
    neutral = false;
    const auto partial = PrepareViewFrame(2);
    CHECK(partial.hasFirstFrame && partial.windowCount == 3 && NombreFenetresActives() == 3);
    CHECK(partial.presentation.render.count() == 1 && partial.presentation.render.test(last - 1));
    CHECK(IsViewCovered(1) && !IsViewCovered(last));
    vues[last].hasFrame = true;
    CHECK(PrepareViewFrame(3).presentation.render.none());
    CHECK(IsViewCovered(1) && IsViewCovered(last));
    // Both windows remain hidden. Invalidate the cached result without depending
    // on desktop layout, monitor placement or another application's focus.
    InvalideOcclusionFenetres();
    const auto hidden = PrepareViewFrame(4);
    CHECK(hidden.presentation.visibleCount == 0 && hidden.presentation.render.none());
    CHECK(IsViewCovered(1) && IsViewCovered(last));
    CHECK(!IsViewCovered(-1) && !IsViewCovered(MAX_SESSIONS));
    for (const int slot : {1, last}) {
        CHECK(DestroyWindow(vues[slot].window));
        vues[slot] = {};
    }
    CHECK(!PrepareViewFrame(5).hasViews && completed == 6);
    CHECK(!IsViewCovered(1) && !IsViewCovered(last));
    CHECK(NombreFenetresActives() == 1);
}
