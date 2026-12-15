#include "world_state.h"
#include "map_state.h"
#include "presentation/view_state.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include <algorithm>
#include <chrono>
#include <cstdio>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void RattacheRacinesEntitesSession(int s) {
    if (!EstSessionSecondaire(s) || !mondes[s].cree || !fabriquesEntites[s].references) return;
    void** racines = DonneesReferencesFabrique(vueApi.target(fabriquesEntites[s].references));
    void* objetPool = vueApi.isAlive(racines[6], nullptr) ? apiMonde.objetComposant(racines[6], nullptr) : nullptr;
    const auto scene = rendusSessions[s].scene;
    const int couche = CoucheSession(s);
    for (void* objet : {racines[3], racines[4], objetPool}) {
        if (!vueApi.isAlive(objet, nullptr)) continue;
        if (apiMonde.sceneObjet(objet, nullptr) != scene) {
            RattacheRacineCarte(s, objet);
        } else {
            AppliqueCoucheArbre(objet, couche);
        }
    }
}


void* ObjetDeLEntite(void* entite) {
    void* objet = nullptr;
    if (entite && apiFabriqueEntitesPrete) api.fieldGetValue(entite, apiFabriqueEntites.champObjetEntite, &objet);
    return objet;
}


void* GardeEntiteDeLaSession(void* entite, void* service) {
    if (!entite || !service || !MondeSecondaireActif() || GetCurrentThreadId() != mainThread) return entite;
    void* objet = ObjetDeLEntite(entite);
    if (!vueApi.isAlive(objet, nullptr)) return entite;
    const int sessionService = SessionProprietaireSecondaire(service, apiFabriqueEntites.champBusPopulation);
    const int sessionObjet = SessionDeScene(apiMonde.sceneObjet(objet, nullptr));
    if (sessionService == sessionObjet) return entite;
    if (!entiteEtrangereObservee) {
        entiteEtrangereObservee = true;
        LogVerbose("entities=cross_session_reuse_skipped");
    }
    return nullptr;
}


void RattacheEntiteSession(void* entite, void* service) {
    const int s = SessionProprietaireSecondaire(service, apiFabriqueEntites.champBusPopulation);
    if (!EstSessionSecondaire(s) || !mondes[s].cree || fabriqueEntitesActive != s) return;
    const auto scene = rendusSessions[s].scene;
    const int couche = CoucheSession(s);
    void* objet = ObjetDeLEntite(entite);
    if (!vueApi.isAlive(objet, nullptr)) return;
    // New entities start on layer 0 even in a secondary scene. Assign their layer
    // immediately to prevent a flash in the host camera before the next sweep.
    if (apiMonde.sceneObjet(objet, nullptr) == scene) {
        AppliqueCoucheArbre(objet, couche);
        PerfCompteSynchroCouches(OrigineSynchroCouches::EntiteB);
        mondes[s].prochainControle = 0;
        return;
    }
    void* racine = nullptr;
    pointeurApi.litStatique(apiFabriqueEntites.references[3], &racine);
    if (vueApi.isAlive(racine, nullptr)) {
        if (apiMonde.sceneObjet(racine, nullptr) != scene) RattacheRacineCarte(s, racine);
        if (apiMonde.sceneObjet(racine, nullptr) == scene) {
            void* parent = apiInstancesVues.transformObjet(racine, nullptr);
            void* transform = apiInstancesVues.transformObjet(objet, nullptr);
            if (parent && transform) apiCompositionVue.parent(transform, parent, true, nullptr);
        }
    }
    if (apiMonde.sceneObjet(objet, nullptr) == scene) {
        AppliqueCoucheArbre(objet, couche);
        PerfCompteSynchroCouches(OrigineSynchroCouches::EntiteB);
        mondes[s].prochainControle = 0;
        return;
    }
    RattacheRacineCarte(s, objet);
}


std::uintptr_t AppelAvecFabriqueEntite(void* entite, std::uintptr_t parametre, AppelSession appel,
                                       const void* original, const void* methode) {
    const int avant = fabriqueEntitesActive;
    const bool isole = GetCurrentThreadId() == mainThread && MondeSecondaireActif() && fabriquesEntites[0].references;
    void* objet = nullptr;
    int sObjet = 0;
    if (isole && entite) {
        objet = ObjetDeLEntite(entite);
        if (vueApi.isAlive(objet, nullptr)) {
            sObjet = SessionDeScene(apiMonde.sceneObjet(objet, nullptr));
            if (sObjet == 0 || (fabriqueInitialisee[sObjet] && fabriquesEntites[sObjet].references)) {
                ChangeFabriqueEntites(sObjet);
            }
        }
    }
    std::uintptr_t resultat = 0;
    __try {
        if (appel == AppelSession::VisibiliteEntite) {
            resultat = reinterpret_cast<bool (*)(void*, const void*)>(original)(entite, methode);
        } else {
            reinterpret_cast<void (*)(void*, int, const void*)>(original)(entite, static_cast<int>(parametre), methode);
        }
        if (isole && EstSessionSecondaire(sObjet) && vueApi.isAlive(objet, nullptr)) {
            AppliqueCoucheArbre(objet, CoucheSession(sObjet));
        }
    } __finally {
        if (isole) ChangeFabriqueEntites(avant);
    }
    return resultat;
}


void RecycleEntiteAvecFabrique(void* entite, const void* original, const void* methode) {
    const int avant = fabriqueEntitesActive;
    const bool isole = GetCurrentThreadId() == mainThread && MondeSecondaireActif() && fabriquesEntites[0].references;
    int cible = 0;
    if (isole) {
        void* objet = ObjetDeLEntite(entite);
        if (vueApi.isAlive(objet, nullptr)) {
            cible = SessionDeScene(apiMonde.sceneObjet(objet, nullptr));
            if (fabriquesEntites[cible].references) {
                ChangeFabriqueEntites(cible);
            }
        }
    }
    const bool recycleSec = isole && EstSessionSecondaire(fabriqueEntitesActive);
    const int sessionRecycle = fabriqueEntitesActive;
    __try {
        reinterpret_cast<void (*)(void*, const void*)>(original)(entite, methode);
    } __finally {
        if (isole) ChangeFabriqueEntites(avant);
    }
    if (recycleSec && avant == 0) RattacheRacinesEntitesSession(sessionRecycle);
}


bool InitialiseFabriqueDepuisPopulation(int s, void* service) {
    if (!EstSessionSecondaire(s)) return false;
    std::array<void*, 3> deps{};
    for (size_t i = 0; i < deps.size(); ++i) {
        api.fieldGetValue(service, apiFabriqueEntites.dependancesPopulation[i], &deps[i]);
        if (!deps[i]) return false;
    }
    apiFabriqueEntites.initialiseSolveurs(deps[0], deps[1], nullptr);
    apiFabriqueEntites.initialiseEntites(deps[0], deps[1], deps[2], nullptr);
    fabriqueInitialisee[s] = true;
    LogVerbose("entities=factory_bootstrapped_from_population");
    return true;
}


void* ApparenceJoueurCorrespondante(void* source, std::int64_t id) {
    auto& fabrique = apiFabriqueEntites;
    void* joueur = nullptr;
    api.fieldGetValue(source, fabrique.champJoueurApparences, &joueur);
    if (!joueur) return nullptr;
    const void* getterId = fabrique.methodeVirtuelle(joueur, fabrique.methodeIdJoueur);
    if (!getterId) return nullptr;
    void* exception = nullptr;
    void* idJoueur = pointeurApi.appelle(getterId, joueur, nullptr, &exception);
    const auto* valeurId = !exception && idJoueur ? static_cast<const std::int64_t*>(fabrique.deballe(idJoueur)) : nullptr;
    if (!valeurId || *valeurId != id) return nullptr;
    const void* getterApparence = fabrique.methodeVirtuelle(joueur, fabrique.methodeApparenceJoueur);
    void* apparence = getterApparence ? pointeurApi.appelle(getterApparence, joueur, nullptr, &exception) : nullptr;
    return exception ? nullptr : apparence;
}


void* ResoutApparenceAvecCache(void* source, void* entite, const void* original, const void* methode) {
    void* resultat = reinterpret_cast<void* (*)(void*, void*, const void*)>(original)(source, entite, methode);
    if (resultat || !apiFabriqueEntitesPrete || !MondeSecondaireActif() || GetCurrentThreadId() != mainThread || !entite) return resultat;
    const auto id = apiFabriqueEntites.idEntite(entite, nullptr);
    void* apparence = apiFabriqueEntites.apparenceCache(source, id, nullptr);
    if (!apparence) apparence = ApparenceJoueurCorrespondante(source, id);
    if (!apparence) {
        if (populationEntiteEnCours && populationEntiteEnCours->entite == entite) {
            populationEntiteEnCours->sourceApparence = source;
        }
        return nullptr;
    }
    if (!apparenceLocaleRecuperee) {
        apparenceLocaleRecuperee = true;
        LogVerbose("entities=appearance_resolved_from_local_cache");
    }
    return apiFabriqueEntites.copieApparence(apparence, nullptr);
}


void DifferePopulation(void* population, void* entite, void* apparences, int s) {
    constexpr size_t attenteMax = 2048;
    if (!EstSessionValide(s) || !reprisePopulationPrete || reprisePopulationEnCours || !apparences || !entite
        || entitesEnAttente.size() >= attenteMax) return;
    const auto id = apiFabriqueEntites.idEntite(entite, nullptr);
    for (auto& entree : entitesEnAttente) {
        if (entree.id == id && vueApi.target(entree.population) == population
            && vueApi.target(entree.entite) == entite) return;
    }
    const EntiteEnAttente entree{
        vueApi.keepWeak(population, false), vueApi.keepWeak(entite, false), vueApi.keepWeak(apparences, false),
        id, GetTickCount64() + 20000, s};
    if (!entree.population || !entree.entite || !entree.apparences) {
        LibereEntiteEnAttente(entree);
        return;
    }
    entitesEnAttente.push_back(entree);
    if (!attentePopulationObservee[s]) {
        attentePopulationObservee[s] = true;
        LogVerbose(s >= 1 ? "entities=creation_deferred_until_appearance scope=secondary"
                          : "entities=creation_deferred_until_appearance scope=primary");
    }
}


bool PeupleEntiteDeLaCarte(void* receveur, void* service, void* entite, int s, const void* original, const void* methode) {
    auto& fabrique = apiFabriqueEntites;
    if (!MondeSecondaireActif() || !service || GetCurrentThreadId() != mainThread
        || original != reinterpret_cast<const void*>(fabrique.populationOriginale)) {
        reinterpret_cast<void (*)(void*, void*, const void*)>(original)(receveur, entite, methode);
        return true;
    }
    PopulationEntiteEnCours tentative{service, entite, nullptr, false};
    auto* precedente = populationEntiteEnCours;
    populationEntiteEnCours = &tentative;
    void* exception = nullptr;
    void* arguments[]{entite};
    __try {
        pointeurApi.appelle(fabrique.methodePopulation, receveur, arguments, &exception);
    } __finally {
        populationEntiteEnCours = precedente;
    }
    if (!exception) return true;
    if (tentative.apparenceAbsente && api.objectGetClass(exception) == fabrique.classeExceptionNulle) {
        DifferePopulation(receveur, entite, tentative.sourceApparence, s);
        if (!repriseSansApparenceObservee[s]) {
            repriseSansApparenceObservee[s] = true;
            LogVerbose(s >= 1 ? "entities=population_continued_without_appearance scope=secondary"
                              : "entities=population_continued_without_appearance scope=primary");
        }
        return false;
    }
    if (reprisePopulationEnCours) {
        Log(s >= 1 ? "entities=retry_error scope=secondary" : "entities=retry_error scope=primary");
        return false;
    }
    apiAmorcage.leveException(exception);
    return false;
}


bool AppelRenduEntites(void* receveur, void* entite, AppelSession appel, const void* original, const void* methode) {
    const bool initialise = appel == AppelSession::InitialiseRenduEntites;
    void* service = receveur;
    if (!initialise && receveur && apiFabriqueEntitesPrete) {
        api.fieldGetValue(receveur, apiFabriqueEntites.champServicePopulation, &service);
    }
    const int s = apiFabriqueEntitesPrete
        ? SessionProprietaireSecondaire(service, initialise ? apiFabriqueEntites.champBusInit : apiFabriqueEntites.champBusPopulation)
        : 0;
    const bool pourSec = EstSessionSecondaire(s);
    const int avant = fabriqueEntitesActive;
    if (pourSec && (amorcages[s].etat == EtatAmorcage::Termine || !PrepareFabriqueEntites(s))) {
        Log("entities=factory_unavailable");
        if (amorcages[s].etat != EtatAmorcage::Termine) amorcages[s].etat = EtatAmorcage::AArreter;
        return false;
    }
    const bool surThreadUnity = GetCurrentThreadId() == mainThread;
    static thread_local int profondeurRenduEnt = 0;
    const bool compteEnt = surThreadUnity && profondeurRenduEnt == 0;
    const std::uint64_t tEnt = compteEnt ? PerfHorloge() : 0;
    if (surThreadUnity) ++profondeurRenduEnt;
    bool traitee = false;
    const auto contexte = EntreContexteVisuel(surThreadUnity && MondeSecondaireActif() ? s : SESSION_INDETERMINEE);
    if (surThreadUnity && fabriquesEntites[s].references) ChangeFabriqueEntites(s);
    __try {
        if (initialise) {
            reinterpret_cast<void (*)(void*, const void*)>(original)(receveur, methode);
            if (pourSec) {
                fabriqueInitialisee[s] = true;
                LogVerbose("entities=factory_initialized");
            }
        } else if (!pourSec || fabriqueInitialisee[s] || InitialiseFabriqueDepuisPopulation(s, service)) {
            traitee = PeupleEntiteDeLaCarte(receveur, service, entite, s, original, methode);
            if (traitee && !populationObservee[s] && (pourSec || MondeSecondaireActif())) {
                populationObservee[s] = true;
                LogVerbose(pourSec ? "entities=initial_population_complete scope=secondary"
                                   : "entities=initial_population_complete scope=primary");
            }
        } else {
            Log("entities=population_dependencies_missing");
            amorcages[s].etat = EtatAmorcage::AArreter;
        }
    } __finally {
        if (surThreadUnity) ChangeFabriqueEntites(avant);
        QuitteContexteVisuel(contexte);
        if (surThreadUnity && profondeurRenduEnt > 0) --profondeurRenduEnt;
        if (compteEnt) PerfAjouteSection(SectionPerf::EntPop, tEnt);
    }
    if (pourSec && avant == 0) RattacheRacinesEntitesSession(s);
    return traitee;
}


void* AppelleMembreDuRegistre(void* objet, const void* membre, void** arguments) {
    const void* concret = objet ? apiFabriqueEntites.methodeVirtuelle(objet, membre) : nullptr;
    void* exception = nullptr;
    void* valeur = concret ? pointeurApi.appelle(concret, objet, arguments, &exception) : nullptr;
    return exception ? nullptr : valeur;
}


bool GardePopulationEnAttente(const EntiteEnAttente& entree, ULONGLONG maintenant, unsigned& budget) {
    if (maintenant >= entree.expiration) return false;
    if (!budget) return true;
    --budget;
    auto& fabrique = apiFabriqueEntites;
    void* population = vueApi.target(entree.population);
    void* entite = vueApi.target(entree.entite);
    void* apparences = vueApi.target(entree.apparences);
    if (!population || !entite || !apparences) return false;
    void* contexte = nullptr;
    api.fieldGetValue(population, fabrique.champContextePopulation, &contexte);
    void* infos = AppelleMembreDuRegistre(contexte, fabrique.methodeRegistreInfos);
    auto id = entree.id;
    void* parametres[]{&id};
    if (AppelleMembreDuRegistre(infos, fabrique.methodeInfoParId, parametres) != entite) return false;
    void* acteurs = AppelleMembreDuRegistre(contexte, fabrique.methodeRegistreActeurs);
    if (!acteurs) return true;
    if (void* acteur = AppelleMembreDuRegistre(acteurs, fabrique.methodeActeurParId, parametres)) {
        void* service = nullptr;
        api.fieldGetValue(population, fabrique.champServicePopulation, &service);
        if (GardeEntiteDeLaSession(acteur, service)) return false;
    }
    void* exception = nullptr;
    void* arguments[]{entite};
    if (!pointeurApi.appelle(fabrique.methodeApparence, apparences, arguments, &exception) || exception) return true;
    const bool retablie = AppelRenduEntites(population, entite, AppelSession::PeupleCarte,
        reinterpret_cast<const void*>(fabrique.populationOriginale), nullptr);
    if (retablie && EstSessionValide(entree.session) && !rattrapagePopulationObserve[entree.session]) {
        rattrapagePopulationObserve[entree.session] = true;
        LogVerbose(entree.session >= 1 ? "entities=creation_replayed_with_appearance scope=secondary"
                                       : "entities=creation_replayed_with_appearance scope=primary");
    }
    return !retablie;
}


void ActualisePopulationEnAttente() {
    static size_t index = 0;
    static size_t entriesRemaining = 0;
    static unsigned attemptsRemaining = 0;
    if (reprisePopulationEnCours) return;
    if (entitesEnAttente.empty() || !MondeSecondaireActif()) {
        entriesRemaining = 0;
        return;
    }
    const auto maintenant = GetTickCount64();
    if (!entriesRemaining) {
        if (maintenant < prochaineReprisePopulation) return;
        entriesRemaining = entitesEnAttente.size();
        attemptsRemaining = 32;
    }
    // Keep the 200 ms retry interval and the 32 attempts per round. Split that round
    // across frames when entity creation is expensive during simultaneous map loads.
    entriesRemaining = (std::min)(entriesRemaining, entitesEnAttente.size());
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(2);
    const auto populationStart = PerfHorloge();
    reprisePopulationEnCours = true;
    __try {
        do {
            if (index >= entitesEnAttente.size()) index = 0;
            const auto entree = entitesEnAttente[index];
            if (GardePopulationEnAttente(entree, maintenant, attemptsRemaining)) {
                ++index;
            } else {
                LibereEntiteEnAttente(entree);
                entitesEnAttente[index] = entitesEnAttente.back();
                entitesEnAttente.pop_back();
            }
            --entriesRemaining;
        } while (entriesRemaining && attemptsRemaining && !entitesEnAttente.empty() && Clock::now() < deadline);
        if (!entriesRemaining || !attemptsRemaining || entitesEnAttente.empty()) {
            entriesRemaining = 0;
            prochaineReprisePopulation = maintenant + 200;
        }
    } __finally {
        reprisePopulationEnCours = false;
        PerfAjouteSection(SectionPerf::DeferredPopulation, populationStart);
    }
}


void* ConstruitAvecFabrique(void* service, std::uintptr_t entree, void* variante, void* valeurs,
                            AppelSession appel, const void* original, const void* methode) {
    const bool surThreadUnity = apiFabriqueEntitesPrete && MondeSecondaireActif() && GetCurrentThreadId() == mainThread;
    const int s = surThreadUnity ? SessionProprietaireSecondaire(service, apiFabriqueEntites.champBusPopulation) : 0;
    const bool pourSec = EstSessionSecondaire(s);
    const int avant = fabriqueEntitesActive;
    if (pourSec && (amorcages[s].etat == EtatAmorcage::Termine || !PrepareFabriqueEntites(s))) return nullptr;
    const auto contexte = EntreContexteVisuel(surThreadUnity && MondeSecondaireActif() ? s : SESSION_INDETERMINEE);
    if (surThreadUnity && fabriquesEntites[s].references) ChangeFabriqueEntites(s);
    void* resultat = nullptr;
    __try {
        if (pourSec && !fabriqueInitialisee[s] && !InitialiseFabriqueDepuisPopulation(s, service)) {
            Log("entities=creation_dependencies_missing");
            amorcages[s].etat = EtatAmorcage::AArreter;
        } else if (appel == AppelSession::ConstruitEntite) {
            const auto drapeaux = reinterpret_cast<std::uintptr_t>(valeurs);
            resultat = reinterpret_cast<void* (*)(void*, void*, int, bool, bool, const void*)>(original)(
                service, reinterpret_cast<void*>(entree), static_cast<int>(drapeaux),
                ((drapeaux >> 32) & 0xff) != 0, ((drapeaux >> 40) & 0xff) != 0, methode);
        } else {
            resultat = reinterpret_cast<void* (*)(void*, std::uintptr_t, void*, int, const void*)>(original)(
                service, entree, valeurs, static_cast<int>(reinterpret_cast<std::uintptr_t>(variante)), methode);
        }
        if (pourSec && resultat) RattacheEntiteSession(resultat, service);
    } __finally {
        if (surThreadUnity) ChangeFabriqueEntites(avant);
        QuitteContexteVisuel(contexte);
    }
    if (pourSec && avant == 0) RattacheRacinesEntitesSession(s);
    return resultat;
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
