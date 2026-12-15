#include "scene_layers.h"
#include "map_state.h"
#include "world_state.h"
#include "presentation/view_state.h"
#include "sessions/layer_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

bool PlaceSceneVisual(int slot, void* object) {
    if (!EstSessionSecondaire(slot) || !vueApi.isAlive(object, nullptr)) return false;
    if (apiMonde.sceneObjet(object, nullptr) != rendusSessions[slot].scene) {
        RattacheRacineCarte(slot, object);
    }
    // Pooled descendants can have stale layers even when the root is in the right scene.
    AppliqueCoucheArbre(object, CoucheSession(slot));
    return true;
}

void ApplyGroundLayer(void* object) {
    if (!vueApi.isAlive(object, nullptr)) return;
    const int slot = SessionDeScene(apiMonde.sceneObjet(object, nullptr));
    if (EstSessionSecondaire(slot)) {
        AppliqueCoucheArbre(object, CoucheSession(slot));
        static bool reported = false;
        if (!reported) {
            reported = true;
            LogVerbose("combat=ground_tile_layer_applied");
        }
        return;
    }
    // A pooled floor tile outside a secondary scene (including DontDestroyOnLoad)
    // must lose its private layer or the main camera will hide it.
    const unsigned corrected = RepareCouchesArbreSessionA(object);
    static bool reportedCorrection = false;
    if (corrected && !reportedCorrection) {
        reportedCorrection = true;
        LogVerbose("combat=primary_ground_tile_layer_repaired");
    }
}

#endif

} // namespace shared_engine
