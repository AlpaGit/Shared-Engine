#include "runtime_state.h"
#include "presentation/window_visibility.h"
#include "sessions/ui_state.h"
#include "world/world_state.h"
#include <cstdio>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

void AppelSondeExceptionUnity(void* receveur, void* exception, void* contexte, const void* original, const void* methode) {
    if (MondeSecondaireActif() && exception && GetCurrentThreadId() == mainThread) {
        void* classe = api.objectGetClass(exception);
        const char* nomClasse = classe ? api.classGetName(classe) : "inconnue";
        const char etiquetteSession = EstSessionValide(sessionVisuelle) ? LettreSession(sessionVisuelle) : '?';
        const int focusS = SessionFenetrePremierPlan();
        const char etiquetteFocus = EstSessionValide(focusS) ? LettreSession(focusS) : 'A';
        struct CleSonde { void* classe; char session; };
        static std::array<CleSonde, 32> dejaVues{};
        static size_t nombreVues = 0;
        bool dejaVue = false;
        for (size_t i = 0; i < nombreVues; ++i) {
            if (dejaVues[i].classe == classe && dejaVues[i].session == etiquetteSession) {
                dejaVue = true;
                break;
            }
        }
        if (!dejaVue && nombreVues < dejaVues.size()) {
            dejaVues[nombreVues++] = {classe, etiquetteSession};
            char message[192]{};
            _snprintf_s(message, sizeof(message), _TRUNCATE,
                        "exception_probe=%s session=%c focus=%c",
                        nomClasse ? nomClasse : "unknown", etiquetteSession, etiquetteFocus);
            Log(message);
        }
    }
    reinterpret_cast<void (*)(void*, void*, void*, const void*)>(original)(receveur, exception, contexte, methode);
}


void SignaleAppelHorsContexte(const char* etiquette, bool& dejaJournalise) {
    if (!dejaJournalise && MondeSecondaireActif() && FenetreSecondaireAuPremierPlan()
        && sessionVisuelle == SESSION_INDETERMINEE && GetCurrentThreadId() == mainThread) {
        dejaJournalise = true;
        char message[128]{};
        _snprintf_s(message, sizeof(message), _TRUNCATE, "out_of_context_probe=%s", etiquette);
        LogVerbose(message);
    }
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
