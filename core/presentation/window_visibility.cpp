#include "window_visibility.h"
#include "window_occlusion.h"
#include "view_state.h"
#include "win32_view.h"
#include "renderers/d3d12_presenter.h"
#include <algorithm>
#include <dwmapi.h>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

static int SessionPourPremierPlan(HWND avantPlan) {
    if (!avantPlan) return SESSION_INDETERMINEE;
    if (fenetrePrincipaleUnity && avantPlan == fenetrePrincipaleUnity) return 0;
    for (int s = 1; s < MAX_SESSIONS; ++s) {
        if (vues[s].window && vues[s].hasFrame && avantPlan == vues[s].window) return s;
    }
    return SESSION_INDETERMINEE;
}


int SessionFenetrePremierPlan() {
    return SessionPourPremierPlan(GetForegroundWindow());
}


bool FenetreSecondaireAuPremierPlan() {
    return SessionFenetrePremierPlan() >= 1;
}


int NombreFenetresActives() {
    int total = HoteUnityNeutre() ? 0 : 1;
    for (int s = 1; s < MAX_SESSIONS; ++s) {
        if (vues[s].window) ++total;
    }
    return total;
}


namespace {

WindowOcclusion<HWND, MAX_SESSIONS> occlusion;

using FnDwmGetWindowAttribute = HRESULT (WINAPI*)(HWND, DWORD, PVOID, DWORD);

FnDwmGetWindowAttribute ResoutDwmGetWindowAttribute() {
    static bool tente = false;
    static FnDwmGetWindowAttribute fn = nullptr;
    if (!tente) {
        tente = true;
        HMODULE mod = GetModuleHandleW(L"dwmapi.dll");
        if (!mod) mod = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (mod) Resolve(mod, "DwmGetWindowAttribute", fn);
    }
    return fn;
}

bool LitBornesVisiblesFenetre(HWND hwnd, RECT& outRect, FnDwmGetWindowAttribute dwmAttr) {
    constexpr DWORD ATTR_EXTENDED_FRAME_BOUNDS = 9;
    if (dwmAttr && SUCCEEDED(dwmAttr(hwnd, ATTR_EXTENDED_FRAME_BOUNDS, &outRect, sizeof(outRect)))
        && outRect.right > outRect.left && outRect.bottom > outRect.top) {
        return true;
    }
    return GetWindowRect(hwnd, &outRect) && outRect.right > outRect.left && outRect.bottom > outRect.top;
}

bool EstMasqueeDwm(HWND fenetre, FnDwmGetWindowAttribute dwmAttr) {
    DWORD cloaked = 0;
    return dwmAttr && SUCCEEDED(dwmAttr(fenetre, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0;
}

bool AjouteSurfaceOpaque(OcclusionCoverage& coverage, HWND fenetre, const RECT& limites) {
    RECT box{};
    const int type = GetWindowRgnBox(fenetre, &box);
    // Win32 returns ERROR for ordinary windows without an explicit region.
    if (type == ERROR) {
        return coverage.AddOccluder({limites.left, limites.top, limites.right, limites.bottom});
    }
    if (type == NULLREGION) return false;

    // Regions start at the outer window corner, including invisible resize borders.
    // GetWindowRect must use the same physical pixels as DWM's visible bounds.
    RECT cadre{};
    const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
    if (!previous) return false;
    const BOOL lu = GetWindowRect(fenetre, &cadre);
    SetThreadDpiAwarenessContext(previous);
    if (!lu) return false;
    auto ajoute = [&](RECT rect) {
        RECT visible{};
        return OffsetRect(&rect, cadre.left, cadre.top) && IntersectRect(&visible, &limites, &rect)
            && coverage.AddOccluder({visible.left, visible.top, visible.right, visible.bottom});
    };
    if (type == SIMPLEREGION) return ajoute(box);

    // Never approximate a fragmented region by its bounding box: holes may expose the view.
    struct {
        RGNDATAHEADER header;
        RECT rects[OcclusionCoverage::MaxPieces];
    } data{};
    const HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (!region) return false;
    const DWORD bytes = GetWindowRgn(fenetre, region) == COMPLEXREGION
        ? GetRegionData(region, sizeof(data), reinterpret_cast<RGNDATA*>(&data)) : 0;
    DeleteObject(region);
    if (bytes < sizeof(data.header) || bytes > sizeof(data)
        || data.header.nCount > (bytes - sizeof(data.header)) / sizeof(RECT)) return false;
    for (DWORD i = 0; i < data.header.nCount; ++i) {
        if (ajoute(data.rects[i])) return true;
    }
    return false;
}

bool EstFenetreTotalementRecouverte(HWND cible, HWND avantPlan) {
    if (!cible || !IsWindowVisible(cible) || IsIconic(cible)) return true;
    if (avantPlan == cible) return false;
    const auto dwmAttr = ResoutDwmGetWindowAttribute();
    if (EstMasqueeDwm(cible, dwmAttr)) return true;
    RECT rcCible{};
    if (!LitBornesVisiblesFenetre(cible, rcCible, dwmAttr)) return false;

    OcclusionCoverage coverage({rcCible.left, rcCible.top, rcCible.right, rcCible.bottom});
    const HWND hote = HoteUnityNeutre() ? SurfaceHoteUnity() : nullptr;
    int iter = 0;
    for (HWND w = GetWindow(cible, GW_HWNDPREV); w && iter < 64; w = GetWindow(w, GW_HWNDPREV), ++iter) {
        if (w == hote || !IsWindowVisible(w) || IsIconic(w) || EstMasqueeDwm(w, dwmAttr)) continue;
        const LONG_PTR exStyle = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if ((exStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) != 0) continue;
        RECT rcW{}, intersection{};
        if (!LitBornesVisiblesFenetre(w, rcW, dwmAttr) || !IntersectRect(&intersection, &rcCible, &rcW)) continue;
        if (AjouteSurfaceOpaque(coverage, w, intersection)) return true;
    }
    return false;
}

void ActualiseOcclusionFenetres(HWND avantPlan) {
    decltype(occlusion)::Windows windows{};
    windows[0] = fenetrePrincipaleUnity;
    for (int s = 1; s < MAX_SESSIONS; ++s) {
        if (vues[s].hasFrame) windows[s] = vues[s].window;
    }
    occlusion.Refresh(GetTickCount64(), avantPlan, windows, EstFenetreTotalementRecouverte);
}

} // namespace


void InvalideOcclusionFenetres() {
    occlusion.Invalidate();
}

bool IsViewCovered(int slot) {
    return EstSessionValide(slot) && occlusion.Covered(static_cast<std::size_t>(slot));
}


ViewFrame PrepareViewFrame(std::uint64_t frame) {
    ReleaseCompletedPresenters();
    static std::array<std::uint64_t, MAX_SECONDAIRES> dernierApercuCouvertMs{};
    ViewFrame result;
    result.hasViews = std::any_of(vues.begin() + PREMIERE_SESSION_SECONDAIRE, vues.end(),
                                 [](const VueSecondaire& view) { return view.textureHandle != nullptr; });
    if (!result.hasViews) {
        occlusion = {};
        dernierApercuCouvertMs = {};
        return result;
    }

    const HWND avantPlan = GetForegroundWindow();
    result.focusedSession = SessionPourPremierPlan(avantPlan);
    ActualiseOcclusionFenetres(avantPlan);
    result.windowCount = HoteUnityNeutre() ? 0 : 1;
    std::array<ViewPresentation, MAX_SECONDAIRES> presentation{};
    for (int s = PREMIERE_SESSION_SECONDAIRE; s < MAX_SESSIONS; ++s) {
        const auto& view = vues[s];
        if (!view.window) continue;
        ++result.windowCount;
        result.hasFirstFrame |= view.hasFrame;
        if (IsIconic(view.window)) continue;

        auto& mode = presentation[s - PREMIERE_SESSION_SECONDAIRE];
        if (!view.hasFrame) {
            mode = ViewPresentation::Loading;
        } else if (IsWindowVisible(view.window)) {
            if (s == result.focusedSession) mode = ViewPresentation::Foreground;
            else mode = IsViewCovered(s) ? ViewPresentation::Covered : ViewPresentation::VisibleBackground;
        }
    }
    const bool primaryVisible = fenetrePrincipaleUnity && !IsViewCovered(0)
        && IsWindowVisible(fenetrePrincipaleUnity) && !IsIconic(fenetrePrincipaleUnity);
    result.presentation = SchedulePresentation(frame, presentation, primaryVisible);
    const std::uint64_t maintenantMs = GetTickCount64();
    for (std::size_t i = 0; i < MAX_SECONDAIRES; ++i) {
        if (presentation[i] != ViewPresentation::Covered) {
            dernierApercuCouvertMs[i] = 0;
        } else if (result.presentation.render.test(i)
                   && !AllowThrottledRender(maintenantMs, dernierApercuCouvertMs[i], CoveredPreviewMinIntervalMs)) {
            result.presentation.render.reset(i);
        }
    }
    return result;
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
