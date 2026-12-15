#include "world/scene_layers.h"
#include "world/world_state.h"
#include "world/map_state.h"
#include "sessions/layer_state.h"
#include "presentation/view_state.h"
#include "test_check.h"

namespace {
struct Visual {
    shared_engine::SceneUnity scene;
    int layer;
    unsigned moves = 0;
    unsigned paints = 0;
};
unsigned messages = 0;
}

namespace shared_engine {
void Log(const char*) { ++messages; }
int SessionDeScene(SceneUnity scene) {
    for (int i = 1; i < MAX_SESSIONS; ++i) if (rendusSessions[i].scene == scene) return i;
    return SESSION_INDETERMINEE;
}
void RattacheRacineCarte(int slot, void* object) {
    auto& visual = *static_cast<Visual*>(object);
    visual.scene = rendusSessions[slot].scene;
    ++visual.moves;
}
void AppliqueCoucheArbre(void* object, int layer, unsigned*, unsigned*, bool) {
    auto& visual = *static_cast<Visual*>(object);
    CHECK(layer == CoucheSession(SessionDeScene(visual.scene)));
    visual.layer = layer;
    ++visual.paints;
}
unsigned RepareCouchesArbreSessionA(void* object) {
    auto& visual = *static_cast<Visual*>(object);
    if (!EstCoucheSecondaire(visual.layer)) return 0;
    visual.layer = 0;
    return 1;
}
} // namespace shared_engine

int main() {
    using namespace shared_engine;
    verboseLogging.store(true);
    vueApi.isAlive = [](void* item, const void*) { return item != nullptr; };
    apiMonde.sceneObjet = [](void* item, const void*) { return static_cast<Visual*>(item)->scene; };
    for (int i = 1; i < MAX_SESSIONS; ++i) rendusSessions[i].scene = 100 + i;
    Visual visual{42, 0};
    CHECK(!PlaceSceneVisual(0, &visual));
    CHECK(!PlaceSceneVisual(MAX_SESSIONS, &visual));
    CHECK(!PlaceSceneVisual(1, nullptr));
    ApplyGroundLayer(nullptr);
    CHECK(visual.moves == 0 && visual.paints == 0 && messages == 0);
    for (int i = 1; i < MAX_SESSIONS; ++i) {
        CHECK(PlaceSceneVisual(i, &visual));
        CHECK(visual.scene == 100 + i && visual.layer == CoucheSession(i));
        visual.layer = 0;
        CHECK(PlaceSceneVisual(i, &visual));
        CHECK(visual.moves == static_cast<unsigned>(i) && visual.layer == CoucheSession(i));
        visual.layer = 0;
        ApplyGroundLayer(&visual);
        CHECK(visual.layer == CoucheSession(i) && visual.paints == 3u * i);
        visual.scene = 42;
        ApplyGroundLayer(&visual);
        CHECK(visual.layer == 0);
        CHECK(messages == 2);
    }
}
