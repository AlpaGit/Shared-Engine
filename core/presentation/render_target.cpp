#include "render_target.h"
#include "view_state.h"
#include "sessions/ui_state.h"
#include "world/map_state.h"
#include "world/world_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

bool CreateRenderTarget(void* texture, PresentationExtent extent) {
    if (!texture || !extent.width || !extent.height || extent.width > INT32_MAX || extent.height > INT32_MAX)
        return false;
    constexpr int depthBits = 24;
    vueApi.construitTexture(texture, static_cast<int>(extent.width), static_cast<int>(extent.height),
                           depthBits, nullptr);
    return vueApi.creeTexture(texture, nullptr);
}

void CopyCameraPose(void* source, void* destination) {
    if (!apiInstancesVuesPrete || !apiFabriqueEntites.deballe
        || !apiCarte.litPositionTransform || !apiCarte.ecritPositionTransform
        || !apiCarte.litRotationTransform || !apiCarte.ecritRotationTransform) return;
    void* sourceObject = apiMonde.objetComposant(source, nullptr);
    void* destinationObject = apiMonde.objetComposant(destination, nullptr);
    if (!vueApi.isAlive(sourceObject, nullptr) || !vueApi.isAlive(destinationObject, nullptr)) return;
    void* from = apiInstancesVues.transformObjet(sourceObject, nullptr);
    void* to = apiInstancesVues.transformObjet(destinationObject, nullptr);
    if (!from || !to) return;
    const auto copy = [from, to](const void* get, const void* set) {
        void* error = nullptr;
        void* value = pointeurApi.appelle(get, from, nullptr, &error);
        if (error || !value) return;
        void* unboxed = apiFabriqueEntites.deballe(value);
        if (!unboxed) return;
        void* args[]{unboxed};
        pointeurApi.appelle(set, to, args, &error);
    };
    copy(apiCarte.litPositionTransform, apiCarte.ecritPositionTransform);
    copy(apiCarte.litRotationTransform, apiCarte.ecritRotationTransform);
}

void ConfigureViewCamera(int slot, void* source, void* destination, void* texture) {
    // CopyFrom can replace the existing render target. Bind the texture last,
    // both on initial creation and when the scene supplies a new camera.
    apiCarte.copieCamera(destination, source, nullptr);
    SynchroniseDonneesCameraUrp(source, destination, slot);
    apiCarte.masqueEvenements(destination, 0, nullptr);
    vueApi.cibleCamera(destination, texture, nullptr);
}

void ConfigureViewPanel(void* panel, void* texture) {
    vueApi.ciblePanneau(panel, texture, nullptr);
    vueApi.regleEffacement(panel, false, nullptr);
    vueApi.regleEffacementProfondeur(panel, true, nullptr);
}

#endif

} // namespace shared_engine
