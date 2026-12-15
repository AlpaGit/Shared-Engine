#include "gdi_presenter.h"
#include "dib_buffers.h"
#include "presentation/view_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

LONG HauteurVue(int s) {
    if (!EstSessionSecondaire(s)) return 0;
    const LONG hauteurDib = vues[s].bitmap.bmiHeader.biHeight;
    if (hauteurDib == INT32_MIN) return 0;
    return hauteurDib < 0 ? -hauteurDib : hauteurDib;
}


RECT RectangleImage(int s, const RECT& client) {
    if (!EstSessionSecondaire(s)) return {};
    const LONG largeurSource = vues[s].bitmap.bmiHeader.biWidth;
    const LONG hauteurSource = HauteurVue(s);
    const auto width = std::int64_t{client.right} - client.left;
    const auto height = std::int64_t{client.bottom} - client.top;
    if (largeurSource <= 0 || hauteurSource <= 0 || width <= 0 || height <= 0
        || width > INT32_MAX || height > INT32_MAX) return {};
    // Choose the limiting axis before MulDiv so the rounded result always fits a LONG.
    LONG largeur = static_cast<LONG>(width);
    LONG hauteur = static_cast<LONG>(height);
    if (height * largeurSource > width * hauteurSource) {
        hauteur = MulDiv(largeur, hauteurSource, largeurSource);
    } else {
        largeur = MulDiv(hauteur, largeurSource, hauteurSource);
    }
    if (largeur <= 0 || hauteur <= 0) return {};
    const LONG gauche = client.left + static_cast<LONG>((width - largeur) / 2);
    const LONG haut = client.top + static_cast<LONG>((height - hauteur) / 2);
    return {gauche, haut, gauche + largeur, haut + hauteur};
}

void PeintImageVue(int s, HDC dc, const RECT& bounds, bool effaceMarges) {
    if (!EstSessionSecondaire(s) || !dc) return;
    auto& v = vues[s];
    const int saved = SaveDC(dc);
    if (!saved) return;
    if (v.hasFrame && v.tamponAffiche < v.tampons.size() && v.tampons[v.tamponAffiche].dessin) {
        const RECT image = RectangleImage(s, bounds);
        const LONG width = image.right - image.left;
        const LONG height = image.bottom - image.top;
        if (width > 0 && height > 0) {
            HDC source = v.tampons[v.tamponAffiche].dessin;
            BOOL drawn;
            if (width == v.bitmap.bmiHeader.biWidth && height == HauteurVue(s)) {
                drawn = BitBlt(dc, image.left, image.top, width, height, source, 0, 0, SRCCOPY);
            } else {
                SetStretchBltMode(dc, COLORONCOLOR);
                drawn = StretchBlt(dc, image.left, image.top, width, height, source, 0, 0,
                                   v.bitmap.bmiHeader.biWidth, HauteurVue(s), SRCCOPY);
            }
            if (effaceMarges && drawn) {
                ExcludeClipRect(dc, image.left, image.top, image.right, image.bottom);
            }
        }
    }
    if (effaceMarges) {
        FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    }
    RestoreDC(dc, saved);
}

bool AssureTamponsDib(int s) {
    if (!EstSessionSecondaire(s)) return false;
    auto& v = vues[s];
    return EnsureDibBuffers(v.tampons, v.bitmap, CreateDIBSection);
}

void LibereTamponsDib(int s) {
    if (!EstSessionSecondaire(s)) return;
    ReleaseDibBuffers(vues[s].tampons);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
