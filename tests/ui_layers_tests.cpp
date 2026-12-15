#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "presentation/view_state.h"
#include "test_check.h"

namespace shared_engine {
void Log(const char*) {}
}

namespace {
using namespace shared_engine;
int originalList{}, listClass{}, layerClass{}, orderField{}, nameField{}, method{};
std::array<int, NOMBRE_CALQUES> originals{};
std::array<int, 3 * (NOMBRE_CALQUES + 1)> objects{};
std::size_t nextObject = 0;
bool failConstructor = true;
unsigned releases = 0;
unsigned writes = 0;

void InstallFakeApi() {
    apiInterface.classeCalque = &layerClass;
    apiInterface.champOrdre = &orderField;
    apiInterface.champNom = &nameField;
    api.objectGetClass = [](void* item) -> void* { return item == &originalList ? &listClass : &layerClass; };
    api.fieldGetValue = [](void* item, void* field, void* out) {
        if (field == &orderField) *static_cast<int*>(out) = *static_cast<int*>(item);
        else if (field == &nameField) *static_cast<void**>(out) = item;
        else CHECK(false);
    };
    vueApi.method = [](void*, const char*, int) -> const void* { return &method; };
    vueApi.target = [](void* ref) { return ref; };
    vueApi.keep = [](void* item, bool) { return item; };
    vueApi.release = [](void* ref) { CHECK(ref != nullptr); ++releases; };
    pointeurApi.litStatique = [](void* field, void* out) {
        *static_cast<void**>(out) = *static_cast<void**>(field);
    };
    pointeurApi.alloueObjet = [](const void*) -> void* {
        CHECK(nextObject < objects.size());
        return &objects[nextObject++];
    };
    pointeurApi.appelle = [](const void*, void*, void**, void** error) -> void* {
        *error = failConstructor ? &method : nullptr;
        return nullptr;
    };
}
}

int main() {
    using namespace shared_engine;
    InstallFakeApi();
    std::array<OptionsSecondaires, MAX_SECONDAIRES> options{};
    optionsSecondaires = options.data();
    std::array<void*, NOMBRE_CALQUES> visible{};
    void* current = &originalList;
    apiInterface.champListe = &current;
    apiInterface.ecritStatique = [](void* field, void* value) {
        *static_cast<void**>(field) = value;
        ++writes;
    };
    for (std::size_t i = 0; i < NOMBRE_CALQUES; ++i) {
        apiInterface.champsCalques[i] = &visible[i];
        originals[i] = static_cast<int>(i);
        visible[i] = &originals[i];
    }
    const auto initial = visible;
    CHECK(!PrepareCalquesSecondaires(-1));
    CHECK(!PrepareCalquesSecondaires(1));
    CHECK(releases == 1 && options[0].disposition == nullptr);
    BasculeCalquesVisuels(1);
    CHECK(ActiveLayerSlot() == 0 && visible == initial);
    failConstructor = false;
    CHECK(PrepareCalquesSecondaires(1));
    const auto* first = static_cast<const DispositionInterface*>(options[0].disposition);
    CHECK(first && first->originaux == initial);
    for (int invalid : {SESSION_INDETERMINEE, MAX_SESSIONS, 3}) BasculeCalquesVisuels(invalid);
    CHECK(writes == 0);
    BasculeCalquesVisuels(1);
    BasculeCalquesVisuels(1);
    CHECK(writes == NOMBRE_CALQUES + 1);
    CHECK(current == first->liste && visible == first->calques);
    CHECK(PrepareCalquesSecondaires(2));
    const auto* second = static_cast<const DispositionInterface*>(options[1].disposition);
    CHECK(second && second->originaux == initial && second->calques != first->calques);
    BasculeCalquesVisuels(2);
    CHECK(current == second->liste && visible == second->calques);
    BasculeCalquesVisuels(0);
    CHECK(current == &originalList && visible == initial);
    CHECK(ActiveLayerSlot() == 0 && writes == 3 * (NOMBRE_CALQUES + 1));
    CHECK(releases == 1);

    // Releasing the active slot restores the host layers. Releasing the last slot must preserve them.
    BasculeCalquesVisuels(1);
    CHECK(ActiveLayerSlot() == 1 && current == first->liste);
    LibereCalquesSecondaires(1);
    CHECK(ActiveLayerSlot() == 0 && current == &originalList && visible == initial);
    CHECK(options[0].disposition == nullptr && releases == 2);
    LibereCalquesSecondaires(1);
    CHECK(releases == 2);
    BasculeCalquesVisuels(2);
    CHECK(ActiveLayerSlot() == 2 && current == second->liste);
    LibereCalquesSecondaires(2);
    CHECK(ActiveLayerSlot() == 0 && current == &originalList && visible == initial);
    CHECK(options[1].disposition == nullptr && releases == 3);
}
