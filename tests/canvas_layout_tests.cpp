#include "presentation/view_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "world/world_state.h"
#include "test_check.h"

namespace {

struct Canvas {
    bool root;
    int mode;
    void* camera;
    float distance;
};

int primary{}, secondary{}, other{};
Canvas overlay{true, 0, nullptr, 0};
Canvas visible{true, 1, &primary, 4};
Canvas farPlane{true, 1, nullptr, 10};
Canvas nested{false, 0, nullptr, 0};
Canvas unrelated{true, 1, &other, 20};
Canvas worldSpace{true, 2, nullptr, 0};
void* items[]{nullptr, &overlay, &visible, &farPlane, &nested, &unrelated, &worldSpace};
int changes = 0;
int distances = 0;

} // namespace

namespace shared_engine {
bool InstanceVivante(void* object, void*) { return object != nullptr; }
void AppliqueCoucheArbre(void*, int, unsigned*, unsigned*, bool) {}
void PerfCompteSynchroCouches(OrigineSynchroCouches) {}
void Log(const char*) {}
} // namespace shared_engine

int main() {
    using namespace shared_engine;
    constexpr int slot = 1;
    int object{};
    vueApi.target = [](void* handle) { return handle; };
    rendusSessions[0].camera = &primary;
    amorcages[slot].cameraB = &secondary;
    apiMonde.sceneObjet = [](void*, const void*) -> SceneUnity { return 7; };
    apiMonde.objetsRendus = [](void*, void*, bool, const void*) -> void* { return items; };
    apiMonde.tailleTableau = [](void*) { return static_cast<std::uint32_t>(std::size(items)); };
    apiMonde.enteteTableau = [] { return 0u; };
    apiInstancesVues.estCanvasRacine = [](void* c, const void*) { return static_cast<Canvas*>(c)->root; };
    apiInstancesVues.modeCanvas = [](void* c, const void*) { return static_cast<Canvas*>(c)->mode; };
    apiInstancesVues.cameraCanvas = [](void* c, const void*) { return static_cast<Canvas*>(c)->camera; };
    apiInstancesVues.distanceCanvas = [](void* c, const void*) { return static_cast<Canvas*>(c)->distance; };
    apiInstancesVues.planProche = [](void*, const void*) { return 2.0f; };
    apiInstancesVues.planLointain = [](void*, const void*) { return 10.0f; };
    apiInstancesVues.fixeDistanceCanvas = [](void* c, float value, const void*) {
        static_cast<Canvas*>(c)->distance = value;
        ++distances;
    };
    apiAmorcage.modeCanvas = [](void* c, int mode, const void*) { static_cast<Canvas*>(c)->mode = mode; };
    apiAmorcage.cameraCanvas = [](void* c, void* camera, const void*) {
        static_cast<Canvas*>(c)->camera = camera;
        ++changes;
    };
    RaccordeInstanceVue(slot, &object);
    mondes[slot].cree = true;
    RaccordeInstanceVue(slot, &object);
    CHECK(changes == 0 && distances == 0);
    rendusSessions[slot].scene = 7;
    RaccordeInstanceVue(slot, &object);
    CHECK(changes == 3 && distances == 2);
    CHECK(overlay.mode == 1 && overlay.camera == &secondary && overlay.distance == 6);
    CHECK(visible.camera == &secondary && visible.distance == 4);
    CHECK(farPlane.camera == &secondary && farPlane.distance == 6);
    CHECK(nested.camera == nullptr && unrelated.camera == &other && worldSpace.camera == nullptr);
    RaccordeInstanceVue(slot, &object);
    CHECK(changes == 3 && distances == 2);
}
