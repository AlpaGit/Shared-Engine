#include "input_state.h"
#include "presentation/view_state.h"
#include "host/host_hooks.h"
#include <client_symbols_generated.h>

namespace shared_engine {

#ifdef DOFUS_SHARED_ENGINE

bool LieApiClavier(HMODULE jeu) {
    auto& clavier = apiClavier;
    auto typeEntree = [](const char* nom) { return FindClass("UnityEngine.InputSystem", nom); };
    auto typeBasNiveau = [](const char* nom) { return FindClass("UnityEngine.InputSystem.LowLevel", nom); };
    void* service = FindClass("", symbols::Input_ServiceClass);
    void* entree = typeEntree("InputSystem");
    void* chaine = FindClass("System", "String");
    void* typeEtat = typeBasNiveau("InputState");
    void* typePeripherique = typeEntree("InputDevice");
    void* etat = typeBasNiveau("KeyboardState");
    void* utilisateur = FindClass("UnityEngine.InputSystem.Users", "InputUser");
    clavier.classeClavier = typeEntree("Keyboard");
    clavier.classeLecteur = typeEntree("PlayerInput");
    if (!service || !entree || !chaine || !typeEtat || !typePeripherique || !etat || !utilisateur
        || !clavier.classeClavier || !clavier.classeLecteur) return false;

    clavier.champBus = api.classGetFieldFromName(service, symbols::Input_ServiceBusField);
    clavier.champUtilisateur = api.classGetFieldFromName(clavier.classeLecteur, "m_InputUser");
    void* curseur = nullptr;
    while (const void* methode = vueApi.methods(entree, &curseur)) {
        const char* nom = vueApi.methodName(methode);
        if (std::strcmp(nom, "RegisterLayout") == 0 && vueApi.paramCount(methode) == 3
            && vueApi.classFromType(vueApi.parameter(methode, 0)) == chaine) {
            BindMethod(methode, clavier.enregistreDisposition);
            break;
        }
    }
    curseur = nullptr;
    while (const void* methode = vueApi.methods(typeEtat, &curseur)) {
        if (std::strcmp(vueApi.methodName(methode), "Change") == 0 && vueApi.paramCount(methode) == 3
            && vueApi.classFromType(vueApi.parameter(methode, 0)) == typePeripherique) {
            BindMethod(methode, clavier.appliqueEtat);
            break;
        }
    }
    std::int32_t (*tailleValeur)(void*, std::uint32_t*) = nullptr;
    std::uint32_t alignement = 0;
    std::uint32_t (*tailleEtat)(void*, const void*) = nullptr;
    std::uint32_t (*formatEtat)(const void*) = nullptr;
    EvenementClavierUnity exemple{};
    // Keyboard and text focus synchronization are optional.
    BindMethod(clavier.classeClavier, "get_current", 0, clavier.clavierCourant);
    BindMethod(entree, "EnableDevice", 1, clavier.activePeripherique);
    clavier.classeInputCustomEvent = FindClass("Core.Engine.Inputs.Events", "InputCustomEvent");
    if (clavier.classeInputCustomEvent) {
        clavier.champFocusTexteInput = api.classGetFieldFromName(clavier.classeInputCustomEvent, "s_isFocusedOnTextInput");
        BindMethod(clavier.classeInputCustomEvent, "get_isFocusedOnTextInput", 0, clavier.focusTexteActif);
    }
    return clavier.champBus && clavier.champUtilisateur && clavier.appliqueEtat && clavier.enregistreDisposition
        && Resolve(jeu, "il2cpp_class_value_size", tailleValeur)
        && tailleValeur(etat, &alignement) == static_cast<std::int32_t>(exemple.etat.size())
        && BindMethod(typeBasNiveau("StateEvent"), "get_stateSizeInBytes", 0, tailleEtat)
        && tailleEtat(&exemple, nullptr) == exemple.etat.size()
        && BindMethod(etat, "get_Format", 0, formatEtat) && formatEtat(nullptr) == exemple.entete.format
        && BindMethod(clavier.classeLecteur, "get_actions", 0, clavier.actions)
        && BindMethod(clavier.classeLecteur, "set_neverAutoSwitchControlSchemes", 1, clavier.basculeAutomatique)
        && BindMethod(clavier.classeLecteur, "get_user", 0, clavier.utilisateur)
        && BindMethod(typeEntree("InputActionAsset"), "get_devices", 0, clavier.peripheriques)
        && BindMethod(utilisateur, "get_valid", 0, clavier.utilisateurValide)
        && BindMethod(utilisateur, "PerformPairingWithDevice", 3, clavier.associePeripherique)
        && BindMethod(utilisateur, "AssociateActionsWithUser", 1, clavier.associeActions)
        && BindMethod(entree, "AddDevice", 3, clavier.ajoutePeripherique)
        && BindMethod(entree, "RemoveDevice", 1, clavier.retirePeripherique)
        && BindMethod(typeEntree("InputDevice"), "get_deviceId", 0, clavier.identifiantPeripherique)
        && BindMethod(typeEntree("InputDevice"), "get_enabled", 0, clavier.peripheriqueActif)
        && BindMethod(typeEntree("InputDevice"), "get_canRunInBackground", 0, clavier.resteActifSansFocusUnity)
        && BindMethod(clavier.classeClavier, "MakeCurrent", 0, clavier.rendCourant)
        && BindMethod(clavier.classeClavier, "get_Item", 1, clavier.controleTouche)
        && BindMethod(FindClass("UnityEngine.InputSystem.Controls", "ButtonControl"), "get_isPressed", 0, clavier.toucheEnfoncee)
        && BindMethod(etat, "Set", 2, clavier.etatTouche)
        && BindMethod(typeBasNiveau("InputEvent"), "set_time", 1, clavier.tempsEvenement)
        && BindMethod(typeEtat, "get_currentTime", 0, clavier.tempsEntrees);
}


bool LieApiSouris(HMODULE jeu) {
    apiSouris.classe = FindClass("UnityEngine.InputSystem", "Mouse");
    void* pointeur = FindClass("UnityEngine.InputSystem", "Pointer");
    void* etat = FindClass("UnityEngine.InputSystem.LowLevel", "MouseState");
    std::int32_t (*tailleValeur)(void*, std::uint32_t*) = nullptr;
    std::uint32_t (*tailleEtat)(void*, const void*) = nullptr;
    std::uint32_t (*formatEtat)(const void*) = nullptr;
    if (!etat || !Resolve(jeu, "il2cpp_class_value_size", tailleValeur)
        || !BindMethod(FindClass("UnityEngine.InputSystem.LowLevel", "StateEvent"), "get_stateSizeInBytes", 0, tailleEtat)
        || !BindMethod(etat, "get_Format", 0, formatEtat)
        || !BindMethod(apiSouris.classe, "get_current", 0, apiSouris.courante)
        || !BindMethod(apiSouris.classe, "set_current", 1, apiSouris.fixeCourante)
        || !BindMethod(pointeur, "get_current", 0, apiSouris.pointeurCourant)
        || !BindMethod(pointeur, "set_current", 1, apiSouris.fixePointeurCourant)) return false;
    std::uint32_t alignement = 0;
    const auto taille = tailleValeur(etat, &alignement);
    constexpr auto finChamps = offsetof(EtatSourisUnity, clics) + sizeof(std::uint16_t);
    if (taille < static_cast<int>(finChamps) || taille > static_cast<int>(sizeof(EtatSourisUnity))) return false;
    EvenementSourisUnity exemple{};
    exemple.entete.taille = static_cast<std::uint16_t>(sizeof(EnteteEtatUnity) + taille);
    if (tailleEtat(&exemple, nullptr) != static_cast<std::uint32_t>(taille) || formatEtat(nullptr) != exemple.entete.format) {
        return false;
    }
    apiSouris.tailleEvenement = exemple.entete.taille;
    return true;
}

#endif // DOFUS_SHARED_ENGINE

} // namespace shared_engine
