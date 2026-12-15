#include "view_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "world/world_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void RaccordeInstanceVue(int s, void* objet) {
    if (!EstSessionSecondaire(s) || !InstanceVivante(objet, apiAmorcage.classeObjet) || !mondes[s].cree
        || apiMonde.sceneObjet(objet, nullptr) != rendusSessions[s].scene) return;
    AppliqueCoucheArbre(objet, CoucheSession(s));
    mondes[s].couchesASynchroniser = true;
    PerfCompteSynchroCouches(OrigineSynchroCouches::InstanceVue);

    auto& amorce = amorcages[s];
    void* documents = amorce.panneauB ? apiMonde.objetsRendus(objet, typeDocumentPartage, true, nullptr) : nullptr;
    if (documents) {
        const auto nombre = apiMonde.tailleTableau(documents);
        auto* composants = reinterpret_cast<void**>(static_cast<char*>(documents) + apiMonde.enteteTableau());
        for (std::uint32_t i = 0; i < nombre; ++i) {
            void* document = composants[i];
            if (!InstanceVivante(document, apiSession.classeDocument)
                || apiSession.reglagesDocument(document, nullptr) == amorce.panneauB) continue;
            apiSession.affecteReglages(document, amorce.panneauB, nullptr);
            if (!documentPrefabBObserve) {
                documentPrefabBObserve = true;
                LogVerbose("ui=prefab_document_bound");
            }
        }
    }

    void* liste = apiMonde.objetsRendus(objet, typeCanvasPartage, true, nullptr);
    if (!liste) return;
    const auto nombre = apiMonde.tailleTableau(liste);
    auto* canvases = reinterpret_cast<void**>(static_cast<char*>(liste) + apiMonde.enteteTableau());
    const void* cameraA = vueApi.target(rendusSessions[0].camera);
    void* cameraS = amorce.cameraB;
    constexpr int overlay = 0;
    constexpr int espaceCamera = 1;
    for (std::uint32_t i = 0; i < nombre; ++i) {
        void* canvas = canvases[i];
        if (!canvas || !apiInstancesVues.estCanvasRacine(canvas, nullptr)) continue;
        const auto mode = apiInstancesVues.modeCanvas(canvas, nullptr);
        const void* camera = apiInstancesVues.cameraCanvas(canvas, nullptr);
        if (mode != overlay && (mode != espaceCamera || (camera && camera != cameraA))) continue;
        const float proche = apiInstancesVues.planProche(cameraS, nullptr);
        const float lointain = apiInstancesVues.planLointain(cameraS, nullptr);
        const float distance = apiInstancesVues.distanceCanvas(canvas, nullptr);
        if (lointain > proche && (distance <= proche || distance >= lointain)) {
            apiInstancesVues.fixeDistanceCanvas(canvas, proche + (lointain - proche) * 0.5f, nullptr);
        }
        apiAmorcage.cameraCanvas(canvas, cameraS, nullptr);
        apiAmorcage.modeCanvas(canvas, espaceCamera, nullptr);
        if (!canvasRacineBObserve) {
            canvasRacineBObserve = true;
            LogVerbose("ui=root_canvas_bound");
        }
    }
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
