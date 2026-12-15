#include "map_state.h"
#include "world_state.h"
#include "presentation/view_state.h"
#include "presentation/renderers/gdi_presenter.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include <algorithm>
#include <cmath>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void ActualiseFrustum(int s) {
    if (!EstSessionSecondaire(s) || !fbeSecondaires[s] || !apiCartePrete || !apiInstancesVuesPrete || !mondes[s].cree
        || !InstanceVivante(amorcages[s].cameraB, vueApi.cameraClass)) {
        return;
    }
    if (!FocusCarteSession(s) && !frustumSurvoles[s] && !frustumPresses[s]) {
        return;
    }
    void* frustum = vueApi.target(fbeSecondaires[s]);
    if (!frustum) return;
    void* cameraS = amorcages[s].cameraB;
    auto& m = mondes[s];
    const int coucheS = CoucheSession(s);

    auto quitteSurvol = [s]() {
        if (frustumSurvoles[s]) {
            void* precedent = vueApi.target(frustumSurvoles[s]);
            vueApi.release(frustumSurvoles[s]);
            frustumSurvoles[s] = nullptr;
            if (vueApi.isAlive(precedent, nullptr)) {
                apiCarte.frustumOnMouseExit(precedent, nullptr);
            }
        }
        if (frustumPresses[s]) {
            vueApi.release(frustumPresses[s]);
            frustumPresses[s] = nullptr;
        }
        // Keep tracking a held button across UI overlays so leaving UI onto a border cannot forge a click.
        frustumBoutonGauchePrecedent[s] = mondes[s].boutons[0].enfonce;
    };

    void* fleche = nullptr;
    api.fieldGetValue(frustum, apiCarte.champFrustumFleche, &fleche);
    if (vueApi.isAlive(fleche, nullptr)) {
        void* objFleche = apiMonde.objetComposant(fleche, nullptr);
        if (vueApi.isAlive(objFleche, nullptr) && apiMonde.coucheObjet(objFleche, nullptr) != coucheS) {
            AppliqueCoucheArbre(objFleche, coucheS);
        }
    }

    Coordonnees3 posEcran{};
    if (!m.affiche || !FocusCarteSession(s) || m.pointeurSurInterface || !PositionCarteSession(s, posEcran)) {
        quitteSurvol();
        return;
    }
    posEcran.z = apiInstancesVues.planProche(cameraS, nullptr);
    const Coordonnees3 posMonde = apiCarte.ecranVersMonde(cameraS, posEcran, nullptr);
    if (!std::isfinite(posMonde.x) || !std::isfinite(posMonde.y)) {
        quitteSurvol();
        return;
    }

    void* cible = nullptr;
    for (void* champ : apiCarte.champsFrustumFormes) {
        void* forme = nullptr;
        api.fieldGetValue(frustum, champ, &forme);
        if (!vueApi.isAlive(forme, nullptr) || !apiCarte.comportementActif(forme, nullptr)) continue;
        void* objet = apiMonde.objetComposant(forme, nullptr);
        if (!vueApi.isAlive(objet, nullptr) || !apiCarte.objetActifHierarchie(objet, nullptr)) continue;
        void* collider = nullptr;
        api.fieldGetValue(forme, apiCarte.champColliderFrustum, &collider);
        if (!vueApi.isAlive(collider, nullptr) || !apiCarte.comportementActif(collider, nullptr)) continue;
        void* transform = apiInstancesVues.transformObjet(objet, nullptr);
        if (!transform) continue;
        const Coordonnees3 local = apiCarte.mondeVersLocal(transform, posMonde, nullptr);
        if (std::fabs(local.x) <= 0.5f && std::fabs(local.y) <= 0.5f) {
            cible = forme;
            break;
        }
    }

    void* precedent = frustumSurvoles[s] ? vueApi.target(frustumSurvoles[s]) : nullptr;
    if (precedent != cible) {
        if (frustumSurvoles[s]) {
            vueApi.release(frustumSurvoles[s]);
            frustumSurvoles[s] = nullptr;
        }
        if (vueApi.isAlive(precedent, nullptr)) {
            apiCarte.frustumOnMouseExit(precedent, nullptr);
        }
        if (cible) {
            frustumSurvoles[s] = vueApi.keepWeak(cible, false);
            apiCarte.frustumOnMouseEnter(cible, nullptr);
            if (!frustumBSurvolObserve) {
                frustumBSurvolObserve = true;
                LogVerbose("map=border_hover");
            }
        }
    }
    if (cible) {
        apiCarte.frustumOnMouseOver(cible, nullptr);
    }

    const bool boutonGauche = m.boutons[0].enfonce;
    if (boutonGauche && !frustumBoutonGauchePrecedent[s]) {
        if (frustumPresses[s]) {
            vueApi.release(frustumPresses[s]);
            frustumPresses[s] = nullptr;
        }
        if (cible) {
            frustumPresses[s] = vueApi.keepWeak(cible, false);
            apiCarte.frustumOnMouseDown(cible, nullptr);
        }
    } else if (!boutonGauche && frustumBoutonGauchePrecedent[s]) {
        void* presse = frustumPresses[s] ? vueApi.target(frustumPresses[s]) : nullptr;
        if (frustumPresses[s]) {
            vueApi.release(frustumPresses[s]);
            frustumPresses[s] = nullptr;
        }
        if (cible && presse == cible) {
            apiCarte.frustumOnMouseUpAsButton(cible, nullptr);
            if (!frustumBClicObserve) {
                frustumBClicObserve = true;
                LogVerbose("map=border_click");
            }
        }
    }
    frustumBoutonGauchePrecedent[s] = boutonGauche;
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
