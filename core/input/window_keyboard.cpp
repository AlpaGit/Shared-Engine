#include "presentation/view_state.h"
#include "sessions/ui_state.h"
#include "world/map_state.h"
#include "world/world_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

int CodeToucheUnityUi(WPARAM touche, LPARAM details) {
    const bool etendue = (details & (1L << 24)) != 0;
    if (touche >= 'A' && touche <= 'Z') return static_cast<int>('a' + (touche - 'A'));
    if (touche >= '0' && touche <= '9') return static_cast<int>(touche);
    switch (touche) {
    case VK_BACK: return 8;
    case VK_TAB: return 9;
    case VK_RETURN: return etendue ? 271 : 13;
    case VK_ESCAPE: return 27;
    case VK_SPACE: return 32;
    case VK_DELETE: return 127;
    case VK_UP: return 273;
    case VK_DOWN: return 274;
    case VK_RIGHT: return 275;
    case VK_LEFT: return 276;
    case VK_INSERT: return 277;
    case VK_HOME: return 278;
    case VK_END: return 279;
    case VK_PRIOR: return 280;
    case VK_NEXT: return 281;
    default: return 0;
    }
}

int ModificateursClavierWin32() {
    int mods = 0;
    if (GetKeyState(VK_SHIFT) < 0) mods |= 1;
    if (GetKeyState(VK_CONTROL) < 0) mods |= 2;
    if (GetKeyState(VK_MENU) < 0) mods |= 4;
    if (GetKeyState(VK_CAPITAL) & 1) mods |= 32;
    return mods;
}

void EmpileClavierUi(int s, const EvenementClavierUi& evt) {
    auto& v = vues[s];
    if (v.nombreEntreesClavierUi >= v.entreesClavierUi.size()) {
        std::memmove(v.entreesClavierUi.data(), v.entreesClavierUi.data() + 1,
                     (v.entreesClavierUi.size() - 1) * sizeof(EvenementClavierUi));
        --v.nombreEntreesClavierUi;
    }
    v.entreesClavierUi[v.nombreEntreesClavierUi++] = evt;
}

} // namespace


bool EstElementTexteUi(void* cible) {
    if (!cible || !pointeurApi.classeTextElement) return false;
    bool estTexte = false;
    for (void* type = api.objectGetClass(cible); type; type = api.classGetParent(type)) {
        if (type == pointeurApi.classeTextElement) {
            estTexte = true;
            break;
        }
    }
    if (!estTexte) return false;
    // Read-only TextElements include buttons and labels. They must leave shortcuts enabled.
    if (pointeurApi.texteLectureSeule && pointeurApi.texteLectureSeule(cible, nullptr)) {
        return false;
    }
    return true;
}


void EnregistreClavierUi(int s, HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (!EstSessionSecondaire(s)) return;
    auto& v = vues[s];
    if (window != v.window || !v.hasFrame || GetForegroundWindow() != window) return;
    if (message == WM_CHAR) {
        const auto ch = static_cast<std::uint16_t>(wParam);
        if (ch < 0x20 || ch == 0x7F) return;
        int mods = ModificateursClavierWin32();
        if ((mods & 6) == 6) mods &= ~6;
        if (mods & 2) return;
        EmpileClavierUi(s, {true, ch, 0, mods});
        return;
    }
    const bool appui = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const int code = CodeToucheUnityUi(wParam, lParam);
    if (!code) return;
    // TextEditingUtilities expects FunctionKey for Delete, Backspace and navigation
    // keys even when combined with Ctrl or Shift.
    const bool toucheFonction = code == 8 || code == 127 || (code >= 273 && code <= 281);
    constexpr int modificateurFonction = 1 << 6;
    const int mods = ModificateursClavierWin32() | (toucheFonction ? modificateurFonction : 0);
    if (appui) {
        const bool raccourciEdition = (mods & 2) != 0 && ((mods & 4) == 0);
        const bool toucheControle = toucheFonction || code == 9 || code == 13 || code == 27 || code == 271;
        if (toucheControle || raccourciEdition) {
            EmpileClavierUi(s, {true, 0, code, mods});
        }
    } else {
        EmpileClavierUi(s, {false, 0, code, mods});
    }
}


void ActualiseSaisieClavierUi(int s) {
    if (!EstSessionSecondaire(s)) return;
    auto& v = vues[s];
    if (!FocusCarteSession(s) && !v.nombreEntreesClavierUi) {
        v.champTexteActif = false;
        return;
    }
    if (!v.window || !v.hasFrame || !pointeurApiPret
        || !pointeurApi.controleurFocus || !pointeurApi.elementFocusFeuille
        || !pointeurApi.cibleEvenement || !pointeurApi.toucheAppui.cree || !pointeurApi.toucheRelache.cree) {
        v.champTexteActif = false;
        v.nombreEntreesClavierUi = 0;
        return;
    }
    void* panneau = PanneauSecondaireCourant(s);
    if (!panneau) {
        v.champTexteActif = false;
        v.nombreEntreesClavierUi = 0;
        return;
    }
    void* controleur = pointeurApi.controleurFocus(panneau, nullptr);
    void* focus = controleur ? pointeurApi.elementFocusFeuille(controleur, nullptr) : nullptr;
    v.champTexteActif = FocusCarteSession(s) && EstElementTexteUi(focus);
    if (!v.nombreEntreesClavierUi) return;
    const auto entrees = v.entreesClavierUi;
    const size_t nombre = v.nombreEntreesClavierUi;
    v.nombreEntreesClavierUi = 0;
    void* cible = focus ? focus : (apiMondePrete ? apiMonde.racinePanneau(panneau, nullptr) : nullptr);
    if (!cible) return;
    const auto avant = EntreContexteVisuel(s, OrigineBascule::PointeurUi);
    __try {
        for (size_t i = 0; i < nombre && v.window; ++i) {
            const auto& e = entrees[i];
            const auto& fabrique = e.appui ? pointeurApi.toucheAppui : pointeurApi.toucheRelache;
            std::uint16_t ch = e.caractere;
            int code = e.codeTouche;
            int mods = e.modificateurs;
            void* args[]{&ch, &code, &mods};
            void* exception = nullptr;
            void* evt = pointeurApi.appelle(fabrique.cree, nullptr, args, &exception);
            if (exception || !evt) continue;
            pointeurApi.cibleEvenement(evt, cible, nullptr);
            pointeurApi.envoie(panneau, evt, 1, nullptr);
            pointeurApi.appelle(fabrique.libere, evt, nullptr, &exception);
            if (!v.journaliseSaisieTexte && e.caractere != 0) {
                v.journaliseSaisieTexte = true;
                LogVerbose("ui=keyboard_text_input_active");
            }
            controleur = pointeurApi.controleurFocus(panneau, nullptr);
            focus = controleur ? pointeurApi.elementFocusFeuille(controleur, nullptr) : nullptr;
            v.champTexteActif = FocusCarteSession(s) && EstElementTexteUi(focus);
            cible = focus ? focus : cible;
        }
    } __finally {
        QuitteContexteVisuel(avant);
    }
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
