#include "map_state.h"
#include "deferred_cleanup.h"
#include "host/host_hooks.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "presentation/view_state.h"
#include "world_state.h"
#include <algorithm>
#include <cstdio>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

// Reuse the staging allocation between sweeps. No retained handles between calls.
std::vector<AssetAnimeDiffere> animationBatch;

bool LitMapIdDepuisUe(void* ue, std::int64_t& mapActuelle, std::int64_t& mapAffichee) {
    mapActuelle = 0;
    mapAffichee = 0;
    if (!ue || !apiCartePrete) return false;
    void* tu = nullptr;
    void* tt = nullptr;
    api.fieldGetValue(ue, apiCarte.champTuRenduUe, &tu);
    api.fieldGetValue(ue, apiCarte.champTtRenduUe, &tt);
    if (tu) api.fieldGetValue(tu, apiCarte.champMapIdTu, &mapActuelle);
    if (tt) api.fieldGetValue(tt, apiCarte.champMapIdTt, &mapAffichee);
    return tu != nullptr || tt != nullptr;
}

bool LitMapIdPreloadDepuisUe(void* ue, std::int64_t& mapPreload) {
    mapPreload = 0;
    if (!ue || !apiCartePrete || !apiCarte.champStagingTtTu) return false;
    void* tu = nullptr;
    api.fieldGetValue(ue, apiCarte.champTuRenduUe, &tu);
    if (!tu) return false;
    void* stagingTt = nullptr;
    api.fieldGetValue(tu, apiCarte.champStagingTtTu, &stagingTt);
    if (!stagingTt) return false;
    api.fieldGetValue(stagingTt, apiCarte.champMapIdTt, &mapPreload);
    return true;
}

void CollecteAssetsAnimesScene(SceneUnity scene) {
    if (!SceneDisponible(scene)) return;
    void** racines = nullptr;
    std::uint32_t nbRacines = 0;
    if (!LitRacinesScene(scene, racines, nbRacines)) return;
    for (std::uint32_t i = 0; i < nbRacines; ++i) {
        void* racine = racines[i];
        if (!vueApi.isAlive(racine, nullptr)) continue;
        void* liste = apiMonde.objetsRendus(racine, apiCarte.typeAnimator2D, true, nullptr);
        if (!liste) continue;
        const auto nbAnims = apiMonde.tailleTableau(liste);
        auto* anims = reinterpret_cast<void**>(static_cast<char*>(liste) + apiMonde.enteteTableau());
        for (std::uint32_t j = 0; j < nbAnims; ++j) {
            void* anim = anims[j];
            if (!vueApi.isAlive(anim, nullptr)) continue;
            void* def = nullptr;
            void* skin = nullptr;
            void* listeSkins = nullptr;
            api.fieldGetValue(anim, apiCarte.champAnimDefinition, &def);
            api.fieldGetValue(anim, apiCarte.champAnimSkin, &skin);
            api.fieldGetValue(anim, apiCarte.champAnimSkinsListe, &listeSkins);
            if (def) assetsAnimesVivants.push_back(def);
            if (skin) assetsAnimesVivants.push_back(skin);
            if (listeSkins) {
                int taille = 0;
                void* items = nullptr;
                api.fieldGetValue(listeSkins, apiCarte.champListeSkinsTaille, &taille);
                api.fieldGetValue(listeSkins, apiCarte.champListeSkinsItems, &items);
                if (taille > 0 && items) {
                    const auto cap = apiMonde.tailleTableau(items);
                    const auto n = static_cast<std::uint32_t>(taille) <= cap ? static_cast<std::uint32_t>(taille) : cap;
                    auto* elems = reinterpret_cast<void**>(static_cast<char*>(items) + apiMonde.enteteTableau());
                    for (std::uint32_t k = 0; k < n; ++k) {
                        if (elems[k]) assetsAnimesVivants.push_back(elems[k]);
                    }
                }
            }
        }
    }
}

void PrepareAssetsAnimesVivants() {
    if (!MondeSecondaireActif() || !apiCartePrete || !apiMondePrete || !apiCarte.typeAnimator2D) {
        assetsAnimesVivants.clear();
        trameCacheAssetsAnimes = -1;
        return;
    }
    // Definitions and skins share the same live Animator2D inventory for this frame.
    const int trame = apiMonde.trame ? apiMonde.trame() : -1;
    if (trame >= 0 && trame == trameCacheAssetsAnimes) return;
    assetsAnimesVivants.clear();
    for (int s = 0; s < MAX_SESSIONS; ++s) {
        if (s == 0 || mondes[s].cree) {
            CollecteAssetsAnimesScene(rendusSessions[s].scene);
        }
    }
    std::sort(assetsAnimesVivants.begin(), assetsAnimesVivants.end());
    assetsAnimesVivants.erase(std::unique(assetsAnimesVivants.begin(), assetsAnimesVivants.end()),
                              assetsAnimesVivants.end());
    trameCacheAssetsAnimes = trame;
}

bool TextureUtiliseeParUe(void* ue, void* texture) {
    if (!ue || !texture || !apiCartePrete) return false;
    void* tt = nullptr;
    api.fieldGetValue(ue, apiCarte.champTtRenduUe, &tt);
    if (tt) {
        void* listeTex = nullptr;
        api.fieldGetValue(tt, apiCarte.champTexturesTt, &listeTex);
        if (listeTex) {
            int taille = 0;
            void* items = nullptr;
            api.fieldGetValue(listeTex, apiCarte.champListeTexTaille, &taille);
            api.fieldGetValue(listeTex, apiCarte.champListeTexItems, &items);
            if (taille > 0 && items) {
                const auto cap = apiMonde.tailleTableau(items);
                const auto n = static_cast<std::uint32_t>(taille) <= cap ? static_cast<std::uint32_t>(taille) : cap;
                auto* elems = reinterpret_cast<void**>(static_cast<char*>(items) + apiMonde.enteteTableau());
                for (std::uint32_t i = 0; i < n; ++i) {
                    if (elems[i] == texture) return true;
                }
            }
        }
    }
    void* tu = nullptr;
    api.fieldGetValue(ue, apiCarte.champTuRenduUe, &tu);
    if (tu) {
        for (void* champ : apiCarte.champsTexturesTu) {
            void* tex = nullptr;
            api.fieldGetValue(tu, champ, &tex);
            if (tex == texture) return true;
        }
    }
    return false;
}

thread_local int profondeurAssetClean = 0;
thread_local bool bypassProtectionUuCarte = false;

void CollecteCartesProtegees(std::vector<std::int64_t>& out) {
    out.clear();
    out.reserve(MAX_SESSIONS * 2);
    for (int idx = 0; idx < MAX_SESSIONS; ++idx) {
        void* ue = rendusSessions[idx].proprietaireCarte
            ? vueApi.target(rendusSessions[idx].proprietaireCarte) : nullptr;
        std::int64_t cur = 0, prev = 0;
        if (!LitMapIdDepuisUe(ue, cur, prev)) continue;
        if (cur != 0) out.push_back(cur);
        if (prev != 0) out.push_back(prev);
    }
}

// A nonzero staging mapId marks an unfinished load. Once ElementAtlas textures
// are built, the map no longer needs its raw d0 sprites.
void CollecteCartesPreloadProtegees(std::vector<std::int64_t>& out, int sessionExclue) {
    out.clear();
    if (!apiCartePrete || !apiCarte.champStagingTtTu) {
        CollecteCartesProtegees(out);
        return;
    }
    out.reserve(MAX_SESSIONS);
    for (int idx = 0; idx < MAX_SESSIONS; ++idx) {
        if (idx == sessionExclue) continue;
        void* ue = rendusSessions[idx].proprietaireCarte
            ? vueApi.target(rendusSessions[idx].proprietaireCarte) : nullptr;
        std::int64_t stagingMapId = 0;
        if (!LitMapIdPreloadDepuisUe(ue, stagingMapId)) continue;
        if (stagingMapId != 0) out.push_back(stagingMapId);
    }
}

void DiffereCarteUu(int ensemble, std::int64_t mapId, void* cleChaine) {
    const ULONGLONG maintenant = GetTickCount64();
    for (auto& e : cartesUuDifferees) {
        if (e.ensemble == ensemble && e.mapId == mapId) {
            e.differeeDepuisMs = maintenant;
            return;
        }
    }
    if (cleChaine) {
        if (void* h = vueApi.keep(cleChaine, false)) {
            cartesUuDifferees.push_back({ensemble, mapId, h, maintenant});
        }
    }
}

void PurgeCartesUuDifferees(const std::vector<std::int64_t>& cartesProtegees,
                            const std::vector<std::int64_t>* cartesPreloadProtegees = nullptr,
                            bool ignorerDelai = false) {
    static bool enCours = false;
    if (enCours || cartesUuDifferees.empty() || !apiCartePrete || !apiCarte.releaseCarteUu) return;
    ScopedBoolFlag gardeEnCours(enCours);
    std::vector<std::int64_t> preloadLocal;
    const auto* preloadFiltre = cartesPreloadProtegees;
    const bool filtrePreloadActif = apiCarte.champStagingTtTu != nullptr;
    if (filtrePreloadActif && !preloadFiltre) {
        for (const auto& item : cartesUuDifferees) {
            if (item.ensemble == 0) {
                CollecteCartesPreloadProtegees(preloadLocal, SESSION_INDETERMINEE);
                preloadFiltre = &preloadLocal;
                break;
            }
        }
    }
    const ULONGLONG maintenant = GetTickCount64();
    std::vector<CarteUuDifferee> aLiberer;
    CompactDeferred(cartesUuDifferees, [&](const CarteUuDifferee& item) {
        void* cle = item.cleHandle ? vueApi.target(item.cleHandle) : nullptr;
        if (!cle) {
            if (item.cleHandle) vueApi.release(item.cleHandle);
            return true;
        }
        const bool estPreloadD0 = (item.ensemble == 0 && filtrePreloadActif && preloadFiltre != nullptr);
        const auto& liste = estPreloadD0 ? *preloadFiltre : cartesProtegees;
        const bool protegee = std::find(liste.begin(), liste.end(), item.mapId) != liste.end();
        if (protegee || (!estPreloadD0 && !ignorerDelai && maintenant - item.differeeDepuisMs < 2000ULL)) return false;
        aLiberer.push_back(item);
        return true;
    });
    TrimIdleQueue(cartesUuDifferees);
    {
        ScopedBoolFlag gardeBypass(bypassProtectionUuCarte);
        for (const auto& e : aLiberer) {
            if (void* cle = e.cleHandle ? vueApi.target(e.cleHandle) : nullptr) {
                apiCarte.releaseCarteUu(e.ensemble, cle, nullptr);
                ++totalUuDifferesLiberes;
                if (e.ensemble == 0) ++totalUuPreloadD0Liberes;
            }
            if (e.cleHandle) vueApi.release(e.cleHandle);
        }
    }
    if (!aLiberer.empty() && !purgeUuDiffereeObservee) {
        purgeUuDiffereeObservee = true;
        LogVerbose("world=deferred_map_purge_active");
    }
}

void PurgeTexturesCarteDifferees(const std::vector<std::int64_t>& cartesProtegees) {
    static bool enCours = false;
    if (enCours || texturesCarteDifferees.empty() || !apiCartePrete || !apiMondePrete) return;
    ScopedBoolFlag gardeEnCours(enCours);
    std::vector<TextureCarteDifferee> aDetruire;
    CompactDeferred(texturesCarteDifferees, [&](const TextureCarteDifferee& item) {
        void* tex = item.handle ? vueApi.target(item.handle) : nullptr;
        if (!tex || !vueApi.isAlive(tex, nullptr)) {
            if (item.handle) vueApi.release(item.handle);
            return true;
        }
        bool utilisee = (item.mapId != 0
            && std::find(cartesProtegees.begin(), cartesProtegees.end(), item.mapId) != cartesProtegees.end());
        if (!utilisee) {
            for (int i = 0; i < MAX_SESSIONS; ++i) {
                void* ue = rendusSessions[i].proprietaireCarte
                    ? vueApi.target(rendusSessions[i].proprietaireCarte) : nullptr;
                if (TextureUtiliseeParUe(ue, tex)) {
                    utilisee = true;
                    break;
                }
            }
        }
        if (!utilisee) aDetruire.push_back(item);
        return !utilisee;
    });
    TrimIdleQueue(texturesCarteDifferees);
    for (const auto& e : aDetruire) {
        void* tex = e.handle ? vueApi.target(e.handle) : nullptr;
        if (tex && vueApi.isAlive(tex, nullptr)) {
            reinterpret_cast<void (*)(void*, bool, const void*)>(e.original)(tex, e.autoriseAssets, e.methode);
            ++totalTexDiffereesLiberees;
        }
        if (e.handle) vueApi.release(e.handle);
    }
    if (!aDetruire.empty() && !purgeTexDiffereeObservee) {
        purgeTexDiffereeObservee = true;
        LogVerbose("world=deferred_map_texture_purge_active");
    }
}

void PurgeAssetsAnimesDifferes(bool sansBudget = false) {
    static bool enCours = false;
    if (enCours || assetsAnimesDifferees.empty()) return;
    ScopedBoolFlag gardeEnCours(enCours);
    const auto debut = PerfHorloge();
    CompactDeferred(assetsAnimesDifferees, [](const AssetAnimeDiffere& item) {
        void* ptr = item.handle ? vueApi.target(item.handle) : nullptr;
        if (!ptr || !vueApi.isAlive(ptr, nullptr)) {
            if (item.handle) vueApi.release(item.handle);
            return true;
        }
        if (std::binary_search(assetsAnimesVivants.begin(), assetsAnimesVivants.end(), ptr)) return false;
        animationBatch.push_back(item);
        return true;
    });
    if (animationBatch.empty()) {
        TrimIdleQueue(assetsAnimesDifferees);
    } else {
        static const std::uint64_t budgetTicks = []() -> std::uint64_t {
            LARGE_INTEGER freq{};
            if (!QueryPerformanceFrequency(&freq) || freq.QuadPart <= 0) return 0;
            return static_cast<std::uint64_t>(freq.QuadPart) * 3ULL / 1000ULL;
        }();
        void* ptr = nullptr;
        const auto liberesCeTour = DrainDeferred(animationBatch, assetsAnimesDifferees,
            [&ptr](const AssetAnimeDiffere& e) {
                if (!ptr) ptr = vueApi.target(e.handle);
                if (!ptr || !vueApi.isAlive(ptr, nullptr)) return false;
                reinterpret_cast<void (*)(void*, const void*)>(e.original)(ptr, e.methode);
                ++totalMhyDifferesLiberes;
                return true;
            },
            [&ptr](const AssetAnimeDiffere& e) {
                ptr = nullptr;
                vueApi.release(e.handle);
            },
            [=] { return !sansBudget && budgetTicks && PerfHorloge() - debut >= budgetTicks; });
        if (liberesCeTour > 0 && !purgeMhyDiffereeObservee) {
            purgeMhyDiffereeObservee = true;
            LogVerbose("world=deferred_anim_purge_active");
        }
    }
}

} // namespace


bool ParseMapIdIl2Cpp(void* chaine, std::int64_t& outMapId) {
    if (!chaine || !apiMondePrete || !il2cppStringChars) return false;
    const int len = apiMonde.longueurChaine(chaine);
    if (len <= 0 || len > 31) return false;
    const wchar_t* chars = il2cppStringChars(chaine);
    if (!chars) return false;
    wchar_t tampon[32]{};
    std::wmemcpy(tampon, chars, static_cast<size_t>(len));
    tampon[len] = L'\0';
    wchar_t* fin = nullptr;
    const long long valeur = std::wcstoll(tampon, &fin, 10);
    if (!fin || fin == tampon || *fin != L'\0') return false;
    outMapId = static_cast<std::int64_t>(valeur);
    return outMapId != 0;
}


void LibereCachesAssetsDifferes(bool fermetureTotale) {
    if (GetCurrentThreadId() != mainThread) return;
    if (fermetureTotale) {
        if (apiCartePrete && apiMondePrete) {
            PrepareAssetsAnimesVivants();
            PurgeAssetsAnimesDifferes(true);
            std::vector<std::int64_t> cartesProtegees;
            CollecteCartesProtegees(cartesProtegees);
            PurgeCartesUuDifferees(cartesProtegees, nullptr, true);
            PurgeTexturesCarteDifferees(cartesProtegees);
        }
        for (const auto& e : assetsAnimesDifferees) {
            if (e.handle) vueApi.release(e.handle);
        }
        // A closed engine may stay loaded. Return peak storage to the allocator.
        std::vector<AssetAnimeDiffere>().swap(assetsAnimesDifferees);
        std::vector<AssetAnimeDiffere>().swap(animationBatch);
        for (const auto& e : cartesUuDifferees) {
            if (e.cleHandle) vueApi.release(e.cleHandle);
        }
        std::vector<CarteUuDifferee>().swap(cartesUuDifferees);
        for (const auto& e : texturesCarteDifferees) {
            if (e.handle) vueApi.release(e.handle);
        }
        std::vector<TextureCarteDifferee>().swap(texturesCarteDifferees);
        std::vector<void*>().swap(assetsAnimesVivants);
        trameCacheAssetsAnimes = -1;
        tramePurgeAssetsAnimes = -1;
        prochainNettoyageAssetsFermetureMs = 0;
        prochainNettoyageAssetsPeriodiqueMs = 0;
        prochainTrimMemoireFermetureMs = 0;
    }
}

void PlanifieNettoyageAssetsFermeture(ULONGLONG delaiMs) {
    if (GetCurrentThreadId() != mainThread) return;
    prochainNettoyageAssetsFermetureMs = GetTickCount64() + delaiMs;
}

namespace {

constexpr ULONGLONG INTERVALLE_UNLOAD_PERIODIQUE_MS = 600'000ULL;
constexpr ULONGLONG REPORT_UNLOAD_PERIODIQUE_MS = 15'000ULL;

bool SessionEnAmorcageOuPreload() {
    for (int s = 1; s < MAX_SESSIONS; ++s) {
        const auto etat = amorcages[s].etat.load(std::memory_order_acquire);
        if (etat == EtatAmorcage::Liaison || etat == EtatAmorcage::AttenteInterface
            || etat == EtatAmorcage::Composition) {
            return true;
        }
    }
    if (apiCartePrete && apiCarte.champStagingTtTu) {
        std::vector<std::int64_t> preloadActifs;
        CollecteCartesPreloadProtegees(preloadActifs, SESSION_INDETERMINEE);
        if (!preloadActifs.empty()) return true;
    }
    return false;
}

} // namespace

bool PurgeAssetsInutilisesSiPlanifie(ULONGLONG maintenantMs) {
    if (prochainNettoyageAssetsFermetureMs == 0 || GetCurrentThreadId() != mainThread) return false;
    const ULONGLONG maintenant = maintenantMs ? maintenantMs : GetTickCount64();
    if (maintenant < prochainNettoyageAssetsFermetureMs) return false;
    prochainNettoyageAssetsFermetureMs = 0;
    if (apiCartePrete && apiMondePrete && MondeSecondaireActif()) {
        trameCacheAssetsAnimes = -1;
        PrepareAssetsAnimesVivants();
        PurgeAssetsAnimesDifferes(true);
        std::vector<std::int64_t> cartesProtegees;
        CollecteCartesProtegees(cartesProtegees);
        PurgeCartesUuDifferees(cartesProtegees, nullptr, true);
        PurgeTexturesCarteDifferees(cartesProtegees);
    }
    if (apiMondePrete && apiMonde.dechargeAssetsInutilises) {
        // Collect managed wrappers before Unity checks whether native textures and meshes are still in use.
        if (apiMonde.collecteGc) {
            apiMonde.collecteGc(0);
        }
        apiMonde.dechargeAssetsInutilises(nullptr);
        prochainNettoyageAssetsPeriodiqueMs = maintenant + INTERVALLE_UNLOAD_PERIODIQUE_MS;
        prochainTrimMemoireFermetureMs = maintenant + 2500ULL;
        LogVerbose("session=unload_unused_assets");
        return true;
    }
    return false;
}

bool TrimMemoireApresFermetureSiPlanifie(ULONGLONG maintenantMs) {
    if (prochainTrimMemoireFermetureMs == 0 || GetCurrentThreadId() != mainThread) return false;
    const ULONGLONG maintenant = maintenantMs ? maintenantMs : GetTickCount64();
    if (maintenant < prochainTrimMemoireFermetureMs) return false;
    prochainTrimMemoireFermetureMs = 0;
    if (apiMondePrete && apiMonde.collecteGc) {
        apiMonde.collecteGc(0);
    }
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    LogVerbose("session=memory_trimmed");
    return true;
}

bool PurgeAssetsInutilisesPeriodiqueSiPlanifie(ULONGLONG maintenantMs) {
    if (GetCurrentThreadId() != mainThread || !apiMondePrete || !apiMonde.dechargeAssetsInutilises) {
        return false;
    }
    const ULONGLONG maintenant = maintenantMs ? maintenantMs : GetTickCount64();
    if (prochainNettoyageAssetsPeriodiqueMs == 0) {
        prochainNettoyageAssetsPeriodiqueMs = maintenant + INTERVALLE_UNLOAD_PERIODIQUE_MS;
        return false;
    }
    if (maintenant < prochainNettoyageAssetsPeriodiqueMs) return false;
    if (prochainNettoyageAssetsFermetureMs != 0) return false;
    if (SessionEnAmorcageOuPreload()) {
        prochainNettoyageAssetsPeriodiqueMs = maintenant + REPORT_UNLOAD_PERIODIQUE_MS;
        return false;
    }
    prochainNettoyageAssetsPeriodiqueMs = maintenant + INTERVALLE_UNLOAD_PERIODIQUE_MS;
    if (apiCartePrete && MondeSecondaireActif()) {
        trameCacheAssetsAnimes = -1;
        PrepareAssetsAnimesVivants();
        PurgeAssetsAnimesDifferes(true);
        std::vector<std::int64_t> cartesProtegees;
        CollecteCartesProtegees(cartesProtegees);
        PurgeCartesUuDifferees(cartesProtegees, nullptr, true);
        PurgeTexturesCarteDifferees(cartesProtegees);
    }
    apiMonde.dechargeAssetsInutilises(nullptr);
    LogVerbose("world=periodic_unload_unused_assets");
    return true;
}

void PurgeAssetsApresFermetureSession() {
    if (GetCurrentThreadId() != mainThread || !MondeSecondaireActif()
        || !apiCartePrete || !apiMondePrete) {
        return;
    }
    // Release orphaned map entries now. Batch native asset cleanup until scene unloading completes.
    AppelUuReleaseEnsemble(1, nullptr, nullptr);
    AppelUuReleaseEnsemble(0, nullptr, nullptr);
    trameCacheAssetsAnimes = -1;
    PrepareAssetsAnimesVivants();
    PurgeAssetsAnimesDifferes(true);
    std::vector<std::int64_t> cartesProtegees;
    CollecteCartesProtegees(cartesProtegees);
    PurgeCartesUuDifferees(cartesProtegees, nullptr, true);
    PurgeTexturesCarteDifferees(cartesProtegees);
    PlanifieNettoyageAssetsFermeture();
}


void PurgeCartesUuDiffereesEnAttente() {
    if (GetCurrentThreadId() != mainThread || !MondeSecondaireActif()
        || !apiCartePrete || !apiMondePrete || cartesUuDifferees.empty()) {
        return;
    }
    const bool compteClean = profondeurAssetClean == 0;
    const std::uint64_t tClean = compteClean ? PerfHorloge() : 0;
    {
        ScopedCounter gardeClean(profondeurAssetClean);
        std::vector<std::int64_t> cartesProtegees;
        CollecteCartesProtegees(cartesProtegees);
        PurgeCartesUuDifferees(cartesProtegees);
    }
    if (tClean) PerfAjouteSection(SectionPerf::AssetCleanup, tClean);
}


void AppelUuReleaseEnsemble(int ensemble, const void* original, const void* methode) {
    // Protect d0 during preload, d1 while a map is displayed and d2 across all sessions.
    // An active map can release d0 once its atlas is complete.
    if (MondeSecondaireActif() && GetCurrentThreadId() == mainThread) {
        if (apiCartePrete && apiMondePrete && apiCarte.champDglbUu && apiCarte.releaseCarteUu
            && apiCarte.champEntriesDglb && apiCarte.champCountDglb
            && apiCarte.champEntriesMapUu && apiCarte.champCountMapUu
            && apiCarte.tailleEntreeDglb > 0 && apiCarte.tailleEntreeMapUu > 0) {
            void* dglb = nullptr;
            pointeurApi.litStatique(apiCarte.champDglbUu, &dglb);
            void* dictEnsemble = nullptr;
            if (dglb) {
                void* entries = nullptr;
                int count = 0;
                api.fieldGetValue(dglb, apiCarte.champEntriesDglb, &entries);
                api.fieldGetValue(dglb, apiCarte.champCountDglb, &count);
                if (entries && count > 0) {
                    const auto cap = apiMonde.tailleTableau(entries);
                    const auto n = static_cast<std::uint32_t>(count) <= cap ? static_cast<std::uint32_t>(count) : cap;
                    const char* base = static_cast<const char*>(entries) + apiMonde.enteteTableau();
                    const auto stride = static_cast<std::size_t>(apiCarte.tailleEntreeDglb);
                    for (std::uint32_t i = 0; i < n; ++i) {
                        const char* elem = base + i * stride;
                        std::int32_t hashCode = -1;
                        std::int32_t key = -1;
                        std::memcpy(&hashCode, elem + apiCarte.offsetHashDglb, sizeof(hashCode));
                        if (hashCode < 0) continue;
                        std::memcpy(&key, elem + apiCarte.offsetKeyDglb, sizeof(key));
                        if (key == ensemble) {
                            std::memcpy(&dictEnsemble, elem + apiCarte.offsetValueDglb, sizeof(dictEnsemble));
                            break;
                        }
                    }
                }
            }
            if (dictEnsemble) {
                const bool estEnsemblePreload = (ensemble == 0 && apiCarte.champStagingTtTu != nullptr);
                std::vector<std::int64_t> cartesProtegees;
                CollecteCartesProtegees(cartesProtegees);
                std::vector<std::int64_t> cartesPreloadProtegees;
                if (estEnsemblePreload) {
                    CollecteCartesPreloadProtegees(cartesPreloadProtegees, sessionEnPreloadUe);
                }
                const auto& filtreProtection = estEnsemblePreload ? cartesPreloadProtegees : cartesProtegees;
                void* mapEntries = nullptr;
                int mapCount = 0;
                api.fieldGetValue(dictEnsemble, apiCarte.champEntriesMapUu, &mapEntries);
                api.fieldGetValue(dictEnsemble, apiCarte.champCountMapUu, &mapCount);
                std::vector<std::pair<std::int64_t, void*>> clesALiberer;
                if (mapEntries && mapCount > 0) {
                    const auto cap = apiMonde.tailleTableau(mapEntries);
                    const auto n = static_cast<std::uint32_t>(mapCount) <= cap ? static_cast<std::uint32_t>(mapCount) : cap;
                    const char* base = static_cast<const char*>(mapEntries) + apiMonde.enteteTableau();
                    const auto stride = static_cast<std::size_t>(apiCarte.tailleEntreeMapUu);
                    for (std::uint32_t i = 0; i < n; ++i) {
                        const char* elem = base + i * stride;
                        std::int32_t hashCode = -1;
                        std::memcpy(&hashCode, elem + apiCarte.offsetHashMapUu, sizeof(hashCode));
                        if (hashCode < 0) continue;
                        void* cleChaine = nullptr;
                        std::memcpy(&cleChaine, elem + apiCarte.offsetKeyMapUu, sizeof(cleChaine));
                        std::int64_t mapId = 0;
                        if (!ParseMapIdIl2Cpp(cleChaine, mapId)) continue;
                        if (std::find(filtreProtection.begin(), filtreProtection.end(), mapId) != filtreProtection.end()) {
                            if (estEnsemblePreload) {
                                DiffereCarteUu(ensemble, mapId, cleChaine);
                            }
                            continue;
                        }
                        clesALiberer.emplace_back(mapId, cleChaine);
                    }
                }
                if (!clesALiberer.empty() && !cartesUuDifferees.empty()) {
                    CompactDeferred(cartesUuDifferees, [&](const CarteUuDifferee& item) {
                        if (item.ensemble != ensemble) return false;
                        const bool libereeMaintenant = std::any_of(clesALiberer.begin(), clesALiberer.end(),
                            [&](const auto& pair) { return pair.first == item.mapId; });
                        if (libereeMaintenant && item.cleHandle) vueApi.release(item.cleHandle);
                        return libereeMaintenant;
                    });
                    TrimIdleQueue(cartesUuDifferees);
                }
                const bool compteClean = profondeurAssetClean == 0;
                const std::uint64_t tClean = compteClean ? PerfHorloge() : 0;
                {
                    ScopedCounter gardeClean(profondeurAssetClean);
                    {
                        ScopedBoolFlag gardeBypass(bypassProtectionUuCarte);
                        for (const auto& [mapId, cle] : clesALiberer) {
                            (void)mapId;
                            apiCarte.releaseCarteUu(ensemble, cle, nullptr);
                            if (estEnsemblePreload) ++totalUuPreloadD0Liberes;
                        }
                    }
                    PurgeCartesUuDifferees(cartesProtegees, estEnsemblePreload ? &cartesPreloadProtegees : nullptr);
                    PurgeTexturesCarteDifferees(cartesProtegees);
                }
                if (tClean) PerfAjouteSection(SectionPerf::AssetCleanup, tClean);
                if (!clesALiberer.empty()) {
                    if (estEnsemblePreload && !purgeUuPreloadObservee) {
                        purgeUuPreloadObservee = true;
                        LogVerbose("world=preload_map_purge_active");
                    } else if (!estEnsemblePreload && !purgeUuSelectiveObservee) {
                        purgeUuSelectiveObservee = true;
                        LogVerbose("world=selective_map_purge_active");
                    }
                }
            }
            return;
        }
        if (!purgeUuEnsembleDiffereeObservee) {
            purgeUuEnsembleDiffereeObservee = true;
            LogVerbose("world=map_set_purge_deferred");
        }
        return;
    }
    reinterpret_cast<void (*)(int, const void*)>(original)(ensemble, methode);
}


void AppelUuReleaseCarte(int ensemble, void* mapIdChaine, const void* original, const void* methode) {
    // Releasing a shared map destroys textures still visible in other windows.
    // Internal cleanup re-enters this callback after checking ownership, so it must
    // reach the original release without deferring the same map again.
    if (bypassProtectionUuCarte) {
        reinterpret_cast<void (*)(int, void*, const void*)>(original)(ensemble, mapIdChaine, methode);
        return;
    }
    if (MondeSecondaireActif() && GetCurrentThreadId() == mainThread && apiCartePrete) {
        std::int64_t mapCible = 0;
        if (ParseMapIdIl2Cpp(mapIdChaine, mapCible)) {
            bool protegee = false;
            if (ensemble == 0 && apiCarte.champStagingTtTu != nullptr) {
                std::vector<std::int64_t> preloadProtegees;
                CollecteCartesPreloadProtegees(preloadProtegees, sessionEnPreloadUe);
                protegee = std::find(preloadProtegees.begin(), preloadProtegees.end(), mapCible) != preloadProtegees.end();
            } else {
                for (int idx = 0; idx < MAX_SESSIONS; ++idx) {
                    void* ue = rendusSessions[idx].proprietaireCarte
                        ? vueApi.target(rendusSessions[idx].proprietaireCarte) : nullptr;
                    std::int64_t cur = 0, prev = 0;
                    if (!LitMapIdDepuisUe(ue, cur, prev)) continue;
                    const bool estSessionCourante = idx == sessionVisuelle;
                    if (mapCible == cur || (!estSessionCourante && mapCible == prev)) {
                        protegee = true;
                        break;
                    }
                }
            }
            if (protegee) {
                // The loader will not retry when the last window leaves this map.
                DiffereCarteUu(ensemble, mapCible, mapIdChaine);
                if (!purgeUuCarteProtegeeObservee) {
                    purgeUuCarteProtegeeObservee = true;
                    LogVerbose("world=shared_map_protected");
                }
                return;
            }
        }
    }
    const bool surMain = GetCurrentThreadId() == mainThread;
    const bool compteClean = surMain && (profondeurAssetClean == 0);
    const std::uint64_t tClean = compteClean ? PerfHorloge() : 0;
    if (surMain) {
        ScopedCounter gardeClean(profondeurAssetClean);
        reinterpret_cast<void (*)(int, void*, const void*)>(original)(ensemble, mapIdChaine, methode);
        if (MondeSecondaireActif() && (!cartesUuDifferees.empty() || !texturesCarteDifferees.empty())) {
            std::vector<std::int64_t> cartesProtegees;
            CollecteCartesProtegees(cartesProtegees);
            PurgeCartesUuDifferees(cartesProtegees);
            PurgeTexturesCarteDifferees(cartesProtegees);
        }
    } else {
        reinterpret_cast<void (*)(int, void*, const void*)>(original)(ensemble, mapIdChaine, methode);
    }
    if (tClean) PerfAjouteSection(SectionPerf::AssetCleanup, tClean);
}


std::uintptr_t AppelMhyNettoyage(bool definitions, const void* original, const void* methode) {
    // The animation cache ages globally on each map change. One window can expire
    // an animation still displayed in another.
    const bool surThreadUnity = MondeSecondaireActif() && GetCurrentThreadId() == mainThread && apiCartePrete && apiMondePrete;
    const bool avantProtection = protectionLiberationMhyActive;
    const bool compteClean = surThreadUnity && !avantProtection && profondeurAssetClean == 0;
    const std::uint64_t tClean = compteClean ? PerfHorloge() : 0;
    if (surThreadUnity && !avantProtection) {
        ++profondeurAssetClean;
        PrepareAssetsAnimesVivants();
        protectionLiberationMhyActive = true;
    }
    std::uintptr_t resultat = 0;
    __try {
        if (definitions) {
            resultat = reinterpret_cast<std::uintptr_t (*)(const void*)>(original)(methode);
        } else {
            reinterpret_cast<void (*)(const void*)>(original)(methode);
        }
    } __finally {
        protectionLiberationMhyActive = avantProtection;
    }
    if (surThreadUnity && !avantProtection) {
        // Eviction removes the key even when release is deferred. Retry once no Animator2D uses the asset.
        const int trame = apiMonde.trame ? apiMonde.trame() : -1;
        if (!assetsAnimesDifferees.empty() && (trame < 0 || trame != tramePurgeAssetsAnimes)) {
            tramePurgeAssetsAnimes = trame;
            PurgeAssetsAnimesDifferes();
        }
        if (profondeurAssetClean > 0) --profondeurAssetClean;
        if (tClean) PerfAjouteSection(SectionPerf::AssetCleanup, tClean);
    }
    return resultat;
}


void AppelMhyLibereAssetVivant(void* asset, const void* original, const void* methode) {
    if (protectionLiberationMhyActive && asset && !assetsAnimesVivants.empty()
        && std::binary_search(assetsAnimesVivants.begin(), assetsAnimesVivants.end(), asset)) {
        // Each cache insertion acquires one Addressables reference. Defer one release
        // per live asset and release subsequent references immediately to keep repeated
        // evictions from accumulating ownership.
        const bool dejaProtege = HasDeferredGuard(assetsAnimesDifferees, [&](const AssetAnimeDiffere& e) {
            return e.methode == methode && e.handle && vueApi.target(e.handle) == asset;
        });
        if (dejaProtege) {
            reinterpret_cast<void (*)(void*, const void*)>(original)(asset, methode);
            ++totalMhyExcedentairesLiberes;
            return;
        }
        if (void* h = vueApi.keepWeak(asset, false)) {
            assetsAnimesDifferees.push_back({h, original, methode, 1});
        }
        if (!assetAnimeProtegeObserve) {
            assetAnimeProtegeObserve = true;
            LogVerbose("world=live_anim_asset_protected");
        }
        return;
    }
    reinterpret_cast<void (*)(void*, const void*)>(original)(asset, methode);
}


void AppelRafraichitSlotUi(void* slot, const void* original, const void* methode) {
    // ApplyRefresh resumes on the next frame outside the view context. Restore it
    // before checking spell availability against the session's casting service.
    if (GetCurrentThreadId() != mainThread || !MondeSecondaireActif() || !apiInterfacePrete || !slot) {
        reinterpret_cast<void (*)(void*, const void*)>(original)(slot, methode);
        return;
    }
    void* panneau = apiInterface.panneauVisuel ? apiInterface.panneauVisuel(slot, nullptr) : nullptr;
    const int session = panneau ? SessionDuPanneau(panneau) : SESSION_INDETERMINEE;
    const auto avant = EntreContexteVisuel(session, OrigineBascule::Autres);
    __try {
        if (EstSessionSecondaire(session) && !rafraichissementSlotBObserve) {
            rafraichissementSlotBObserve = true;
            LogVerbose("ui=slot_refresh_isolated");
        }
        reinterpret_cast<void (*)(void*, const void*)>(original)(slot, methode);
    } __finally {
        QuitteContexteVisuel(avant);
    }
}


void AppelDemarreIconesEntites(void* service, const void* original, const void* methode) {
    // The icon root and initial pool start in the host scene. The secondary camera
    // can see them only after the scene and layer match its session.
    reinterpret_cast<void (*)(void*, const void*)>(original)(service, methode);
    if (GetCurrentThreadId() != mainThread || !MondeSecondaireActif() || !apiCartePrete || !apiMondePrete || !service
        || api.objectGetClass(service) != apiCarte.classeIconesEntitesEwm) {
        return;
    }
    void* bus = nullptr;
    api.fieldGetValue(service, apiCarte.champBusIconesEwm, &bus);
    const int s = SessionDuBusVisuel(bus);
    if (!EstSessionSecondaire(s)) return;

    void* racine = nullptr;
    api.fieldGetValue(service, apiCarte.champObjetIconesEwm, &racine);
    if (vueApi.isAlive(racine, nullptr)) {
        RattacheRacineCarte(s, racine);
    }
    void* pool = nullptr;
    api.fieldGetValue(service, apiCarte.champPoolIconesEwm, &pool);
    if (pool) {
        void* objPool = nullptr;
        api.fieldGetValue(pool, apiCarte.champObjetPoolEwk, &objPool);
        if (vueApi.isAlive(objPool, nullptr)) {
            RattacheRacineCarte(s, objPool);
        }
    }
    if (!iconesEntitesBObservees) {
        iconesEntitesBObservees = true;
        LogVerbose("world=entity_icons_isolated");
    }
}


std::uintptr_t AppelCreeIconeEntite(void* parent, void* fsm, void* fnx,
                                    const void* original, const void* methode) {
    // Icons created after pool exhaustion also need their parent's session layer.
    void* icone = reinterpret_cast<void* (*)(void*, void*, void*, const void*)>(original)(parent, fsm, fnx, methode);
    if (icone && parent && GetCurrentThreadId() == mainThread && MondeSecondaireActif() && apiMondePrete) {
        void* objParent = apiMonde.objetComposant(parent, nullptr);
        if (vueApi.isAlive(objParent, nullptr)) {
            const int s = SessionDeScene(apiMonde.sceneObjet(objParent, nullptr));
            if (EstSessionSecondaire(s)) {
                void* objIcone = apiMonde.objetComposant(icone, nullptr);
                if (vueApi.isAlive(objIcone, nullptr)) {
                    AppliqueCoucheArbre(objIcone, CoucheSession(s));
                }
            }
        }
    }
    return reinterpret_cast<std::uintptr_t>(icone);
}


void AppelDetruitTextureCarteUe(void* objet, bool autoriseAssets,
                                const void* original, const void* methode) {
    // Map unloading calls DestroyImmediate with allowDestroyingAssets enabled.
    // A shared texture must survive until the last view releases it.
    if (MondeSecondaireActif() && GetCurrentThreadId() == mainThread && objet && apiCartePrete && apiMondePrete) {
        const int idxCourant = EstSessionValide(sessionVisuelle) ? sessionVisuelle : -1;
        bool protegee = false;
        std::int64_t mapDifferee = 0;
        if (idxCourant >= 0) {
            void* ueCourant = rendusSessions[idxCourant].proprietaireCarte
                ? vueApi.target(rendusSessions[idxCourant].proprietaireCarte) : nullptr;
            std::int64_t curC = 0, prevC = 0;
            LitMapIdDepuisUe(ueCourant, curC, prevC);
            mapDifferee = prevC;
            for (int j = 0; j < MAX_SESSIONS; ++j) {
                if (j == idxCourant) continue;
                void* ueAutre = rendusSessions[j].proprietaireCarte
                    ? vueApi.target(rendusSessions[j].proprietaireCarte) : nullptr;
                if (!ueAutre) continue;
                std::int64_t curA = 0, prevA = 0;
                LitMapIdDepuisUe(ueAutre, curA, prevA);
                if ((prevC != 0 && (prevC == curA || prevC == prevA))
                    || TextureUtiliseeParUe(ueAutre, objet)) {
                    protegee = true;
                    break;
                }
            }
        } else {
            for (int i = 0; i < MAX_SESSIONS; ++i) {
                void* ue = rendusSessions[i].proprietaireCarte
                    ? vueApi.target(rendusSessions[i].proprietaireCarte) : nullptr;
                if (TextureUtiliseeParUe(ue, objet)) {
                    protegee = true;
                    break;
                }
            }
        }
        if (protegee) {
            bool dejaPresente = false;
            for (const auto& e : texturesCarteDifferees) {
                if (e.handle && vueApi.target(e.handle) == objet) {
                    dejaPresente = true;
                    break;
                }
            }
            if (!dejaPresente) {
                if (void* h = vueApi.keepWeak(objet, false)) {
                    texturesCarteDifferees.push_back({h, original, methode, autoriseAssets, mapDifferee});
                }
            }
            if (!textureCarteProtegeeObservee) {
                textureCarteProtegeeObservee = true;
                LogVerbose("world=shared_map_texture_protected");
            }
            return;
        }
    }
    reinterpret_cast<void (*)(void*, bool, const void*)>(original)(objet, autoriseAssets, methode);
    if (MondeSecondaireActif() && GetCurrentThreadId() == mainThread && !texturesCarteDifferees.empty()) {
        std::vector<std::int64_t> cartesProtegees;
        CollecteCartesProtegees(cartesProtegees);
        PurgeTexturesCarteDifferees(cartesProtegees);
    }
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
