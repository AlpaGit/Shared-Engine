#include "window_reveal.h"
#include "window_placement.h"
#include "view_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void AfficheVue(HWND fenetre) {
    ShowWindow(fenetre, SW_SHOWNA);
    if (HoteUnityNeutre() && AdjustWindowForDisplay(fenetre, nullptr)) {
        LogVerbose("view=window_repositioned_on_screen");
    }
}

bool AfficheVuesGroupees(const std::bitset<MAX_SESSIONS>& comptes) {
    std::array<HWND, MAX_SECONDAIRES> aAfficher{};
    std::size_t nombre = 0;
    for (int s = PREMIERE_SESSION_SECONDAIRE; s < MAX_SESSIONS; ++s) {
        if (!comptes.test(s)) continue;
        const auto& vue = vues[s];
        if (!vue.window || !vue.hasFrame) return false;
        if (!IsWindowVisible(vue.window)) aAfficher[nombre++] = vue.window;
    }
    if (!nombre) return false;
    for (std::size_t i = 0; i < nombre; ++i) AfficheVue(aAfficher[i]);
    InvalideOcclusionFenetres();
    return true;
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
