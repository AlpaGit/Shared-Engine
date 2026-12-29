<p align="center">
  <img src=".github/mark.svg" width="92" alt="Shared Engine">
</p>

<h1 align="center">Shared Engine v2 (Fork autonome)</h1>
<p align="center"><strong>Un seul processus, une seule fenêtre, jusqu’à huit comptes DOFUS 3, compilable et publiable sans fichiers privés.</strong></p>
<p align="center">
  <kbd>Windows x64</kbd> &nbsp; <kbd>C++17</kbd> &nbsp; <kbd>100 % open source</kbd> &nbsp; <kbd>Projet indépendant</kbd>
</p>

Shared Engine réunit jusqu’à **huit comptes DOFUS 3 dans une seule instance Unity et une seule fenêtre** (ou plusieurs fenêtres partitionnées via sharding), avec bascule instantanée entre personnages et interface native intégrée au jeu. Le projet vise à réduire la consommation **RAM, VRAM, CPU et GPU** par rapport au lancement de plusieurs clients indépendants, tout en gardant chaque compte connecté et actif en arrière-plan.

> [!WARNING]
> **Shared Engine est un projet indépendant, sans affiliation avec Ankama. Ankama ne l’approuve pas et ne le soutient pas.**
> L’extension modifie le fonctionnement du client en mémoire. [Ankama interdit les clients modifiés](https://support.ankama.com/hc/fr/articles/201376953-Reconna%C3%AEtre-le-phishing-et-s-en-prot%C3%A9ger) ; son utilisation se fait à vos risques et peut exposer votre compte à une [sanction](https://support.ankama.com/hc/fr/articles/203883193-Les-diff%C3%A9rents-types-de-sanction).
> Le logiciel est fourni « en l’état », sans aucune garantie : les auteurs et contributeurs déclinent toute responsabilité en cas de sanction, dysfonctionnement, perte de données ou tout autre dommage lié à son utilisation.

---

## Crédits et historique des branches

Ce dépôt est un fork autonome de **Eternam001/Shared-Engine** (licence MIT), dont le dépôt d’origine n’est plus en ligne. Tout le travail de fond sur l’architecture mono-fenêtre, l’isolation des sessions, l’interface Comptes intégrée et les garde-fous d’architecture provient de la base upstream.

- **Branche `v2` (branche par défaut)** : nouvelle architecture **mono-fenêtre** (onglets, panneau Comptes intégré, widget rapide, résolveur structurel autonome de profils, configuration modulaire `shared-engine.ini`, sharding multi-fenêtres, deferral UI arrière-plan et déduplication d’environnement de map).
- **Branche `main`** : archive de la génération **v1** (architecture multi-fenêtres D3D12/D3D11 avec migrator embarqué).

---

## Fonctionnalités

- **Une seule fenêtre, un seul processus.** Les comptes lancés depuis l’Ankama Launcher rejoignent automatiquement la même instance Unity, sans fenêtre secondaire ni présentateur natif maison.
- **Interface Comptes intégrée au client.** Un bouton dédié dans la barre du jeu affiche le nombre de comptes connectés et ouvre le **panneau Comptes** (grille 3D 1–4 ou 5–8) : clic pour basculer, glisser-déposer pour réordonner, fermeture individuelle d’un compte et raccourcis personnalisables (par compte, plus précédent / suivant sur `F11` / `F12`).
- **Widget rapide déplaçable.** Une liste compacte en jeu affiche l’état de combat de chaque personnage et prend en charge l’option native *« Passer la fenêtre au premier plan en combat »* en basculant directement sur le bon onglet au début du tour.
- **Arrière-plan connecté et isolé.** Les comptes masqués restent connectés, reçoivent leurs événements (carte, combat, interface) et affichent leur état à jour au retour, sans fuite d’entrées clavier ou souris.
- **Optimisations moteur intégrées.** Arbitrage global du rendu (priorité à l’onglet visible et plafond FPS fenêtre réduite), cadencement des animations 2D (`Animator2D`) en arrière-plan sans bloquer combat ni déplacements, réglage Boehm GC au démarrage, nettoyage borné du cache de sprites UI et arbitrage audio FMOD par compte actif.
- **Diagnostics strictement locaux.** Les journaux de session et minidumps filtrés restent sur votre machine (`shared-engine-logs/`) avec archivage compressé automatique ; rien n’est envoyé à l’extérieur.

---

## Bêta ouverte et plateformes

La bêta ouverte sert à évaluer la **stabilité** et la **compatibilité** sur des configurations matérielles variées. Les gains de mémoire, de CPU/GPU et de fluidité dépendent de la machine et du nombre de comptes. Une mise à jour de DOFUS peut rendre l’extension temporairement incompatible tant que le profil associé n’est pas mis à jour.

| Plateforme | Disponibilité |
| :--- | :--- |
| Windows 10 et 11 (x64) | Pris en charge |
| macOS | Non pris en charge |
| Linux | Non pris en charge |

---

## Installation (Ankama Launcher)

1. Fermez complètement toutes les instances de DOFUS 3.
2. Téléchargez `version.dll` depuis la dernière [Release GitHub](https://github.com/AlpaGit/Shared-Engine/releases/latest) (ou compilez-la vous-même en local avec `--auto-resolve`, voir ci-dessous) et placez-la dans le dossier d’installation du jeu :
   ```text
   %LOCALAPPDATA%\Ankama\Dofus-dofus3\version.dll
   ```
3. Lancez vos comptes normalement depuis l’Ankama Launcher (tous d’un coup ou au fil de la session) : ils se regroupent automatiquement dans la même fenêtre.
4. **Désinstallation** : fermez le jeu puis supprimez `version.dll` (ainsi que `single-window-profiles/` et `shared-engine.ini` si vous les utilisez).

> [!TIP]
> Au démarrage, l’hôte vérifie strictement les empreintes SHA-256 de `GameAssembly.dll` et `global-metadata.dat` avant d’activer quoi que ce soit. En cas de mise à jour du client non reconnue, l’extension se désactive proprement sans altérer le jeu. Il suffit alors de régénérer le profil localement avec `Tools/Profiles/auto_resolve_profile.py` (un profil placé dans `single-window-profiles/` a toujours priorité sur le profil embarqué dans `version.dll`).

---

## Architecture et maintenabilité

Le projet est découpé en modules à dépendances unidirectionnelles afin que le socle portable reste indépendant du client compilé, de Windows et d’Unity :

| Dossier | Dépend de | Rôle |
| :--- | :--- | :--- |
| `Runtime/Core/` | Aucun module | Sessions, files ordonnées, ordonnancement, monde, combat, focus, rendu et arbitrage audio en C++17 pur. |
| `Runtime/SharedAssets/` | `Core` | Déduplication des chargements partagés, suivi des propriétaires et libération différée. |
| `Runtime/Presentation/` | `Core`, `SharedAssets` | Modèles d’onglets, panneau Comptes, widget, raccourcis, saisie et attachement de vue. |
| `Runtime/Bootstrap/` | Modules du Runtime | Assemblage explicite de l’hôte et coordination de trame et de cycle de vie. |
| `Runtime/Adapters/<domaine>/<fournisseur>/` | `Core`, `SharedAssets` | Adaptateurs isolés (compatibilité, cycle de vie, sessions, présentation, audio, mesures). Aucun adaptateur ne dépend d’un autre. |
| `Experiments/` | `Runtime` | Hôte `version.dll` drop-in, relais IPC inter-processus, diagnostics de crash. Désactivé par défaut. |
| `Profiles/Schemas/` | Aucun module | Schémas JSON publics des profils de compatibilité versionnés (clés sémantiques, zéro symbole obfusqué dans `Runtime/`). |
| `Tests/` | Modules testés | Tests déterministes hors jeu, endurance 20 cycles et garde-fous d’architecture. |

Les frontières sont vérifiées automatiquement à chaque compilation et en CI ([.github/workflows/ci.yml](.github/workflows/ci.yml)) via [Tests/Architecture/dependency_rules.py](Tests/Architecture/dependency_rules.py) et [cmake/RuntimeBoundaries.cmake](cmake/RuntimeBoundaries.cmake).

---

## Compilation et tests (développeurs)

> [!NOTE]
> Ce fork est entièrement compilable sans fichier privé externe : le socle portable et les tests tournent sans aucun fichier du jeu, et `Tools/Profiles/auto_resolve_profile.py` génère automatiquement `Profiles/Local/<version>/profile.json` et `symbols.json` à partir de votre installation locale de DOFUS 3.

### Prérequis

- Windows x64 avec **Visual Studio 2022 ou plus récent** (C++17) et **CMake ≥ 3.20**.
- **Python ≥ 3.11** (uniquement pour les tests, la validation de profils et le packaging ; non requis pour le runtime seul).

### 1. Runtime portable seul (zéro adaptateur, zéro profil)

```powershell
cmake -S . -B build/runtime-only -A x64 `
  -DBUILD_TESTING=OFF -DSINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS=OFF
cmake --build build/runtime-only --config Release --parallel
```

### 2. Suite standard (runtime + adaptateurs + 37 tests)

```powershell
cmake -S . -B build/standard -A x64 `
  -DBUILD_TESTING=ON -DSINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS=OFF
cmake --build build/standard --config Release --parallel
ctest --test-dir build/standard -C Release --no-tests=error --output-on-failure
```

### 3. Hôte expérimental `version.dll` + suite complète (42 tests)

```powershell
cmake -S . -B build/live-trial -A x64 `
  -DBUILD_TESTING=ON -DSINGLE_WINDOW_BUILD_EXPERIMENTAL_TRIAL_TOOLS=ON
cmake --build build/live-trial --config Release --parallel
ctest --test-dir build/live-trial -C Release --no-tests=error --output-on-failure
```

### 4. Résolution automatique du profil et génération de la DLL autonome

Sur une machine où DOFUS 3 est installé, `build_standalone_dll.py --auto-resolve` reconstruit les fichiers de profil dans `Profiles/Local/<version>/` (exclus de Git), les valide contre le client et produit `dist/version.dll` :

```powershell
# Générer automatiquement profile.json + symbols.json et compiler dist/version.dll
python -B Tools/Trial/build_standalone_dll.py --auto-resolve --build-dir build/standalone

# Ou vérifier un profil existant contre le client DOFUS installé (lecture seule)
python -B Tools/Profiles/check_installed_client.py --profiles-root Profiles/Local

# Ou déployer DLL + profils externes ensemble et vérifier les empreintes
python -B Tools/Trial/stage_single_window_host.py install --build-dir build/live-trial --build-config Release
python -B Tools/Trial/stage_single_window_host.py status  --build-dir build/live-trial --build-config Release
```

---

## Ajouts de la branche `v2` (fork)

Cette branche `v2` repart de l'architecture mono-fenêtre upstream et ajoute les évolutions suivantes :

- **Suppression de `FileCheckGuard`** : aucun masquage de `version.dll` sur `System.IO.File.Exists`.
- **Résolveur structurel autonome (354 symboles)** : [Tools/Profiles/auto_resolve_profile.py](Tools/Profiles/auto_resolve_profile.py) reconstruit `profile.json`, `symbols.json`, `static_isolation` et `shared_options` directement depuis `GameAssembly.dll` et `global-metadata.dat` en Python pur, sans identifiants obfusqués en dur et sans profil externe requis.
- **Scanner de fuites statiques** : `auto_resolve_profile.py --scan-statics` (avec `--scan-statics-json`, `--include-scanned-leaks` et `--fail-on-static-leaks`) détecte automatiquement les classes Dofus contenant des champs statiques mutables non suivis qui référencent des services de session.
- **Configuration modulaire et sharding multi-fenêtres (`shared-engine.ini`)** : un fichier optionnel `shared-engine.ini` placé à côté de `Dofus.exe` (ou les variables `SHARED_ENGINE_*`) permet d'activer ou désactiver chaque brique indépendamment :
  - `optimizations_only = true` (ou `enable_multi_session = false`) : garde des fenêtres Dofus classiques tout en conservant uniquement les optimisations moteur (Boehm GC, pacing `Animator2D`, nettoyage cache sprites UI).
  - `max_accounts_per_host = 4` et `max_host_shards = 2` : répartit automatiquement les comptes sur plusieurs fenêtres hôtes (par exemple 2 fenêtres de 4 comptes au lieu d'une seule fenêtre de 8) via débordement `FULL` sur le pipe nommé.
  - `enable_lazy_background_ui = true` : diffère `Panel.Repaint` et cadence `Panel.UpdateForRepaint` à 2 Hz sur les onglets masqués (après deux passes de stabilisation de masquage pour éviter tout fantôme visuel), tout en laissant passer `TickSchedulingUpdaters` et en débloquant immédiatement les alertes critiques (tour de combat, MP, mise au premier plan).
  - `enable_shared_map_environment = true` : calcule une empreinte exacte de l'environnement global de carte (shaders + sync time) et évite les re-soumissions GPU redondantes lors des bascules d'onglet entre comptes situés sur la même carte.

Exemple de génération complète et autonome de `dist/version.dll` avec Ninja et MSVC :

```powershell
python -B Tools/Profiles/auto_resolve_profile.py --scan-statics
python -B Tools/Trial/build_standalone_dll.py --auto-resolve --generator Ninja --build-dir build/standalone
```

---

## Partager un retour

Un retour confirmant une session stable de plusieurs heures aide autant qu’un rapport de bug reproductible. Dans une [issue GitHub](https://github.com/AlpaGit/Shared-Engine/issues), précisez :

- Les versions de **Windows**, de **DOFUS** et de **Shared Engine**.
- Votre configuration (**CPU**, **GPU**, **RAM**, nombre d’écrans).
- Le nombre de comptes connectés, la durée de session et le scénario précis (par exemple : *« Après 45 minutes à 6 comptes, la bascule sur le compte 4 en combat laisse le widget figé. »*).

**Protégez vos données privées.** Ne publiez jamais de noms de comptes, chemins personnels, journaux bruts, fichiers de vidage mémoire (`.dmp`) ou profils privés.

---

La [licence MIT](LICENSE) couvre les contributions originales au projet. Elle ne s’étend pas au client DOFUS, aux marques ou aux contenus d’Ankama.
