#include "presentation/view_state.h"
#include "sessions/ui_state.h"
#include "world/map_state.h"
#include "world/world_state.h"
#include "test_check.h"

#include <array>
#include <cstdio>

namespace shared_engine {
namespace {

struct Resource { int hash; const char* type; };
struct Collection { int count; int free; };
int entries{}, count{}, removed{}, manager{};
Resource resources[]{{1, "Sprite"}, {-1, "Discarded"}, {2, "Texture"}, {3, "Sprite"}};
Collection live{4, 1}, operations{13, 3}, instances{4, 0}, scenes{5, 0}, callbacks{2, 0};
Collection host{17, 3}, current{9, 2}, sharedList{6, 1}, stale{999, 0};

void Read(void* obj, void* field, void* out) {
    if (field == &entries) *static_cast<void**>(out) = resources;
    else if (field == &count) *static_cast<int*>(out) = static_cast<Collection*>(obj)->count;
    else if (field == &removed) *static_cast<int*>(out) = static_cast<Collection*>(obj)->free;
    else *static_cast<void**>(out) = field;
}

void EmitSample(unsigned second) {
    char memory[512]{}, heap[1024]{};
    FormateDiagnosticMemoireAssets(memory, sizeof(memory));
    FormateDiagnosticTasManage(heap, sizeof(heap));
    std::printf("PERF_WIN elapsed_ms=%u\n%s\n%s\n", second * 1000, memory, heap);
}

} // namespace

void EmitHeapSamples() {
    apiCartePrete = apiMondePrete = pointeurApiPret = apiStatiquesGeneriquesPrete = true;
    api.fieldGetValue = Read;
    pointeurApi.litStatique = [](void* field, void* out) { *static_cast<void**>(out) = field; };
    apiMonde.tailleTableau = [](void* arr) { CHECK(arr == resources); return 4u; };
    apiMonde.enteteTableau = [] { return 0u; };
    api.objectGetClass = [](void* type) { return type; };
    api.classGetName = [](void* type) { return static_cast<const char*>(type); };

    apiCarte.champAddrInstance = &manager;
    apiCarte.champAddrRes2Handle = &live;
    apiCarte.champAddrRes2HandleEntries = &entries;
    apiCarte.champAddrRes2HandleCount = &count;
    apiCarte.champAddrRes2HandleFree = &removed;
    apiCarte.tailleEntreeRes2Handle = sizeof(Resource);
    apiCarte.offsetHashRes2Handle = offsetof(Resource, hash);
    apiCarte.offsetKeyRes2Handle = offsetof(Resource, type);
    apiCarte.champAddrSceneInst = &scenes;
    apiCarte.champAddrSceneInstCount = &count;
    apiCarte.champAddrRm = &manager;
    apiCarte.champRmOpCache = &operations;
    apiCarte.champRmOpCacheCount = &count;
    apiCarte.champRmOpCacheFree = &removed;
    apiCarte.champRmInstOps = &instances;
    apiCarte.champRmInstOpsCount = &count;
    apiCarte.champRmDefCb = &callbacks;
    apiCarte.champRmDefCbSize = &count;

    ChampRefStatique ref{&current, nullptr, false};
    ref.champCount = &count;
    ref.champFreeCount = &removed;
    strcpy_s(ref.label.data(), ref.label.size(), "Items");
    apiStatiquesGeneriques.refs.push_back(ref);
    ChampStatiqueObserve global{&sharedList, &count, &removed};
    strcpy_s(global.label.data(), global.label.size(), "Shared");
    apiStatiquesGeneriques.globauxObserves.push_back(global);
    EmitSample(1);

    // The active view's saved entry is stale until the next context switch.
    void* hostFields[]{&host};
    void* inactiveCopy[]{&stale};
    statiquesGeneriquesRefs[0] = hostFields;
    statiquesGeneriquesRefs[1] = inactiveCopy;
    statiquesGeneriquesActif = 1;
    operations.free = 7;
    instances.count = 1;
    entitesEnAttente.resize(2);
    EmitSample(9);
}

} // namespace shared_engine
