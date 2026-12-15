#include "view_composition.h"
#include "render_target.h"
#include "view_target.h"
#include "view_state.h"
#include "sessions/session_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

std::optional<ViewSource> ReadViewSource() {
    void* root = apiAmorcage.trouveObjet(apiAmorcage.tagInterfacePrimaire(nullptr), nullptr);
    void* camera = apiAmorcage.cameraPrincipale(nullptr);
    if (!vueApi.isAlive(root, nullptr) || !InstanceVivante(camera, vueApi.cameraClass)) return std::nullopt;
    void* documentType = TypeUnity(apiSession.classeDocument);
    if (!documentType) return std::nullopt;
    void* document = apiAmorcage.litComposant(root, documentType, nullptr);
    if (!InstanceVivante(document, apiSession.classeDocument)) return std::nullopt;
    void* panel = apiSession.reglagesDocument(document, nullptr);
    const auto extent = FitViewRenderExtent(vueApi.largeurCamera(camera, nullptr), vueApi.hauteurCamera(camera, nullptr));
    if (!InstanceVivante(panel, vueApi.panelClass) || !extent.width) return std::nullopt;
    return ViewSource{camera, documentType, document, panel, extent};
}

bool PrepareViewGraphics(int slot, AmorcageSecondaire& view, const ViewSource& source) {
    // Record each allocation on the view immediately so its owner can clean up
    // partial construction. Keep both objects inactive until scene placement.
    apiAmorcage.activeObjet(view.objetInterface, false, nullptr);
    apiAmorcage.activeObjet(view.objetCameraB, false, nullptr);
    view.documentB = apiAmorcage.ajouteComposant(view.objetInterface, source.documentType, nullptr);
    view.cameraB = apiAmorcage.ajouteComposant(view.objetCameraB, TypeUnity(vueApi.cameraClass), nullptr);
    view.panneauB = apiSession.dupliqueObjet(source.panel, nullptr);
    // A failed clone must never hand ownership of the source panel to the new view.
    if (view.panneauB == source.panel) view.panneauB = nullptr;
    if (!InstanceVivante(view.documentB, apiSession.classeDocument)
        || !InstanceVivante(view.cameraB, vueApi.cameraClass)
        || !InstanceVivante(view.panneauB, vueApi.panelClass)) return false;
    view.texture = pointeurApi.alloueObjet(vueApi.classeTextureRendu);
    if (!view.texture || !CreateRenderTarget(view.texture, source.extent)) {
        LogTargetFailure(slot, view.texture ? "texture_create_failed" : "texture_alloc_failed",
                         source.extent);
        return false;
    }
    view.etape = "configure_camera";
    ConfigureViewCamera(slot, source.camera, view.cameraB, view.texture);
    ConfigureViewPanel(view.panneauB, view.texture);
    return true;
}

void ActivateViewGraphics(const AmorcageSecondaire& view) {
    apiSession.affecteReglages(view.documentB, view.panneauB, nullptr);
    apiAmorcage.affecteUxml(view.documentB, apiAmorcage.litUxml(view.documentA, nullptr), nullptr);
    apiAmorcage.activeObjet(view.objetInterface, true, nullptr);
    apiAmorcage.activeObjet(view.objetCameraB, true, nullptr);
}

#endif

} // namespace shared_engine
