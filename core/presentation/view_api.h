#pragma once

#include <cstdint>

namespace shared_engine {

// Layout verified against 3.7.14.18 metadata. MSVC x64 returns this struct by address.
struct Readback {
    void* pointer;
    std::int32_t version;
};
static_assert(sizeof(Readback) == 16);

struct VueApi {
    const void* (*method)(void*, const char*, int);
    const void* (*methods)(void*, void**);
    const char* (*methodName)(const void*);
    std::uint32_t (*paramCount)(const void*);
    const void* (*parameter)(const void*, std::uint32_t);
    void* (*classFromType)(const void*);
    void* (*keep)(void*, bool);
    void* (*keepWeak)(void*, bool);
    void* (*targetBrut)(void*);
    void* (*target)(void*);
    void (*release)(void*);
    void* cameraClass;
    void* panelClass;
    void* classeTextureRendu;
    bool (*isAlive)(void*, const void*);
    void* (*cameraTexture)(void*, const void*);
    void* (*panelTexture)(void*, const void*);
    int (*width)(void*, const void*);
    int (*height)(void*, const void*);
    int (*typeAppareilGraphique)(const void*);
    int (*modeEcran)(const void*);
    int (*cadenceCible)(const void*);
    void (*fixeCadenceCible)(int, const void*);
    int (*vsyncActuel)(const void*);
    void (*fixeTrancheUpload)(int, const void*);
    void (*fixePrioriteChargement)(int, const void*);
    void (*fixeStackTraceLog)(int, int, const void*);
    void (*fixeCapaciteDotween)(int, int, const void*);
    bool (*litStreamingMipmapsActif)(const void*);
    void (*fixeStreamingMipmapsActif)(bool, const void*);
    float (*litStreamingMipmapsBudget)(const void*);
    void (*fixeStreamingMipmapsBudget)(float, const void*);
    int (*litStreamingMipmapsReductionMax)(const void*);
    void (*fixeStreamingMipmapsReductionMax)(int, const void*);
    int (*largeurCamera)(void*, const void*);
    int (*hauteurCamera)(void*, const void*);
    void (*cibleCamera)(void*, void*, const void*);
    void (*ciblePanneau)(void*, void*, const void*);
    bool (*effaceFond)(void*, const void*);
    bool (*effaceProfondeur)(void*, const void*);
    void (*regleEffacement)(void*, bool, const void*);
    void (*regleEffacementProfondeur)(void*, bool, const void*);
    bool (*cameraActive)(void*, const void*);
    void (*activeCamera)(void*, bool, const void*);
    void (*rendPanneau)(void*, bool, const void*);
    void (*construitTexture)(void*, int, int, int, const void*);
    bool (*creeTexture)(void*, const void*);
    void (*detruitObjet)(void*, const void*);
    void* (*resolveIcall)(const char*);
    void* (*pointeurTextureNatifIcall)(void*);
    void (*evenementPluginGlIcall)(void*, int);
    Readback (*request)(void*, int, int, void*, const void*);
    void (*attendLecture)(Readback*, const void*);
    bool (*done)(Readback*, const void*);
    bool (*hasError)(Readback*, const void*);
    int (*layers)(Readback*, const void*);
    int (*layerBytes)(Readback*, const void*);
    void* (*pixels)(Readback*, int, const void*);
};

#ifdef DOFUS_SHARED_ENGINE
inline VueApi vueApi{};
#endif

} // namespace shared_engine
