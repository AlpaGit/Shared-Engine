#include "presentation/view_state.h"
#include <cstring>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

namespace {

EvenementUnity TrouveEvenement(const char* nom) {
    void* classe = FindClass("UnityEngine.UIElements", nom);
    if (!classe) {
        return {};
    }
    const void* libere = vueApi.method(classe, "Dispose", 0);
    for (void* type = classe; type; type = api.classGetParent(type)) {
        void* curseur = nullptr;
        while (const void* methode = vueApi.methods(type, &curseur)) {
            if (std::strcmp(vueApi.methodName(methode), "GetPooled") == 0 && vueApi.paramCount(methode) == 1) {
                void* parametre = vueApi.classFromType(vueApi.parameter(methode, 0));
                if (parametre && std::strcmp(api.classGetName(parametre), "IPointerEvent") == 0) {
                    return {methode, libere};
                }
            }
        }
    }
    return {};
}


EvenementUnity TrouveEvenementClavier(const char* nom) {
    void* classe = FindClass("UnityEngine.UIElements", nom);
    if (!classe) return {};
    const void* libere = vueApi.method(classe, "Dispose", 0);
    for (void* type = classe; type; type = api.classGetParent(type)) {
        void* curseur = nullptr;
        while (const void* methode = vueApi.methods(type, &curseur)) {
            if (std::strcmp(vueApi.methodName(methode), "GetPooled") == 0 && vueApi.paramCount(methode) == 3) {
                return {methode, libere};
            }
        }
    }
    return {};
}

} // namespace

bool LiePointeurApi(HMODULE jeu) {
    if (!Resolve(jeu, "il2cpp_class_get_nested_types", pointeurApi.typesImbriques)
        || !Resolve(jeu, "il2cpp_object_new", pointeurApi.alloueObjet)
        || !Resolve(jeu, "il2cpp_runtime_invoke", pointeurApi.appelle)
        || !Resolve(jeu, "il2cpp_runtime_class_init", pointeurApi.initialiseClasse)
        || !Resolve(jeu, "il2cpp_field_static_get_value", pointeurApi.litStatique)) {
        return false;
    }
    auto classeUi = [](const char* nom) { return FindClass("UnityEngine.UIElements", nom); };
    void* panneau = classeUi("BaseRuntimePanel");
    void* focusCtrl = classeUi("FocusController");
    void* eventBase = classeUi("EventBase");
    void* peripherique = classeUi("PointerDeviceState");
    void* typePointeur = classeUi("PointerType");
    void* idPointeur = classeUi("PointerId");
    void* donnees = TypeImbrique(classeUi("PanelEventHandler"), "PointerEvent");
    if (!typePointeur || !idPointeur || !donnees) {
        return false;
    }
    pointeurApi.classeDonnees = donnees;
    pointeurApi.classeTypeSouris = typePointeur;
    pointeurApi.classeIdentifiantPointeur = idPointeur;
    pointeurApi.classeTextElement = classeUi("TextElement");
    // UI Toolkit buttons and labels also derive from TextElement. Check isReadOnly.
    BindMethod(pointeurApi.classeTextElement, "get_isReadOnly", 0, pointeurApi.texteLectureSeule);
    pointeurApi.constructeurDonnees = vueApi.method(donnees, ".ctor", 0);
    pointeurApi.champTypeSouris = api.classGetFieldFromName(typePointeur, "mouse");
    pointeurApi.champNombrePointeurs = api.classGetFieldFromName(idPointeur, "maxPointers");
    pointeurApi.evenements = {TrouveEvenement("PointerDownEvent"), TrouveEvenement("PointerUpEvent"),
                              TrouveEvenement("PointerMoveEvent"), TrouveEvenement("PointerCancelEvent")};
    pointeurApi.toucheAppui = TrouveEvenementClavier("KeyDownEvent");
    pointeurApi.toucheRelache = TrouveEvenementClavier("KeyUpEvent");
    if (void* molette = classeUi("WheelEvent")) {
        pointeurApi.libereMolette = vueApi.method(molette, "Dispose", 0);
        void* curseur = nullptr;
        while (const void* methode = vueApi.methods(molette, &curseur)) {
            if (std::strcmp(vueApi.methodName(methode), "GetPooled") != 0 || vueApi.paramCount(methode) != 2) continue;
            void* typePointeurEvt = vueApi.classFromType(vueApi.parameter(methode, 1));
            if (typePointeurEvt && std::strcmp(api.classGetName(typePointeurEvt), "IPointerEvent") == 0) {
                BindMethod(methode, pointeurApi.creeMolette);
                break;
            }
        }
    }
    for (const auto& evenement : pointeurApi.evenements) {
        if (!evenement.cree || !evenement.libere) {
            return false;
        }
    }
    // BaseVisualElementPanel.get_focusController is abstract. Resolve it on the concrete panel.
    BindMethod(panneau, "get_focusController", 0, pointeurApi.controleurFocus);
    BindMethod(focusCtrl, "GetLeafFocusedElement", 0, pointeurApi.elementFocusFeuille);
    BindMethod(eventBase, "set_target", 1, pointeurApi.cibleEvenement);
    BindMethod(eventBase, "get_isPropagationStopped", 0, pointeurApi.propagationArretee);
    return pointeurApi.constructeurDonnees && pointeurApi.champTypeSouris && pointeurApi.champNombrePointeurs
        && pointeurApi.creeMolette && pointeurApi.libereMolette
        && BindMethod(vueApi.panelClass, "get_panel", 0, pointeurApi.panneau)
        && BindMethod(classeUi("PanelRaycaster"), "get_panel", 0, pointeurApi.panneauRayonNatif)
        && BindMethod(panneau, "ScreenToPanel", 1, pointeurApi.versPanneau)
        && BindMethod(panneau, "PointerLeavesPanel", 1, pointeurApi.quittePanneau)
        && BindMethod(panneau, "SendEvent", 2, pointeurApi.envoie)
        && BindMethod(peripherique, "GetPanel", 2, pointeurApi.panneauDuPointeur)
        && BindMethod(peripherique, "PressButton", 2, pointeurApi.presseBouton)
        && BindMethod(peripherique, "ReleaseButton", 2, pointeurApi.relacheBouton)
        && BindMethod(peripherique, "ReleaseAllButtons", 1, pointeurApi.relacheTous)
        && BindMethod(donnees, "set_pointerType", 1, pointeurApi.type)
        && BindMethod(donnees, "set_pointerId", 1, pointeurApi.identifiant)
        && BindMethod(donnees, "set_isPrimary", 1, pointeurApi.sourisPrincipale)
        && BindMethod(donnees, "set_button", 1, pointeurApi.bouton)
        && BindMethod(donnees, "set_pressedButtons", 1, pointeurApi.boutons)
        && BindMethod(donnees, "set_clickCount", 1, pointeurApi.clics)
        && BindMethod(donnees, "set_modifiers", 1, pointeurApi.modificateurs)
        && BindMethod(donnees, "set_position", 1, pointeurApi.position)
        && BindMethod(donnees, "set_localPosition", 1, pointeurApi.positionLocale)
        && BindMethod(donnees, "set_deltaPosition", 1, pointeurApi.deplacement);
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
