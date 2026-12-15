#include "view_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include <cstring>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

const void* FindReadbackRequest(void* klass) {
    if (!klass) {
        return nullptr;
    }
    void* cursor = nullptr;
    while (const void* method = vueApi.methods(klass, &cursor)) {
        if (std::strcmp(vueApi.methodName(method), "Request") != 0 || vueApi.paramCount(method) != 4) {
            continue;
        }
        void* enumClass = vueApi.classFromType(vueApi.parameter(method, 2));
        if (enumClass && std::strcmp(api.classGetName(enumClass), "TextureFormat") == 0) {
            return method;
        }
    }
    return nullptr;
}

void* CibleGcSecurisee(void* handle) {
    return (handle && vueApi.targetBrut) ? vueApi.targetBrut(handle) : nullptr;
}

} // namespace

bool BindVueApi(HMODULE game) {
    if (!Resolve(game, "il2cpp_class_get_method_from_name", vueApi.method)
        || !Resolve(game, "il2cpp_class_get_methods", vueApi.methods)
        || !Resolve(game, "il2cpp_method_get_name", vueApi.methodName)
        || !Resolve(game, "il2cpp_method_get_param_count", vueApi.paramCount)
        || !Resolve(game, "il2cpp_method_get_param", vueApi.parameter)
        || !Resolve(game, "il2cpp_class_from_type", vueApi.classFromType)
        || !Resolve(game, "il2cpp_gchandle_new", vueApi.keep)
        || !Resolve(game, "il2cpp_gchandle_new_weakref", vueApi.keepWeak)
        || !Resolve(game, "il2cpp_gchandle_get_target", vueApi.targetBrut)
        || !Resolve(game, "il2cpp_gchandle_free", vueApi.release)) {
        return false;
    }
    // In 3.7.14.18, il2cpp_gchandle_get_target(0) dereferences address 0x20.
    vueApi.target = &CibleGcSecurisee;
    vueApi.cameraClass = FindClass("UnityEngine", "Camera");
    vueApi.panelClass = FindClass("UnityEngine.UIElements", "PanelSettings");
    vueApi.classeTextureRendu = FindClass("UnityEngine", "RenderTexture");
    void* unityObject = FindClass("UnityEngine", "Object");
    void* texture = FindClass("UnityEngine", "Texture");
    void* comportement = FindClass("UnityEngine", "Behaviour");
    void* renduPanneaux = FindClass("UnityEngine.UIElements", "UIElementsRuntimeUtility");
    void* asyncReadback = FindClass("UnityEngine.Rendering", "AsyncGPUReadback");
    void* readback = FindClass("UnityEngine.Rendering", "AsyncGPUReadbackRequest");
    Resolve(game, "il2cpp_resolve_icall", vueApi.resolveIcall);
    // The 3.8 client strips AsyncGPUReadback.Request(Texture, ...). Native D3D12 can run without it.
    BindMethod(FindReadbackRequest(asyncReadback), vueApi.request);
    vueApi.effaceProfondeur = nullptr;
    if (vueApi.panelClass) {
        BindMethod(vueApi.panelClass, "get_clearDepthStencil", 0, vueApi.effaceProfondeur);
    }
    if (void* dotween = FindClass("DG.Tweening", "DOTween")) {
        BindMethod(dotween, "SetTweensCapacity", 2, vueApi.fixeCapaciteDotween);
    }
    if (void* app = FindClass("UnityEngine", "Application")) {
        BindMethod(app, "SetStackTraceLogType", 2, vueApi.fixeStackTraceLog);
    }
    if (void* qualitySettings = FindClass("UnityEngine", "QualitySettings")) {
        BindMethod(qualitySettings, "get_streamingMipmapsActive", 0, vueApi.litStreamingMipmapsActif);
        BindMethod(qualitySettings, "set_streamingMipmapsActive", 1, vueApi.fixeStreamingMipmapsActif);
        BindMethod(qualitySettings, "get_streamingMipmapsMemoryBudget", 0, vueApi.litStreamingMipmapsBudget);
        BindMethod(qualitySettings, "set_streamingMipmapsMemoryBudget", 1, vueApi.fixeStreamingMipmapsBudget);
        BindMethod(qualitySettings, "get_streamingMipmapsMaxLevelReduction", 0, vueApi.litStreamingMipmapsReductionMax);
        BindMethod(qualitySettings, "set_streamingMipmapsMaxLevelReduction", 1, vueApi.fixeStreamingMipmapsReductionMax);
    }
    return BindMethod(unityObject, "op_Implicit", 1, vueApi.isAlive)
        && BindMethod(vueApi.cameraClass, "get_targetTexture", 0, vueApi.cameraTexture)
        && BindMethod(vueApi.panelClass, "get_targetTexture", 0, vueApi.panelTexture)
        && BindMethod(texture, "get_width", 0, vueApi.width)
        && BindMethod(texture, "get_height", 0, vueApi.height)
        && BindMethod(FindClass("UnityEngine", "SystemInfo"), "get_graphicsDeviceType", 0, vueApi.typeAppareilGraphique)
        && BindMethod(FindClass("UnityEngine", "Screen"), "get_fullScreenMode", 0, vueApi.modeEcran)
        && BindMethod(FindClass("UnityEngine", "Application"), "get_targetFrameRate", 0, vueApi.cadenceCible)
        && BindMethod(FindClass("UnityEngine", "Application"), "set_targetFrameRate", 1, vueApi.fixeCadenceCible)
        && BindMethod(FindClass("UnityEngine", "Application"), "set_backgroundLoadingPriority", 1, vueApi.fixePrioriteChargement)
        && BindMethod(FindClass("UnityEngine", "QualitySettings"), "get_vSyncCount", 0, vueApi.vsyncActuel)
        && BindMethod(FindClass("UnityEngine", "QualitySettings"), "set_asyncUploadTimeSlice", 1, vueApi.fixeTrancheUpload)
        && BindMethod(vueApi.cameraClass, "get_pixelWidth", 0, vueApi.largeurCamera)
        && BindMethod(vueApi.cameraClass, "get_pixelHeight", 0, vueApi.hauteurCamera)
        && BindMethod(vueApi.cameraClass, "set_targetTexture", 1, vueApi.cibleCamera)
        && BindMethod(vueApi.panelClass, "set_targetTexture", 1, vueApi.ciblePanneau)
        && BindMethod(vueApi.panelClass, "get_clearColor", 0, vueApi.effaceFond)
        && BindMethod(vueApi.panelClass, "set_clearColor", 1, vueApi.regleEffacement)
        && BindMethod(vueApi.panelClass, "set_clearDepthStencil", 1, vueApi.regleEffacementProfondeur)
        && BindMethod(comportement, "get_enabled", 0, vueApi.cameraActive)
        && BindMethod(comportement, "set_enabled", 1, vueApi.activeCamera)
        && BindMethod(renduPanneaux, "RenderPanel", 2, vueApi.rendPanneau)
        && BindMethod(vueApi.classeTextureRendu, ".ctor", 3, vueApi.construitTexture)
        && BindMethod(vueApi.classeTextureRendu, "Create", 0, vueApi.creeTexture)
        && BindMethod(unityObject, "Destroy", 1, vueApi.detruitObjet)
        && BindMethod(readback, "WaitForCompletion", 0, vueApi.attendLecture)
        && BindMethod(readback, "get_done", 0, vueApi.done)
        && BindMethod(readback, "get_hasError", 0, vueApi.hasError)
        && BindMethod(readback, "get_layerCount", 0, vueApi.layers)
        && BindMethod(readback, "get_layerDataSize", 0, vueApi.layerBytes)
        && BindMethod(readback, "GetDataRaw", 1, vueApi.pixels);
}

bool LieApiInstancesVues(HMODULE jeu) {
    size_t (*offsetChamp)(void*) = nullptr;
    if (!Resolve(jeu, "il2cpp_field_get_offset", offsetChamp)) return false;
    void* parametres = FindClass("UnityEngine.ResourceManagement.ResourceProviders", "InstantiationParameters");
    void* champParent = parametres ? api.classGetFieldFromName(parametres, "m_Parent") : nullptr;
    apiInstancesVues.classeTransform = FindClass("UnityEngine", "Transform");
    void* canvas = apiAmorcage.classeCanvas;
    return champParent && offsetChamp(champParent) == offsetof(ParametresInstance, parent) + 16
        && apiInstancesVues.classeTransform
        && BindMethod(apiAmorcage.classeObjet, "get_transform", 0, apiInstancesVues.transformObjet)
        && BindMethod(canvas, "get_isRootCanvas", 0, apiInstancesVues.estCanvasRacine)
        && BindMethod(canvas, "get_renderMode", 0, apiInstancesVues.modeCanvas)
        && BindMethod(canvas, "get_worldCamera", 0, apiInstancesVues.cameraCanvas)
        && BindMethod(canvas, "get_planeDistance", 0, apiInstancesVues.distanceCanvas)
        && BindMethod(canvas, "set_planeDistance", 1, apiInstancesVues.fixeDistanceCanvas)
        && BindMethod(vueApi.cameraClass, "get_nearClipPlane", 0, apiInstancesVues.planProche)
        && BindMethod(vueApi.cameraClass, "get_farClipPlane", 0, apiInstancesVues.planLointain);
}

bool LieApiCompositionVue(HMODULE jeu) {
    auto& composition = apiCompositionVue;
    return Resolve(jeu, "il2cpp_array_new", composition.alloueTableau)
        && Resolve(jeu, "il2cpp_gc_wbarrier_set_field", composition.ecritElement)
        && BindMethod(apiInstancesVues.classeTransform, "SetParent", 2, composition.parent);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
