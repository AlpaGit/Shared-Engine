#pragma once

#include "runtime/runtime_state.h"
#include "runtime/retention.h"
#include "engine_types.h"
#include "session_abi.h"
#include "session_slots.h"
#include "urp_camera_fields.h"
#include <array>
#include <vector>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

struct ServiceCarte {
    void* classe;
    void* champBus;
};

struct RenduZoneCarte {
    void* classe;
    void* champCarte;
};

struct ChampValeurTu {
    void* champ;
    std::size_t offset;
    std::size_t taille;
};

struct ApiCarte {
    ServiceCarte camera;
    ServiceCarte chargement;
    ServiceCarte cellules;
    ServiceCarte curseur;
    ServiceCarte interaction;
    ServiceCarte masqueMonde;
    ServiceCarte frustum;
    void* classeServiceCameraEow;
    void* champCameraEow;
    void* champParentTuilesStatique;
    void* classeCameraDragTj;
    void* champDragCameraStatique;
    std::array<void*, 4> champsFrustumFormes;
    void* champFrustumFleche;
    void* champColliderFrustum;
    void* classePrevisuCombat;
    void* champBusPrevisuCombat;
    void* classePlacementReseau;
    void* champServicePlacement;
    void* classeServicePlacement;
    void* champBusPlacement;
    void* classeTourCombat;
    void* champBusTourCombat;
    void* classeRepriseCombat;
    void* champBusRepriseCombat;
    void* classeDelegue;
    void* champCibleDelegue;
    void* classeSelectionCellules;
    void* champRenduSelection;
    void* classeDragAndDrop;
    void* champBusDragAndDrop;
    void* classeMenuContextuel;
    void* champCellulesMenuContextuel;
    void* classeCarteUiFhw;
    void* champElementCarteUiFhw;
    void* champElementDragCarteUiFhw;
    void* classeTransitionEpa;
    void* champCameraTransitionEpa;
    void* champObjetTransitionEpa;
    void* classeTitreEyb;
    void* champBusTitreEyb;
    void* champTuRenduUe;
    void* champTtRenduUe;
    void* champStagingTtTu;
    void* champMapIdTu;
    void* champMapIdTt;
    void* classeTu;
    void* champDictVentTu;
    void* champDictVaguesTu;
    void* champTexBruitTu;
    void* champPostProcessTu;
    void* champRefractionTu;
    std::vector<ChampValeurTu> champsValeurTu;
    void* classeDictTexTu;
    void* champDictTexCompte;
    const void* ctorDictTexTu;
    const void* methodeAppliqueGlobalesUe;
    void* champStagingUe;
    void* classeStagingEoz;
    void* champStagingManagerEoz;
    void* champFreqManagerStaging;
    void* champSyncOffsetFreq;
    void* champIdSyncTimeShader;
    void (*shaderSetGlobalFloat)(int, float, const void*);
    void* champTexturesTt;
    void* champListeTexItems;
    void* champListeTexTaille;
    std::array<void*, 4> champsTexturesTu;
    void* classeUrpCameraData;
    void* typeUrpCameraData;
    UrpCameraFields urp;
    void* classeIconesEntitesEwm;
    void* champBusIconesEwm;
    void* champObjetIconesEwm;
    void* champPoolIconesEwm;
    void* champObjetPoolEwk;
    void* classeTextesExu;
    void* champParentTextesExu;
    void* classeAnimator2D;
    void* typeAnimator2D;
    void* champAnimDefinition;
    void* champAnimSkin;
    void* champAnimSkinsListe;
    void* champListeSkinsItems;
    void* champListeSkinsTaille;
    void* classeUu;
    void* champDglbUu;
    void (*releaseCarteUu)(int, void*, const void*);
    void* champEntriesDglb;
    void* champCountDglb;
    void* champEntriesMapUu;
    void* champCountMapUu;
    void* champFreeCountMapUu;
    std::int32_t tailleEntreeDglb;
    std::size_t offsetHashDglb;
    std::size_t offsetKeyDglb;
    std::size_t offsetValueDglb;
    std::int32_t tailleEntreeMapUu;
    std::size_t offsetHashMapUu;
    std::size_t offsetKeyMapUu;
    void* classeMhy;
    void* champFhodMhy;
    void* champFhnyMhy;
    void* champCountFhodMhy;
    void* champFreeCountFhodMhy;
    void* champCountFhnyMhy;
    void* champFreeCountFhnyMhy;
    // Optional handles for periodic managed heap diagnostics.
    void* champAddrInstance;
    void* champAddrRes2Handle;
    void* champAddrRes2HandleEntries;
    void* champAddrRes2HandleCount;
    void* champAddrRes2HandleFree;
    std::int32_t tailleEntreeRes2Handle;
    std::size_t offsetHashRes2Handle;
    std::size_t offsetKeyRes2Handle;
    std::size_t offsetValueRes2Handle;
    std::int32_t tailleValueRes2Handle;
    const void* methodeAddrReleaseHandle;
    void* champAddrSceneInst;
    void* champAddrSceneInstCount;
    void* champAddrRm;
    void* champRmOpCache;
    void* champRmOpCacheCount;
    void* champRmOpCacheFree;
    void* champRmInstOps;
    void* champRmInstOpsCount;
    void* champRmDefCb;
    void* champRmDefCbSize;
    std::array<RenduZoneCarte, 6> rendusZones;
    const void* litPositionTransform;
    const void* ecritPositionTransform;
    const void* litRotationTransform;
    const void* ecritRotationTransform;
    void (*copieCamera)(void*, void*, const void*);
    void (*masqueEvenements)(void*, int, const void*);
    float (*litTailleOrtho)(void*, const void*);
    void (*ecritTailleOrtho)(void*, float, const void*);
    Coordonnees3 (*ecranVersMonde)(void*, Coordonnees3, const void*);
    Coordonnees3 (*mondeVersLocal)(void*, Coordonnees3, const void*);
    bool (*comportementActif)(void*, const void*);
    bool (*objetActifHierarchie)(void*, const void*);
    void (*frustumOnMouseEnter)(void*, const void*);
    void (*frustumOnMouseOver)(void*, const void*);
    void (*frustumOnMouseExit)(void*, const void*);
    void (*frustumOnMouseDown)(void*, const void*);
    void (*frustumOnMouseUpAsButton)(void*, const void*);
};

struct RayonCarteUnity {
    Coordonnees3 origine;
    Coordonnees3 direction;
};
static_assert(sizeof(RayonCarteUnity) == 24);

inline ApiCarte apiCarte{};
inline bool apiCartePrete = false;
inline std::array<void*, MAX_SESSIONS> eowSecondaires{};
inline std::array<bool, MAX_SESSIONS> cameraEowUnifiee{};
inline std::array<void*, MAX_SESSIONS> fbeSecondaires{};
inline std::array<void*, MAX_SESSIONS> gphSecondaires{};
inline std::array<void*, MAX_SESSIONS> exuSecondaires{};
inline std::array<void*, MAX_SESSIONS> regenVieHhSessions{};
inline std::array<void*, MAX_SESSIONS> snapshotTuGlobales{};
inline std::array<std::uint8_t, MAX_SESSIONS> drapeauRefractionTu{};
inline int derniereSessionGlobalesShader = -1;
inline bool rejeuGlobalesShaderEnCours = false;
inline bool textesFlottantsBObserves = false;
inline bool globalesShaderIsoleesObservees = false;
inline bool volumeCameraAIsole = false;
inline std::array<void*, MAX_SESSIONS> frustumSurvoles{};
inline std::array<void*, MAX_SESSIONS> frustumPresses{};
inline std::array<bool, MAX_SESSIONS> frustumBoutonGauchePrecedent{};
inline bool frustumBSurvolObserve = false;
inline bool frustumBClicObserve = false;
inline bool previsuCombatBObservee = false;
inline bool previsuThreadPrincipalBObserve = false;
inline bool popupQuantiteBObservee = false;
inline bool placementCombatBObserve = false;
inline bool cheminCombatBObserve = false;
inline bool delaiCombatBObserve = false;
inline bool sequenceurGphBObserve = false;
inline bool selectionCellulesBObservee = false;
inline bool dragObjetBObserve = false;
inline bool dragCarteUiBObserve = false;
inline bool menuContextuelBObserve = false;
inline bool transitionCarteEpaBObservee = false;
inline bool viePersonnageBObservee = false;
inline bool flouPanneauBIgnoreObserve = false;
inline bool fenetreHwndBObservee = false;
inline bool purgeUuEnsembleDiffereeObservee = false;
inline bool purgeUuSelectiveObservee = false;
inline bool purgeUuCarteProtegeeObservee = false;
inline bool regenVieHhBObservee = false;
inline bool automateEntitesBObserve = false;
inline bool ongletOptionsBObserve = false;
struct AssetAnimeDiffere {
    void* handle;
    const void* original;
    const void* methode;
    int compte;
    RetentionStamp retention{};
};
struct CarteUuDifferee {
    int ensemble;
    std::int64_t mapId;
    void* cleHandle;
    ULONGLONG differeeDepuisMs;
    RetentionStamp retention{};
};
struct TextureCarteDifferee {
    void* handle;
    const void* original;
    const void* methode;
    bool autoriseAssets;
    std::int64_t mapId;
    RetentionStamp retention{};
};
inline bool assetAnimeProtegeObserve = false;
inline bool protectionLiberationMhyActive = false;
inline std::vector<void*> assetsAnimesVivants;
inline int trameCacheAssetsAnimes = -1;
inline int tramePurgeAssetsAnimes = -1;
inline std::vector<AssetAnimeDiffere> assetsAnimesDifferees;
inline std::vector<CarteUuDifferee> cartesUuDifferees;
inline std::vector<TextureCarteDifferee> texturesCarteDifferees;
inline std::uint32_t totalMhyDifferesLiberes = 0;
inline std::uint32_t totalMhyExcedentairesLiberes = 0;
inline std::uint32_t totalUuDifferesLiberes = 0;
inline std::uint32_t totalUuPreloadD0Liberes = 0;
inline std::uint32_t totalTexDiffereesLiberees = 0;
inline bool purgeMhyDiffereeObservee = false;
inline bool purgeUuDiffereeObservee = false;
inline bool purgeUuPreloadObservee = false;
inline bool purgeTexDiffereeObservee = false;
inline ULONGLONG prochainNettoyageAssetsFermetureMs = 0;
inline ULONGLONG prochainNettoyageAssetsPeriodiqueMs = 0;
inline ULONGLONG prochainTrimMemoireFermetureMs = 0;
inline thread_local int sessionEnPreloadUe = SESSION_INDETERMINEE;
inline bool donneesUrpCameraBCopiees = false;
inline bool rafraichissementSlotBObserve = false;
inline bool iconesEntitesBObservees = false;
inline bool textureCarteProtegeeObservee = false;

bool LieApiCarte(HMODULE jeu);
int SessionDuServiceCarte(const ServiceCarte& service, void* proprietaire);

void LibereEtatCarteStatique();
bool PrepareEtatCarteStatique(int s);
void ChangeEtatCarteStatique(int compte);

void AppelFpsChargementCarteErf(int cadence, const void* original, const void* methode);

void AppelTransitionCarteEpa(void* service, std::uintptr_t arg, AppelSession appel, const void* original, const void* methode);

void AppelUuReleaseEnsemble(int ensemble, const void* original, const void* methode);
void AppelUuReleaseCarte(int ensemble, void* mapIdChaine, const void* original, const void* methode);
void PurgeCartesUuDiffereesEnAttente();
void PurgeAssetsApresFermetureSession();
void PlanifieNettoyageAssetsFermeture(ULONGLONG delaiMs = 1500ULL);
bool PurgeAssetsInutilisesSiPlanifie(ULONGLONG maintenantMs = 0);
bool PurgeAssetsInutilisesPeriodiqueSiPlanifie(ULONGLONG maintenantMs = 0);
bool TrimMemoireApresFermetureSiPlanifie(ULONGLONG maintenantMs = 0);
std::uintptr_t AppelMhyNettoyage(bool definitions, const void* original, const void* methode);
void AppelMhyLibereAssetVivant(void* asset, const void* original, const void* methode);
void LibereCachesAssetsDifferes(bool fermetureTotale = false);
bool ParseMapIdIl2Cpp(void* chaine, std::int64_t& outMapId);
void FormateDiagnosticMemoireAssets(char* buffer, std::size_t taille);
void FormateDiagnosticTasManage(char* buffer, std::size_t taille);

void AppelDetruitTextureCarteUe(void* objet, bool autoriseAssets, const void* original, const void* methode);

void SuitRenduDeCarte(void* chargeur, int s);
bool IsoleRacineCarte(int s, void* objet);
void RattacheRacineCarte(int s, void* objet);
bool RenduCarteSecondairePresent(int s);

bool FocusCarteSession(int s);
bool CarteSecondaireVisible(int s);
void AnnuleAppuisCarte(int s);

void OrienteEntreeCarte(int s, void* panneau, Coordonnees2 positionPanneau, const EvenementFenetre& entree);
bool PositionCarteSession(int s, Coordonnees3& position);

void AppelMiseAJourCarte(void* controleur, const void* original, const void* methode);

void AppelModeArrierePlanCarte(void* receveur, const void* original, const void* methode);
void AppelAutomateCarte(void* automate, AppelSession appel, const void* original, const void* methode);

RectangleUnity ZoneRenduSession(int s);

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
