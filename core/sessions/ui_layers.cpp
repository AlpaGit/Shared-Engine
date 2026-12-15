#include "ui_state.h"
#include "session_state.h"
#include "presentation/view_state.h"

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

std::array<DispositionInterface, MAX_SESSIONS> dispositionsInterface{};
std::array<void*, MAX_SESSIONS> referenceCalquesSessions{};
std::array<void*, NOMBRE_CALQUES> calquesOriginauxA{};
bool originauxAInitialises = false;
void* referenceCalquesA = nullptr;
int calquesVisuelsActifs = 0;

bool ConstruitCalques(int s, DispositionInterface& disposition) {
    if (!EstSessionSecondaire(s)) return false;
    void* exception = nullptr;
    void* listeA = nullptr;
    if (referenceCalquesA) {
        listeA = vueApi.target(referenceCalquesA);
    } else {
        pointeurApi.litStatique(apiInterface.champListe, &listeA);
        if (!listeA) return false;
        referenceCalquesA = vueApi.keep(listeA, false);
        if (!referenceCalquesA) return false;
    }
    if (!listeA) return false;
    void* classeListe = api.objectGetClass(listeA);
    const void* constructeur = vueApi.method(classeListe, ".ctor", 0);
    const void* ajoute = vueApi.method(classeListe, "Add", 1);
    if (!constructeur || !ajoute) return false;
    disposition.liste = pointeurApi.alloueObjet(classeListe);
    if (!disposition.liste) return false;
    referenceCalquesSessions[s] = vueApi.keep(disposition.liste, true);
    if (!referenceCalquesSessions[s]) return false;
    pointeurApi.appelle(constructeur, disposition.liste, nullptr, &exception);
    if (exception) return false;

    // Preserve the original host descriptors so slot 0 can be restored after the last view closes.
    for (size_t i = 0; i < disposition.calques.size(); ++i) {
        void* original = nullptr;
        void* nom = nullptr;
        int ordre = -1;
        if (originauxAInitialises) {
            original = calquesOriginauxA[i];
        } else {
            pointeurApi.litStatique(apiInterface.champsCalques[i], &original);
        }
        if (!original || api.objectGetClass(original) != apiInterface.classeCalque) return false;
        api.fieldGetValue(original, apiInterface.champOrdre, &ordre);
        api.fieldGetValue(original, apiInterface.champNom, &nom);
        if (ordre != static_cast<int>(i) || !nom) return false;
        void* calque = pointeurApi.alloueObjet(apiInterface.classeCalque);
        if (!calque) return false;
        void* description[]{&ordre, nom};
        pointeurApi.appelle(apiInterface.constructeurCalque, calque, description, &exception);
        if (exception) return false;
        void* entree[]{calque};
        pointeurApi.appelle(ajoute, disposition.liste, entree, &exception);
        if (exception) return false;
        disposition.calques[i] = calque;
        disposition.originaux[i] = original;
    }
    if (!originauxAInitialises) {
        calquesOriginauxA = disposition.originaux;
        originauxAInitialises = true;
    }
    return true;
}

} // namespace

int ActiveLayerSlot() noexcept { return calquesVisuelsActifs; }

bool PrepareCalquesSecondaires(int s) {
    auto* opt = OptionsDeSession(s);
    if (!opt) return false;
    DispositionInterface nouvelle{};
    if (!ConstruitCalques(s, nouvelle)) {
        if (referenceCalquesSessions[s]) {
            vueApi.release(referenceCalquesSessions[s]);
            referenceCalquesSessions[s] = nullptr;
        }
        Log("ui=layers_unavailable");
        return false;
    }
    dispositionsInterface[s] = nouvelle;
    InterlockedExchangePointer(&opt->disposition, &dispositionsInterface[s]);
    LogVerbose("ui=layers_isolated");
    return true;
}

void LibereCalquesSecondaires(int s) {
    if (!EstSessionSecondaire(s)) return;
    if (calquesVisuelsActifs == s) {
        BasculeCalquesVisuels(0);
    }
    if (auto* opt = OptionsDeSession(s)) {
        InterlockedExchangePointer(&opt->disposition, nullptr);
    }
    if (referenceCalquesSessions[s]) {
        vueApi.release(referenceCalquesSessions[s]);
        referenceCalquesSessions[s] = nullptr;
    }
    dispositionsInterface[s] = {};
}

void BasculeCalquesVisuels(int cible) {
    if (!EstSessionValide(cible) || cible == calquesVisuelsActifs || !referenceCalquesA) return;
    if (EstSessionSecondaire(cible)) {
        if (!referenceCalquesSessions[cible]) return;
        const auto& calques = dispositionsInterface[cible].calques;
        for (size_t i = 0; i < calques.size(); ++i) {
            apiInterface.ecritStatique(apiInterface.champsCalques[i], calques[i]);
        }
        apiInterface.ecritStatique(apiInterface.champListe, vueApi.target(referenceCalquesSessions[cible]));
        calquesVisuelsActifs = cible;
        return;
    }
    if (!originauxAInitialises) return;
    for (size_t i = 0; i < calquesOriginauxA.size(); ++i) {
        apiInterface.ecritStatique(apiInterface.champsCalques[i], calquesOriginauxA[i]);
    }
    apiInterface.ecritStatique(apiInterface.champListe, vueApi.target(referenceCalquesA));
    calquesVisuelsActifs = 0;
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
