#include "world_state.h"
#include "map_state.h"
#include "presentation/view_state.h"
#include "presentation/frame_presentation.h"
#include "presentation/window_visibility.h"
#include "presentation/renderers/gdi_presenter.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "sessions/options_state.h"
#include "audio/audio_fmod.h"
#include "scene_sweep_schedule.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <chrono>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

static void* layerComponentList = nullptr;
static bool layerComponentListInUse = false;

static bool ClearLayerList(void* handle, const void* clear) {
    void* liste = handle && clear ? vueApi.target(handle) : nullptr;
    if (!liste) return true;
    void* exception = nullptr;
    pointeurApi.appelle(clear, liste, nullptr, &exception);
    return exception == nullptr;
}

static void ClearLayerComponents() {
    if (!layerComponentListInUse && !ClearLayerList(layerComponentList, apiMonde.videListeComposants)) {
        vueApi.release(layerComponentList);
        layerComponentList = nullptr;
    }
}

static void* GardeListeUnity(void* classe, const void* constructeur) {
    void* liste = pointeurApi.alloueObjet(classe);
    void* exception = nullptr;
    if (liste) pointeurApi.appelle(constructeur, liste, nullptr, &exception);
    return (liste && !exception) ? vueApi.keep(liste, false) : nullptr;
}


void MaintientCameraSecondaireActive(int s) {
    if (!EstSessionSecondaire(s)) return;
    auto& amorce = amorcages[s];
    if (amorce.objetCameraB && apiAmorcagePrete && vueApi.isAlive(amorce.objetCameraB, nullptr)
        && !apiAmorcage.objetActif(amorce.objetCameraB, nullptr)) {
        apiAmorcage.activeObjet(amorce.objetCameraB, true, nullptr);
    }
}


bool SceneDisponible(SceneUnity scene) {
    return apiMonde.sceneValide(&scene, nullptr) && apiMonde.sceneChargee(&scene, nullptr);
}


bool MaintientSceneCamera(RenduSession& rendu, void* camera) {
    if (!SceneDisponible(rendu.scene)) return false;
    if (apiMonde.sceneCamera(camera, nullptr) == rendu.scene) return true;
    apiMonde.affecteSceneCamera(camera, rendu.scene, nullptr);
    if (apiMonde.sceneCamera(camera, nullptr) != rendu.scene) return false;
    rendu.sceneAffectee = true;
    rendu.sceneCameraAppliquee = rendu.scene;
    return true;
}


void RelacheCameraScene(RenduSession& rendu, int s) {
    if (!rendu.camera) return;
    void* camera = vueApi.target(rendu.camera);
    if (InstanceVivante(camera, vueApi.cameraClass)) {
        if (rendu.sceneAffectee && apiMonde.sceneCamera(camera, nullptr) == rendu.sceneCameraAppliquee) {
            apiMonde.affecteSceneCamera(camera, rendu.sceneCameraInitiale, nullptr);
        }
        if (rendu.masqueInitialConnu && s == 0) {
            apiMonde.affecteMasqueCamera(camera, rendu.masqueCameraInitial, nullptr);
        }
    }
    vueApi.release(rendu.camera);
    rendu.camera = nullptr;
    rendu.sceneAffectee = false;
    rendu.masqueInitialConnu = false;
}


void* PointeurNatifUnity(void* objet) {
    if (!objet || !apiMonde.champPointeurNatif) return nullptr;
    void* natif = nullptr;
    api.fieldGetValue(objet, apiMonde.champPointeurNatif, &natif);
    return natif;
}


bool ExtraitOffsetsCullingScene(std::uint32_t& offsetCameraScene, std::uint32_t& offsetSceneHandle,
                                std::uint32_t& offsetSceneMasque) {
    // Unity's standalone player initializes new scenes with mask 0xe000000000000000.
    // Validate all three native offsets against the internal calls under SEH.
    const auto* getScene = static_cast<const std::uint8_t*>(apiMonde.icallSceneCamera);
    const auto* getMask = reinterpret_cast<const std::uint8_t*>(apiMonde.masqueSceneObjet);
    if (!getScene || !getMask) return false;
    __try {
        if (getScene[0] != 0x48 || getScene[1] != 0x8b || getScene[2] != 0x81
            || getScene[7] != 0x48 || getScene[8] != 0x85 || getScene[9] != 0xc0
            || getScene[10] != 0x74 || getScene[11] != 0x06
            || getScene[12] != 0x8b || getScene[13] != 0x40
            || getScene[15] != 0x89 || getScene[16] != 0x02 || getScene[17] != 0xc3) {
            return false;
        }
        std::memcpy(&offsetCameraScene, getScene + 3, sizeof(offsetCameraScene));
        offsetSceneHandle = getScene[14];
        if (offsetCameraScene < 0x100 || offsetCameraScene > 0x2000 || offsetSceneHandle > 0x40) return false;

        const std::uint8_t* corpsMasque = getMask;
        if (corpsMasque[0] == 0xe9) {
            std::int32_t deplacement = 0;
            std::memcpy(&deplacement, corpsMasque + 1, sizeof(deplacement));
            corpsMasque = corpsMasque + 5 + deplacement;
        }
        for (size_t i = 0; i + 15 <= 128; ++i) {
            if (corpsMasque[i] == 0x48 && corpsMasque[i + 1] == 0x8b && corpsMasque[i + 2] == 0x81
                && corpsMasque[i + 7] == 0x48 && corpsMasque[i + 8] == 0x8b && corpsMasque[i + 9] == 0x80
                && corpsMasque[i + 14] == 0xc3) {
                std::memcpy(&offsetSceneMasque, corpsMasque + i + 10, sizeof(offsetSceneMasque));
                return offsetSceneMasque >= 0x20 && offsetSceneMasque <= 0x400;
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}


bool IsoleMasqueSceneSecondaire(int s, void* cameraA, void* cameraB, SceneUnity sceneA, SceneUnity sceneB) {
    if (!EstSessionSecondaire(s)) return false;
    std::uint32_t offsetCameraScene = 0, offsetSceneHandle = 0, offsetSceneMasque = 0;
    if (!ExtraitOffsetsCullingScene(offsetCameraScene, offsetSceneHandle, offsetSceneMasque)) return false;
    auto* natifA = static_cast<std::uint8_t*>(PointeurNatifUnity(cameraA));
    auto* natifB = static_cast<std::uint8_t*>(PointeurNatifUnity(cameraB));
    if (!natifA || !natifB || natifA == natifB) return false;
    std::uint8_t* unitySceneA = nullptr;
    std::uint8_t* unitySceneB = nullptr;
    std::memcpy(&unitySceneA, natifA + offsetCameraScene, sizeof(unitySceneA));
    std::memcpy(&unitySceneB, natifB + offsetCameraScene, sizeof(unitySceneB));
    if (!unitySceneA || !unitySceneB || unitySceneA == unitySceneB) return false;
    SceneUnity handleA = 0, handleB = 0;
    std::memcpy(&handleA, unitySceneA + offsetSceneHandle, sizeof(handleA));
    std::memcpy(&handleB, unitySceneB + offsetSceneHandle, sizeof(handleB));
    if (handleA != sceneA || handleB != sceneB) return false;
    std::uint64_t masqueA = 0, masqueB = 0;
    std::memcpy(&masqueA, unitySceneA + offsetSceneMasque, sizeof(masqueA));
    std::memcpy(&masqueB, unitySceneB + offsetSceneMasque, sizeof(masqueB));
    const std::uint64_t masqueCible = MasqueCullingScene(s);
    if (!masqueA || !masqueB || !masqueCible || (masqueA & masqueCible) != 0) return false;
    std::memcpy(unitySceneB + offsetSceneMasque, &masqueCible, sizeof(masqueCible));
    if (!masqueCullingSceneA) masqueCullingSceneA = masqueA;
    return true;
}


bool VerifieMasquesObjetsDisjoints(int s, void* cameraA, void* objetSceneB) {
    if (!EstSessionSecondaire(s) || !apiMonde.masqueSceneObjet || !masqueCullingSceneA) return false;
    void* objetCameraA = apiMonde.objetComposant(cameraA, nullptr);
    void* natifA = PointeurNatifUnity(objetCameraA);
    void* natifB = PointeurNatifUnity(objetSceneB);
    if (!natifA || !natifB) return false;
    const std::uint64_t masqueA = apiMonde.masqueSceneObjet(natifA);
    const std::uint64_t masqueB = apiMonde.masqueSceneObjet(natifB);
    return masqueA == masqueCullingSceneA && masqueB == MasqueCullingScene(s) && (masqueA & masqueB) == 0;
}


bool OuvreMondeSecondaire(int s, void* cameraA) {
    if (!EstSessionSecondaire(s) || !apiMondePrete) return false;
    if (!LieApiRenduArrierePlan() || (!apiMonde.creeScene
        && (!LieAppelUnity("UnityEngine.SceneManagement.SceneManager::CreateScene_Injected", apiMonde.creeScene)
            || !LieAppelUnity("UnityEngine.PhysicsSceneExtensions::GetPhysicsScene_Internal_Injected", apiMonde.litPhysique)
            || !LieAppelUnity("UnityEngine.PhysicsScene::IsValid_Internal_Injected", apiMonde.physiqueValide)
            || !LieAppelUnity("UnityEngine.Physics::Simulate_Internal_Injected", apiMonde.simule)
            || !LieAppelUnity("UnityEngine.Time::get_frameCount", apiMonde.trame)
            || !LieAppelUnity("UnityEngine.Time::get_fixedTimeAsDouble", apiMonde.tempsPhysique)
            || !LieAppelUnity("UnityEngine.Time::get_fixedDeltaTime", apiMonde.pasPhysique)
            || !LieAppelUnity("UnityEngine.Camera::get_scene_Injected", apiMonde.icallSceneCamera)
            || !LieAppelUnity("UnityEngine.GameObject::get_sceneCullingMask_Injected", apiMonde.masqueSceneObjet)))) {
        Log("world=unity_icalls_unavailable");
        return false;
    }
    InitialiseCurseurUnity();
    auto& renduA = rendusSessions[0];
    auto& renduS = rendusSessions[s];
    auto& m = mondes[s];
    auto& amorce = amorcages[s];
    if (!renduA.camera) {
        renduA.sceneCameraInitiale = apiMonde.sceneCamera(cameraA, nullptr);
        renduA.scene = SceneDisponible(renduA.sceneCameraInitiale) ? renduA.sceneCameraInitiale : apiMonde.sceneActive(nullptr);
        if (!SceneDisponible(renduA.scene)) return false;
        renduA.camera = vueApi.keepWeak(cameraA, false);
        renduA.masqueCameraInitial = apiMonde.masqueCamera(cameraA, nullptr);
        renduA.masqueInitialConnu = true;
    }
    if (!SceneDisponible(renduA.scene)) return false;
    wchar_t titre[32]{};
    const int lenTitre = _snwprintf_s(titre, std::size(titre), _TRUNCATE, L"Carte Dofus %c", static_cast<wchar_t>(LettreSession(s)));
    if (lenTitre <= 0) return false;
    const NomSceneUnity nom{titre, static_cast<std::int32_t>(lenTitre)};
    constexpr int physique2DEt3D = 3; // LocalPhysicsMode.Physics2D | LocalPhysicsMode.Physics3D
    apiMonde.creeScene(&nom, &physique2DEt3D, &renduS.scene);
    m.cree = apiMonde.sceneValide(&renduS.scene, nullptr) && renduS.scene != renduA.scene;
    if (!m.cree) {
        Log("world=scene_create_rejected");
        return false;
    }
    apiMonde.litPhysique(&renduS.scene, &m.physique);
    const ScenePhysique principal = apiMonde.physiqueParDefaut(nullptr);
    if (!apiMonde.physiqueValide(&m.physique)
        || (principal.index == m.physique.index && principal.version == m.physique.version)) {
        Log("world=physics_not_isolated");
        return false;
    }
    renduS.camera = vueApi.keepWeak(amorce.cameraB, false);
    renduS.sceneCameraInitiale = apiMonde.sceneCamera(amorce.cameraB, nullptr);
    if (!typeRendererPartage) typeRendererPartage = TypeUnity(apiMonde.classeRenderer);
    if (!listeRacinesScenePartagee) {
        listeRacinesScenePartagee = GardeListeUnity(apiMonde.classeListeObjets, apiMonde.constructeurListeObjets);
    }
    if (!layerComponentList && apiMonde.objetsRendusDansListe) {
        layerComponentList = GardeListeUnity(apiMonde.classeListeComposants, apiMonde.constructeurListeComposants);
        if (layerComponentList) LogVerbose("world=component_list_reused");
    }
    if (!renduA.camera || !renduS.camera || !typeRendererPartage || !listeRacinesScenePartagee
        || !MaintientSceneCamera(renduS, amorce.cameraB) || !MaintientSceneCamera(renduA, cameraA)) {
        Log("world=camera_assignment_rejected");
        return false;
    }
    MaintientMasqueCamera(cameraA, 0);
    MaintientMasqueCamera(amorce.cameraB, s);
    if (!IsoleMasqueSceneSecondaire(s, cameraA, amorce.cameraB, renduA.scene, renduS.scene)) {
        Log("world=culling_mask_unavailable");
        return false;
    }
    LogVerbose("world=cameras_bound_to_distinct_scenes");
    if (!restaureArrierePlanPartage && !apiMonde.arrierePlan()) {
        restaureArrierePlanPartage = true;
        apiMonde.setArrierePlan(true);
    }
    m.tempsPhysique = apiMonde.tempsPhysique();
    LogVerbose("world=physics_scene_isolated");
    return true;
}


void LibereFrustumSecondaire(int s) {
    if (!EstSessionSecondaire(s)) return;
    for (void** handle : {&fbeSecondaires[s], &frustumSurvoles[s], &frustumPresses[s]}) {
        if (*handle) {
            vueApi.release(*handle);
            *handle = nullptr;
        }
    }
    frustumBoutonGauchePrecedent[s] = false;
}


void FermeMondeSecondaire(int s) {
    if (!EstSessionSecondaire(s)) return;
    LibereFrustumSecondaire(s);
    auto& m = mondes[s];
    for (void* handle : m.racines) {
        if (handle) {
            void* objet = vueApi.target(handle);
            if (vueApi.isAlive(objet, nullptr)) apiAmorcage.activeObjet(objet, false, nullptr);
            vueApi.release(handle);
        }
    }
    RelacheCameraScene(rendusSessions[s], s);
    if (rendusSessions[s].proprietaireCarte) {
        vueApi.release(rendusSessions[s].proprietaireCarte);
        rendusSessions[s].proprietaireCarte = nullptr;
    }
    if (snapshotTuGlobales[s]) {
        vueApi.release(snapshotTuGlobales[s]);
        snapshotTuGlobales[s] = nullptr;
    }
    drapeauRefractionTu[s] = 0;
    RelacheServiceAudioSession(s);
    if (m.cree && SceneDisponible(rendusSessions[s].scene)) {
        apiMonde.dechargeScene(rendusSessions[s].scene, 0, nullptr);
    }
    m = {};
    rendusSessions[s] = {};
    ClearLayerComponents();
    ClearLayerList(listeRacinesScenePartagee, apiMonde.clearRootList);

    if (!MondeSecondaireActif()) {
        LibereCachesAssetsDifferes(true);
        if (snapshotTuGlobales[0]) {
            vueApi.release(snapshotTuGlobales[0]);
            snapshotTuGlobales[0] = nullptr;
        }
        drapeauRefractionTu[0] = 0;
        LibereEtatCarteStatique();
        RelacheCameraScene(rendusSessions[0], 0);
        if (rendusSessions[0].proprietaireCarte) {
            vueApi.release(rendusSessions[0].proprietaireCarte);
            rendusSessions[0].proprietaireCarte = nullptr;
        }
        for (void** handle : {&listeRacinesScenePartagee, &layerComponentList}) {
            if (*handle) {
                vueApi.release(*handle);
                *handle = nullptr;
            }
        }
        if (restaureArrierePlanPartage) {
            apiMonde.setArrierePlan(false);
            restaureArrierePlanPartage = false;
        }
        rendusSessions[0] = {};
        masqueCullingSceneA = 0;
    } else {
        PurgeAssetsApresFermetureSession();
    }
}


static void** LitElementsListeUnity(void* liste, void* champItems, void* champTaille, std::uint32_t& nombre) {
    int taille = 0;
    void* tableau = nullptr;
    api.fieldGetValue(liste, champTaille, &taille);
    api.fieldGetValue(liste, champItems, &tableau);
    nombre = 0;
    if (taille <= 0 || !tableau) return nullptr;
    nombre = (std::min)(static_cast<std::uint32_t>(taille), apiMonde.tailleTableau(tableau));
    return reinterpret_cast<void**>(static_cast<char*>(tableau) + apiMonde.enteteTableau());
}


// The standalone player culls renderers by camera.cullingMask. Isolate renderers
// and canvases on unused layers while preserving cell collider layers. Reapply
// the mask before each RenderCameraStack.
static void AppliqueCoucheComposants(void* racine, void* typeComposant, int couche,
                                     unsigned* compteur, unsigned* compteurCorriges, bool inclutInactifs,
                                     bool repairPrimary = false) {
    if (!typeComposant) return;
    // The full scene passes also include inactive renderers. Reuse the list to avoid
    // allocating two managed arrays per root during map changes and periodic repairs.
    void* liste = GetCurrentThreadId() == mainThread && !layerComponentListInUse && layerComponentList
        ? vueApi.target(layerComponentList) : nullptr;
    if (liste) layerComponentListInUse = true;
    __try {
        std::uint32_t nombre = 0;
        void** composants = nullptr;
        if (liste) {
            apiMonde.objetsRendusDansListe(racine, typeComposant, false, true, inclutInactifs, false, liste, nullptr);
            composants = LitElementsListeUnity(liste, apiMonde.champItemsListeComposants,
                                              apiMonde.champTailleListeComposants, nombre);
        } else if (void* tableau = apiMonde.objetsRendus(racine, typeComposant, inclutInactifs, nullptr)) {
            nombre = apiMonde.tailleTableau(tableau);
            composants = reinterpret_cast<void**>(static_cast<char*>(tableau) + apiMonde.enteteTableau());
        }
        for (std::uint32_t i = 0; i < nombre; ++i) {
            void* composant = composants[i];
            if (!vueApi.isAlive(composant, nullptr)) continue;
            void* objet = apiMonde.objetComposant(composant, nullptr);
            if (!vueApi.isAlive(objet, nullptr)) continue;
            if (compteur) ++(*compteur);
            const int currentLayer = apiMonde.coucheObjet(objet, nullptr);
            if (repairPrimary ? EstCoucheSecondaire(currentLayer) : currentLayer != couche) {
                apiMonde.affecteCoucheObjet(objet, couche, nullptr);
                if (compteurCorriges) ++(*compteurCorriges);
            }
        }
    } __finally {
        if (liste) layerComponentListInUse = false;
    }
}


void AppliqueCoucheArbre(void* racine, int couche,
                         unsigned* compteurRenderers, unsigned* compteurCorriges, bool inclutInactifs) {
    if (!vueApi.isAlive(racine, nullptr)) return;
    if (!inclutInactifs && apiCarte.objetActifHierarchie && !apiCarte.objetActifHierarchie(racine, nullptr)) return;
    if (apiMonde.coucheObjet(racine, nullptr) != couche) {
        apiMonde.affecteCoucheObjet(racine, couche, nullptr);
        if (compteurCorriges) ++(*compteurCorriges);
    }
    AppliqueCoucheComposants(racine, typeRendererPartage, couche, compteurRenderers, compteurCorriges, inclutInactifs);
    AppliqueCoucheComposants(racine, typeCanvasPartage, couche, nullptr, compteurCorriges, inclutInactifs);
}


bool LitRacinesScene(SceneUnity scene, void**& objets, std::uint32_t& nombre) {
    objets = nullptr;
    nombre = 0;
    if (!listeRacinesScenePartagee || !SceneDisponible(scene)) return false;
    void* liste = vueApi.target(listeRacinesScenePartagee);
    if (!liste) return false;
    apiMonde.racinesScene(&scene, liste, nullptr);
    objets = LitElementsListeUnity(liste, apiMonde.champItemsListe, apiMonde.champTailleListe, nombre);
    return true;
}


unsigned RepareCouchesArbreSessionA(void* racine) {
    if (!vueApi.isAlive(racine, nullptr)) return 0;
    unsigned corriges = 0;
    if (EstCoucheSecondaire(apiMonde.coucheObjet(racine, nullptr))) {
        apiMonde.affecteCoucheObjet(racine, 0, nullptr);
        ++corriges;
    }
    AppliqueCoucheComposants(racine, typeRendererPartage, 0, nullptr, &corriges, true, true);
    AppliqueCoucheComposants(racine, typeCanvasPartage, 0, nullptr, &corriges, true, true);
    return corriges;
}


static void RepareCouchesParentTuilesA() {
    // The host tile parent can live in DontDestroyOnLoad. Recycled tiles outside the
    // host scene must also shed their secondary layer to stay visible.
    void* parentTuilesA = nullptr;
    if (parentsTuilesSessions && etatCarteStatiqueActif != 0) {
        if (void* tableau = vueApi.target(parentsTuilesSessions)) {
            parentTuilesA = DonneesReferencesFabrique(tableau)[0];
        }
    } else if (apiCartePrete && apiCarte.champParentTuilesStatique) {
        pointeurApi.litStatique(apiCarte.champParentTuilesStatique, &parentTuilesA);
    }
    if (vueApi.isAlive(parentTuilesA, nullptr)
        && !EstSessionSecondaire(SessionDeScene(apiMonde.sceneObjet(parentTuilesA, nullptr)))) {
        const unsigned corriges = RepareCouchesArbreSessionA(parentTuilesA);
        static bool selectionACorrigee = false;
        if (tuilesCombatAASynchroniser && corriges > 0 && !selectionACorrigee) {
            selectionACorrigee = true;
            LogVerbose("combat=primary_cell_selection_layer_repaired");
        }
        tuilesCombatAASynchroniser = false;
    }
}


// Check active entities and effects before rendering. New Animator2D children
// can appear on layer 0 between full sweeps. Static tiles need no per-frame scan.
// Secondary cameras cull strictly to their own layer, so only the rendering session
// needs a pre-render repair; the primary camera sees layer 0 and syncs all sessions.
void SynchroniseCouchesEntitesSecondaires(int sessionCible) {
    if (!MondeSecondaireActif() || !apiMondePrete || !apiFabriqueEntitesPrete) return;
    static std::array<int, MAX_SESSIONS> trameDerniereSynchro = [] {
        std::array<int, MAX_SESSIONS> init;
        init.fill(-1);
        return init;
    }();
    const int trame = apiMonde.trame();
    const int debut = EstSessionSecondaire(sessionCible) ? sessionCible : PREMIERE_SESSION_SECONDAIRE;
    const int fin = EstSessionSecondaire(sessionCible) ? (sessionCible + 1) : MAX_SESSIONS;

    bool aTraiter = false;
    for (int s = debut; s < fin; ++s) {
        if (trameDerniereSynchro[s] != trame && mondes[s].cree && fabriquesEntites[s].references) {
            aTraiter = true;
            break;
        }
    }
    if (!aTraiter) return;
    GardeSectionPerf mesure(SectionPerf::SynchroEntitesActives);

    static std::array<bool, MAX_SESSIONS> correctionJournalisee{};
    for (int s = debut; s < fin; ++s) {
        if (trameDerniereSynchro[s] == trame) continue;
        trameDerniereSynchro[s] = trame;
        if (!mondes[s].cree || !fabriquesEntites[s].references) continue;
        void* tableau = vueApi.target(fabriquesEntites[s].references);
        if (!tableau) continue;
        void** racines = DonneesReferencesFabrique(tableau);
        const int couche = CoucheSession(s);
        unsigned corriges = 0;
        for (void* objet : {racines[3], racines[4]}) {
            AppliqueCoucheArbre(objet, couche, nullptr, &corriges, false);
        }
        if (corriges > 0 && !correctionJournalisee[s]) {
            correctionJournalisee[s] = true;
            char msg[128]{};
            _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                         "world=entity_layer_repaired_before_render session=%c repaired=%u",
                         LettreSession(s), corriges);
            LogVerbose(msg);
        }
    }
    ClearLayerComponents();
}


static void ScanSceneLayers(int s, bool fullScan, ULONGLONG now) {
    const bool primary = s == 0;
    auto& scene = rendusSessions[s];
    if (fullScan || scene.layerSweepScene != scene.scene) {
        scene.layerSweepScene = scene.scene;
        scene.nextLayerRoot = 0;
    }

    const auto scanStart = PerfHorloge();
    using Clock = std::chrono::steady_clock;
    const auto deadline = fullScan ? Clock::time_point::max() : Clock::now() + std::chrono::milliseconds(1);
    unsigned roots = 0;
    unsigned renderers = 0;
    void** objects = nullptr;
    std::uint32_t count = 0;
    __try {
        if (LitRacinesScene(scene.scene, objects, count)) {
            // Read a fresh root list for every slice. Unity objects can move or be destroyed
            // between frames, and a background sweep must not retain those objects.
            while (scene.nextLayerRoot < count) {
                void* root = objects[scene.nextLayerRoot++];
                if (primary) {
                    RepareCouchesArbreSessionA(root);
                } else if (vueApi.isAlive(root, nullptr)) {
                    ++roots;
                    AppliqueCoucheArbre(root, CoucheSession(s), fullScan ? &renderers : nullptr);
                }
                if (!fullScan && Clock::now() >= deadline) break;
            }
        }
        if (scene.nextLayerRoot >= count) {
            scene.nextLayerRoot = 0;
            scene.nextLayerSweep = now + (primary ? 2000 : 500);
            if (primary) RepareCouchesParentTuilesA();
        }
        if (fullScan && !primary) {
            mondes[s].dernieresRacinesB = roots;
            mondes[s].derniersRenderersB = renderers;
        }
    } __finally {
        ClearLayerComponents();
        ClearLayerList(listeRacinesScenePartagee, apiMonde.clearRootList);
        PerfAjouteSection(primary ? SectionPerf::SynchroPoolA : SectionPerf::SynchroCouchesB, scanStart);
    }
}


void SynchroniseCouchesScenes(int firstReadyScene) {
    if (!MondeSecondaireActif()) return;
    const ULONGLONG maintenant = GetTickCount64();
    const bool firstReadyPass = EstSessionSecondaire(firstReadyScene);
    bool fullScanRan = false;
    int nbCamerasConnues = 1;
    std::array<bool, MAX_SESSIONS> due{};
    for (int s = 1; s < MAX_SESSIONS; ++s) {
        auto& m = mondes[s];
        const auto& scene = rendusSessions[s];
        if (!m.cree || !SceneDisponible(scene.scene)) continue;
        ++nbCamerasConnues;
        if (firstReadyPass ? s == firstReadyScene : (m.couchesASynchroniser && !fullScanRan)) {
            m.couchesASynchroniser = false;
            ScanSceneLayers(s, true, maintenant);
            fullScanRan = true;
        } else if (!firstReadyPass) {
            due[s] = scene.layerSweepScene != scene.scene || maintenant >= scene.nextLayerSweep;
        }
    }

    if (fullScanRan) {
        due.fill(false);
    } else if (!firstReadyPass) {
        const auto& primary = rendusSessions[0];
        due[0] = (primary.layerSweepScene != primary.scene || maintenant >= primary.nextLayerSweep)
            && SceneDisponible(primary.scene);
    }
    static SceneSweepSchedule<MAX_SESSIONS> schedule;
    const int periodicScene = schedule.Select(apiMonde.trame(), due);
    if (EstSessionValide(periodicScene)) {
        if (periodicScene > 0 && rendusSessions[periodicScene].nextLayerRoot == 0) {
            PerfCompteSynchroCouches(OrigineSynchroCouches::Timer500ms);
        }
        ScanSceneLayers(periodicScene, false, maintenant);
    }
    if (!fullScanRan && (!EstSessionValide(periodicScene) || rendusSessions[periodicScene].nextLayerRoot != 0)) return;

    if (apiMonde.nombreCameras(nullptr) > nbCamerasConnues) {
        if (void* cameras = apiMonde.toutesCameras(nullptr)) {
            const auto nbCameras = apiMonde.tailleTableau(cameras);
            auto* tableau = reinterpret_cast<void**>(static_cast<char*>(cameras) + apiMonde.enteteTableau());
            for (std::uint32_t i = 0; i < nbCameras; ++i) {
                void* cam = tableau[i];
                if (!InstanceVivante(cam, vueApi.cameraClass)) continue;
                bool estCamSecondaire = false;
                for (int s = 1; s < MAX_SESSIONS; ++s) {
                    if (cam == amorcages[s].cameraB) {
                        estCamSecondaire = true;
                        break;
                    }
                }
                if (estCamSecondaire) continue;
                const int masque = apiMonde.masqueCamera(cam, nullptr);
                if ((masque & MASQUE_TOUTES_SECONDAIRES) != 0) {
                    apiMonde.affecteMasqueCamera(cam, masque & ~MASQUE_TOUTES_SECONDAIRES, nullptr);
                }
            }
        }
    }
}


void MaintientMasqueCamera(void* camera, int s) {
    const int masque = apiMonde.masqueCamera(camera, nullptr);
    if (EstSessionSecondaire(s)) {
        const int cible = MasqueCoucheSession(s);
        if (masque != 0 && masque != cible) {
            apiMonde.affecteMasqueCamera(camera, cible, nullptr);
        }
        return;
    }
    if ((masque & MASQUE_TOUTES_SECONDAIRES) != 0) {
        apiMonde.affecteMasqueCamera(camera, masque & ~MASQUE_TOUTES_SECONDAIRES, nullptr);
    }
}


void AppelRenduCamera(void* contexte, void* camera, bool derniere, const void* original, const void* methode) {
    const auto rend = reinterpret_cast<void (*)(void*, void*, bool, const void*)>(original);
    const bool threadRendu = GetCurrentThreadId() == mainThread;
    if (!MondeSecondaireActif() || !threadRendu || !camera) {
        rend(contexte, camera, derniere, methode);
        if (threadRendu && camera && ValidationMoteurNeutre()) {
            static bool observe = false;
            static unsigned trames = 0;
            static ULONGLONG prochainReleve = GetTickCount64() + 5000;
            if (!observe) {
                observe = true;
                LogVerbose("neutral_host=camera_render_observed");
            }
            ++trames;
            const ULONGLONG maintenant = GetTickCount64();
            if (maintenant >= prochainReleve) {
                char message[80]{};
                _snprintf_s(message, sizeof(message), _TRUNCATE, "neutral_host=camera_frames count=%u", trames);
                LogVerbose(message);
                prochainReleve = maintenant + 5000;
                trames = 0;
            }
        }
        return;
    }
    int s = 0;
    for (int k = 1; k < MAX_SESSIONS; ++k) {
        if (mondes[k].cree && camera == amorcages[k].cameraB) {
            s = k;
            break;
        }
    }
    // Throttle the hidden host separately from covered account windows, which still
    // need live taskbar and Alt-Tab previews. Check before per-frame layer repairs
    // so skipped host frames do not walk secondary entity trees.
    static std::uint64_t dernierRenduHoteNeutreMs = 0;
    if (s == 0 && HoteUnityNeutre() && !ValidationMoteurNeutre()) {
        if ((compteurTramesRendu % 60ULL) != 0ULL
            || !AllowThrottledRender(GetTickCount64(), dernierRenduHoteNeutreMs, NeutralHostMinIntervalMs)) {
            return;
        }
    }
    static std::uint64_t dernierRenduPrimaireCouvertMs = 0;
    if (s == 0 && IsViewCovered(0) && FenetreSecondaireAuPremierPlan()) {
        if ((compteurTramesRendu % CoveredPreviewFrameInterval) != 0ULL
            || !AllowThrottledRender(GetTickCount64(), dernierRenduPrimaireCouvertMs, CoveredPreviewMinIntervalMs)) {
            return;
        }
    }
    static int lastLayerCheck = -1;
    const int frame = apiMonde.trame();
    if (lastLayerCheck != frame) {
        lastLayerCheck = frame;
        SynchroniseCouchesScenes();
    } else if (EstSessionSecondaire(s) && mondes[s].couchesASynchroniser) {
        // Limit mid-frame repairs to the rendering camera's scene during concurrent logins.
        SynchroniseCouchesScenes(s);
    }
    SynchroniseCouchesEntitesSecondaires(s);
    MaintientMasqueCamera(camera, s);
    auto& rendu = rendusSessions[s];
    if (s == 0 && (!rendu.camera || camera != vueApi.target(rendu.camera))) {
        if (camera != apiAmorcage.cameraPrincipale(nullptr)) {
            rend(contexte, camera, derniere, methode);
            return;
        }
        RelacheCameraScene(rendu, 0);
        rendu.camera = vueApi.keepWeak(camera, false);
        rendu.sceneCameraInitiale = apiMonde.sceneCamera(camera, nullptr);
        rendu.masqueCameraInitial = apiMonde.masqueCamera(camera, nullptr);
        rendu.masqueInitialConnu = true;
        MaintientMasqueCamera(camera, 0);
        IsoleVolumeCameraPrincipale(camera);
        if (SceneDisponible(rendu.sceneCameraInitiale) && SessionDeScene(rendu.sceneCameraInitiale) == 0) {
            rendu.scene = rendu.sceneCameraInitiale;
        }
    }
    if (s == 0 && !SceneDisponible(rendu.scene)) rendu.scene = apiMonde.sceneActive(nullptr);
    const bool sceneInvalide = !rendu.camera || (s == 0 && SessionDeScene(rendu.scene) != 0) || !MaintientSceneCamera(rendu, camera);
    if (sceneInvalide) {
        if (EstSessionSecondaire(s)) {
            if (amorcages[s].etat != EtatAmorcage::AArreter) Log("world=camera_scene_lost");
            amorcages[s].etat = EtatAmorcage::AArreter;
            return;
        }
    }
    if (EstSessionSecondaire(s) && amorcages[s].etat == EtatAmorcage::AArreter) return;

    const auto avant = EntreContexteVisuel(s, OrigineBascule::RenduCamera);
    const std::uint64_t tCam = PerfHorloge();
    __try {
        if (s == 0 && tuilesCombatAASynchroniser) RepareCouchesParentTuilesA();
        RejoueGlobalesShaderSession(camera, s);
        rend(contexte, camera, derniere, methode);
        PerfAjouteSection(EstSessionSecondaire(s) ? SectionPerf::RenduCameraB : SectionPerf::RenduCameraA, tCam);
        if (EstSessionSecondaire(s)) TermineRenduVue(s);
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


void SuitRenduDeCarte(void* chargeur, int s) {
    if (!EstSessionValide(s)) return;
    auto& courant = rendusSessions[s];
    void* rendu = nullptr;
    api.fieldGetValue(chargeur, apiMonde.champRendu, &rendu);
    if (rendu) {
        for (int k = 0; k < MAX_SESSIONS; ++k) {
            if (k == s) continue;
            if (rendusSessions[k].proprietaireCarte && rendu == vueApi.target(rendusSessions[k].proprietaireCarte)) {
                Log("world=loaders_sharing_renderer");
                if (EstSessionSecondaire(s)) amorcages[s].etat = EtatAmorcage::AArreter;
                return;
            }
        }
        if (api.objectGetClass(rendu) == apiMonde.classeRendu) {
            if (courant.proprietaireCarte && rendu == vueApi.target(courant.proprietaireCarte)) return;
            if (void* reference = vueApi.keepWeak(rendu, false)) {
                if (courant.proprietaireCarte) vueApi.release(courant.proprietaireCarte);
                courant.proprietaireCarte = reference;
                return;
            }
        }
    }
    if (EstSessionSecondaire(s)) {
        Log("world=renderer_without_owner");
        amorcages[s].etat = EtatAmorcage::AArreter;
    }
}


bool IsoleRacineCarte(int s, void* objet) {
    if (!EstSessionSecondaire(s)) return false;
    auto& m = mondes[s];
    const auto scene = rendusSessions[s].scene;
    if (!m.cree || !SceneDisponible(scene)
        || !InstanceVivante(objet, apiAmorcage.classeObjet)) {
        return false;
    }
    void** disponible = nullptr;
    for (void*& handle : m.racines) {
        void* racine = handle ? vueApi.target(handle) : nullptr;
        if (racine == objet) {
            disponible = &handle;
            break;
        }
        if (!disponible && !vueApi.isAlive(racine, nullptr)) disponible = &handle;
    }
    if (!disponible) return false;
    if (!*disponible || vueApi.target(*disponible) != objet) {
        if (*disponible) vueApi.release(*disponible);
        *disponible = vueApi.keepWeak(objet, false);
        if (!*disponible) return false;
    }
    if (apiMonde.sceneObjet(objet, nullptr) != scene) apiMonde.deplaceObjet(objet, scene, nullptr);
    AppliqueCoucheArbre(objet, CoucheSession(s));
    m.couchesASynchroniser = true;
    PerfCompteSynchroCouches(OrigineSynchroCouches::RacineCarte);
    m.prochainControle = 0;
    return apiMonde.sceneObjet(objet, nullptr) == scene;
}


void RattacheRacineCarte(int s, void* objet) {
    if (!EstSessionSecondaire(s)) return;
    __try {
        if (IsoleRacineCarte(s, objet)) return;
        if (vueApi.isAlive(objet, nullptr)) apiAmorcage.activeObjet(objet, false, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("world=root_isolation_exception");
    }
    Log("world=root_not_isolated");
    amorcages[s].etat = EtatAmorcage::AArreter;
}


bool RenduCarteSecondairePresent(int s) {
    if (!EstSessionSecondaire(s)) return false;
    bool renduPresent = false;
    for (void* handle : mondes[s].racines) {
        void* racine = handle ? vueApi.target(handle) : nullptr;
        if (!vueApi.isAlive(racine, nullptr)) continue;
        if (apiMonde.sceneObjet(racine, nullptr) != rendusSessions[s].scene) {
            Log("world=root_left_scene");
            amorcages[s].etat = EtatAmorcage::AArreter;
            return false;
        }
        if (!renduPresent) renduPresent = apiMonde.premierComposantEnfant(racine, typeRendererPartage, false, nullptr) != nullptr;
    }
    return renduPresent;
}


void ActualiseMondeSecondaire(int s) {
    if (!EstSessionSecondaire(s)) return;
    auto& m = mondes[s];
    auto& amorce = amorcages[s];
    if (!m.cree || !rendusSessions[s].proprietaireCarte || !amorce.cameraB || !amorce.panneauB
        || amorce.etat == EtatAmorcage::AArreter || !SceneDisponible(rendusSessions[s].scene)
        || !apiMonde.physiqueValide(&m.physique)) {
        return;
    }
    GardeSectionPerf gardePhys(SectionPerf::MondePhysique);
    const double temps = apiMonde.tempsPhysique();
    const float pas = apiMonde.pasPhysique();
    if (std::isfinite(temps) && std::isfinite(pas) && pas > 0 && temps > m.tempsPhysique) {
        constexpr int toutesEtapes = 7;
        constexpr int toutesOptions = 3;
        const int iterations = static_cast<int>(std::fmin(8, std::round((temps - m.tempsPhysique) / pas)));
        for (int i = 0; i < iterations; ++i) {
            apiMonde.simule(&m.physique, pas, toutesEtapes, toutesOptions);
        }
        m.tempsPhysique = temps;
    }
    const ULONGLONG maintenant = GetTickCount64();
    if (maintenant < m.prochainControle) return;
    m.prochainControle = maintenant + (m.affiche ? 500 : 100);
    m.affiche = RenduCarteSecondairePresent(s);
    if (m.affiche && !m.journalise) {
        m.journalise = true;
        char msg[80]{};
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "session=map_visible session=%c", LettreSession(s));
        Log(msg);
    }
    if (m.affiche && !m.journaliseIsolationCouches) {
        SynchroniseCouchesScenes(s);
        m.journaliseIsolationCouches = true;
        void* cameraA = rendusSessions[0].camera ? vueApi.target(rendusSessions[0].camera) : nullptr;
        const unsigned maskA = InstanceVivante(cameraA, vueApi.cameraClass)
            ? static_cast<unsigned>(apiMonde.masqueCamera(cameraA, nullptr)) : 0u;
        const unsigned maskS = InstanceVivante(amorce.cameraB, vueApi.cameraClass)
            ? static_cast<unsigned>(apiMonde.masqueCamera(amorce.cameraB, nullptr)) : 0u;
        char message[176]{};
        _snprintf_s(message, sizeof(message), _TRUNCATE,
                     "world=layer_isolation_active session=%c roots=%u renderers=%u mask_a=0x%08x mask_s=0x%08x",
                     LettreSession(s), m.dernieresRacinesB, m.derniersRenderersB, maskA, maskS);
        LogVerbose(message);
    }
}


std::uintptr_t AppelMonde(void* argument, std::uintptr_t suivant, void* proprietaire, AppelSession appel,
                         const void* original, const void* methode, void* troisieme) {
    const bool surThread = apiCartePrete && mainThread == GetCurrentThreadId();
    auto cameraDeSession = [](int s) -> void* {
        if (!EstSessionSecondaire(s)) return nullptr;
        const auto* sess = sessionsPubliees[s].load(std::memory_order_acquire);
        if (!sess || sess->compositeur != amorcages[s].compositeur) return nullptr;
        return InstanceVivante(amorcages[s].cameraB, vueApi.cameraClass) ? amorcages[s].cameraB : nullptr;
    };
    switch (appel) {
    case AppelSession::CameraServiceCarte:
        if (surThread) {
            const int s = SessionDuServiceCarte(apiCarte.camera, proprietaire);
            if (EstSessionSecondaire(s)) {
                return reinterpret_cast<std::uintptr_t>(cameraDeSession(s));
            }
        }
        return reinterpret_cast<std::uintptr_t (*)(const void*)>(original)(methode);
    case AppelSession::CameraChargementCarte:
        if (surThread) {
            const int s = SessionDuServiceCarte(apiCarte.chargement, proprietaire);
            if (EstSessionSecondaire(s)) {
                void* camera = cameraDeSession(s);
                if (!camera) {
                    amorcages[s].etat = EtatAmorcage::AArreter;
                    apiAmorcage.leveException(vueApi.target(amorcages[s].referenceErreur));
                    return 0;
                }
                troisieme = camera;
            }
        }
        return reinterpret_cast<std::uintptr_t (*)(void*, std::uintptr_t, void*, const void*)>(original)(
            argument, suivant, troisieme, methode);
    case AppelSession::AppuiCarte:
    case AppelSession::AppuiDroitCarte:
    case AppelSession::MaintienCarte:
    case AppelSession::RelacheCarte:
    case AppelSession::RelacheDroitCarte:
        if (surThread) {
            int s = SessionDuServiceCarte(apiCarte.cellules, proprietaire);
            if (!EstSessionSecondaire(s)) s = SessionDuServiceCarte(apiCarte.curseur, proprietaire);
            if (EstSessionSecondaire(s)) {
                if (!mondes[s].affiche || !FocusCarteSession(s)) return false;
                auto& bouton = mondes[s].boutons[(appel == AppelSession::AppuiDroitCarte
                                                  || appel == AppelSession::RelacheDroitCarte) ? 1 : 0];
                const int trame = apiMonde.trame();
                if (appel == AppelSession::MaintienCarte) return bouton.Maintenu(trame);
                if (appel == AppelSession::RelacheCarte || appel == AppelSession::RelacheDroitCarte) {
                    return bouton.LitRelache(trame);
                }
                const bool recu = bouton.appui.Lire(trame);
                if (recu && !appuiCarteBObserve) {
                    appuiCarteBObserve = true;
                    LogVerbose("input=map_press_forwarded");
                }
                return recu;
            }
        }
        if (surThread && FenetreSecondaireAuPremierPlan()) return false;
        {
            const bool recu = reinterpret_cast<bool (*)(void*, const void*)>(original)(argument, methode);
            if (recu && surThread && MondeSecondaireActif() && !appuiCarteAObserve && appel == AppelSession::AppuiCarte) {
                appuiCarteAObserve = true;
                LogVerbose("input=primary_map_press_received");
            }
            return recu;
        }
    case AppelSession::RayonCarte:
        if (surThread) {
            int s = SessionDuServiceCarte(apiCarte.interaction, proprietaire);
            if (!EstSessionSecondaire(s)) s = SessionDuServiceCarte(apiCarte.cellules, proprietaire);
            if (!EstSessionSecondaire(s)) s = SessionDuServiceCarte(apiCarte.curseur, proprietaire);
            if (EstSessionSecondaire(s)) {
                void* camera = cameraDeSession(s);
                Coordonnees3 position{};
                if (camera && PositionCarteSession(s, position)) {
                    return reinterpret_cast<std::uintptr_t (*)(void*, void*, const Coordonnees3*, const void*)>(original)(
                        argument, camera, &position, methode);
                }
                *static_cast<RayonCarteUnity*>(argument) = {};
                return reinterpret_cast<std::uintptr_t>(argument);
            }
        }
        return reinterpret_cast<std::uintptr_t (*)(void*, std::uintptr_t, void*, const void*)>(original)(
            argument, suivant, troisieme, methode);
    case AppelSession::ProprietaireRenduCarte:
        if (MondeSecondaireActif() && GetCurrentThreadId() == mainThread && proprietaire
            && api.objectGetClass(proprietaire) == apiCarte.chargement.classe) {
            void* bus = nullptr;
            api.fieldGetValue(proprietaire, apiCarte.chargement.champBus, &bus);
            const int s = SessionDuBusVisuel(bus);
            if (EstSessionValide(s)) SuitRenduDeCarte(proprietaire, s);
        }
        return reinterpret_cast<std::uintptr_t (*)(void*, std::uintptr_t, void*)>(original)(
            argument, suivant, troisieme);
    case AppelSession::CreeRacineCarte:
        reinterpret_cast<void (*)(void*, std::uintptr_t, const void*)>(original)(argument, suivant, methode);
        if (MondeSecondaireActif() && GetCurrentThreadId() == mainThread && proprietaire) {
            for (int s = 1; s < MAX_SESSIONS; ++s) {
                if (rendusSessions[s].proprietaireCarte && proprietaire == vueApi.target(rendusSessions[s].proprietaireCarte)) {
                    RattacheRacineCarte(s, argument);
                    return 0;
                }
            }
            auto& renduA = rendusSessions[0];
            if (renduA.proprietaireCarte && proprietaire == vueApi.target(renduA.proprietaireCarte)
                && !SceneDisponible(renduA.sceneCameraInitiale)) {
                const auto scene = apiMonde.sceneObjet(argument, nullptr);
                if (SessionDeScene(scene) == 0 && SceneDisponible(scene)) renduA.scene = scene;
            }
        }
        return 0;
    default:
        return 0;
    }
}


void PrepareInteractionAvecParent(void* automate, const void* original, const void* methode) {
    void* precedent = parentPendantActivation;
    void* service = nullptr;
    if (automate && apiInstancesVuesPrete) {
        std::memcpy(&service, static_cast<const char*>(automate) + 0x10, sizeof(service));
    }
    const int s = SessionProprietaireSecondaire(service, apiCarte.interaction.champBus);
    auto* opt = OptionsDeSession(s);
    parentPendantActivation = opt ? InterlockedCompareExchangePointer(&opt->parentVues, nullptr, nullptr) : nullptr;
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(automate, methode);
    } __finally {
        parentPendantActivation = precedent;
    }
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
