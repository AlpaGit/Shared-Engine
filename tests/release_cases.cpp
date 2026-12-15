#include "test_check.h"

namespace shared_engine {

void CheckDeferredRelease() {
    static int releases{}, writes{};
    static std::int32_t count = 2;
    apiInterfacePrete = apiAmorcagePrete = true;
    apiInterface.champPauseCountBus = &count;
    apiInterface.classeBus = &writes;
    api.objectGetClass = [](void*) -> void* { return &writes; };
    api.fieldGetValue = [](void*, void*, void* out) { *static_cast<std::int32_t*>(out) = count; };
    apiAmorcage.ecritChamp = [](void*, void*, void* value) {
        count = *static_cast<std::int32_t*>(value);
        ++writes;
    };
    vueApi.release = [](void* handle) { CHECK(handle == &count); ++releases; };
    auto& entry = filesReseauDifferees[1];
    entry = {&count, true, 12};
    LibereFileReseauDifferee(1);
    LibereFileReseauDifferee(1);
    CHECK(count == 1 && writes == 1 && releases == 1);
    CHECK(!entry.busHandle && !entry.pauseParNous && entry.trameDebut == -1);
    entry = {&count, false, 13};
    LibereFileReseauDifferee(1);
    CHECK(count == 1 && writes == 1 && releases == 2);
    entry = {&count, true, 14};
    vueApi.target = [](void*) -> void* { return nullptr; };
    LibereFileReseauDifferee(1);
    CHECK(count == 1 && writes == 1 && releases == 3);
}

} // namespace shared_engine
