<p align="center">
  <img src=".github/mark.svg" width="92" alt="Shared Engine">
</p>

<h1 align="center">Shared Engine</h1>
<p align="center"><strong>Un seul processus, une seule fenêtre, jusqu’à huit comptes DOFUS 3.</strong></p>
<p align="center">
  <kbd>Bêta ouverte</kbd> &nbsp; <kbd>Windows x64</kbd> &nbsp; <kbd>C++17</kbd> &nbsp; <kbd>Projet indépendant</kbd>
</p>

Shared Engine réunit jusqu’à **huit comptes DOFUS 3 dans une seule instance Unity et une seule fenêtre**, avec bascule instantanée entre personnages et interface native intégrée au jeu. Le projet vise à réduire la consommation **RAM, VRAM, CPU et GPU** par rapport au lancement de plusieurs clients indépendants, tout en gardant chaque compte connecté et actif en arrière-plan.

> [!WARNING]
> **Shared Engine est un projet indépendant, sans affiliation avec Ankama. Ankama ne l’approuve pas et ne le soutient pas.**
> L’extension modifie le fonctionnement du client en mémoire. [Ankama interdit les clients modifiés](https://support.ankama.com/hc/fr/articles/201376953-Reconna%C3%AEtre-le-phishing-et-s-en-prot%C3%A9ger) ; son utilisation se fait à vos risques et peut exposer votre compte à une [sanction](https://support.ankama.com/hc/fr/articles/203883193-Les-diff%C3%A9rents-types-de-sanction).
> Le logiciel est fourni « en l’état », sans aucune garantie : les auteurs et contributeurs déclinent toute responsabilité en cas de sanction, dysfonctionnement, perte de données ou tout autre dommage lié à son utilisation.

---

## Fonctionnalités

- **Une seule fenêtre, un seul processus.** Les comptes lancés depuis l’Ankama Launcher rejoignent automatiquement la même instance Unity, sans fenêtre secondaire ni présentateur natif maison.
- **Interface Comptes intégrée au client.** Un bouton dédié dans la barre du jeu affiche le nombre de comptes connectés et ouvre le **panneau Comptes** (grille 3D 1–4 ou 5–8) : clic pour basculer, glisser-déposer pour réordonner, fermeture individuelle d’un compte et raccourcis personnalisables (par compte, plus précédent / suivant sur `F11` / `F12`).
- **Widget rapide déplaçable.** Une liste compacte en jeu affiche l’état de combat de chaque personnage et prend en charge l’option native *« Passer la fenêtre au premier plan en combat »* en basculant directement sur le bon onglet au début du tour.
- **Arrière-plan connecté et isolé.** Les comptes masqués restent connectés, reçoivent leurs événements (carte, combat, interface) et affichent leur état à jour au retour, sans fuite d’entrées clavier ou souris.
- **Optimisations moteur intégrées.** Arbitrage global du rendu (priorité à l’onglet visible et plafond FPS fenêtre réduite), cadencement des animations 2D (`Animator2D`) en arrière-plan sans bloquer combat ni déplacements, réglage Boehm GC au démarrage, nettoyage borné du cache de sprites UI et arbitrage audio FMOD par compte actif.
- **Diagnostics strictement locaux.** Les journaux de session et minidumps filtrés restent sur votre machine (`single-window-logs/`) avec archivage compressé automatique ; rien n’est envoyé à l’extérieur.

---

## Bêta ouverte et plateformes

La bêta ouverte sert à évaluer la **stabilité** et la **compatibilité** sur des configurations matérielles variées. Les gains de mémoire, de CPU/GPU et de fluidité dépendent de la machine et du nombre de comptes. Une mise à jour de DOFUS peut rendre l’extension temporairement incompatible tant que le profil associé n’est pas mis à jour.

| Plateforme | Disponibilité |
| :--- | :--- |
| Windows 10 et 11 · x64 | Seule version proposée en bêta |
| macOS | Aucune version disponible |
| Linux | Aucune version disponible |

**Vous utilisez macOS ou Linux, ou souhaitez suivre les mises à jour ?** Rejoignez [le Discord du projet](https://discord.gg/V4t4Xg8Ahz).

---

## Installation (Ankama Launcher)

> [!NOTE]
> Aucun binaire `version.dll` n’est distribué sur GitHub. Les versions compilées ainsi que les profils de compatibilité associés sont disponibles uniquement sur [le Discord du projet](https://discord.gg/V4t4Xg8Ahz).

1. Fermez complètement toutes les instances de DOFUS 3.
2. Récupérez `version.dll` sur [le Discord du projet](https://discord.gg/V4t4Xg8Ahz) et placez-la dans le dossier d’installation du jeu :
   ```text
   %LOCALAPPDATA%\Ankama\Dofus-dofus3\version.dll
   ```
3. Lancez vos comptes normalement depuis l’Ankama Launcher (tous d’un coup ou au fil de la session) : ils se regroupent automatiquement dans la même fenêtre.
4. **Désinstallation** : fermez le jeu puis supprimez `version.dll` (ainsi que `single-window-profiles/` si vous utilisez un profil externe sur disque).

> [!TIP]
> Au démarrage, l’hôte vérifie strictement les empreintes SHA-256 de `GameAssembly.dll` et `global-metadata.dat` avant d’activer quoi que ce soit. En cas de mise à jour du client non reconnue, l’extension se désactive proprement sans altérer le jeu. Un profil local placé dans `single-window-profiles/` a toujours priorité sur un profil embarqué.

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
> Le dépôt public compile le **socle portable** et exécute **toutes les suites de tests automatisées hors jeu** sans aucun fichier du client DOFUS.
> Pour compiler ou déployer une `version.dll` fonctionnelle sur le client réel, les fichiers locaux de profil (`Profiles/Local/<version>/profile.json` et `symbols.json`, exclus de Git) sont requis et disponibles sur [le Discord du projet](https://discord.gg/V4t4Xg8Ahz).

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

### 4. Validation du profil local et génération de la DLL autonome

Une fois vos fichiers locaux placés dans `Profiles/Local/<version>/` :

```powershell
# Vérifier le profil contre le client DOFUS installé (lecture seule)
python -B Tools/Profiles/check_installed_client.py --profiles-root Profiles/Local

# Compiler une DLL autonome dist/version.dll embarquant le profil validé
python -B Tools/Trial/build_standalone_dll.py --build-dir build/standalone

# Ou déployer DLL + profils externes ensemble et vérifier les empreintes
python -B Tools/Trial/stage_single_window_host.py install --build-dir build/live-trial --build-config Release
python -B Tools/Trial/stage_single_window_host.py status  --build-dir build/live-trial --build-config Release
```

---

## Partager un retour

Un retour confirmant une session stable de plusieurs heures aide autant qu’un rapport de bug reproductible. Dans une issue GitHub ou sur Discord, précisez :

- Les versions de **Windows**, de **DOFUS** et de **Shared Engine**.
- Votre configuration (**CPU**, **GPU**, **RAM**, nombre d’écrans).
- Le nombre de comptes connectés, la durée de session et le scénario précis (par exemple : *« Après 45 minutes à 6 comptes, la bascule sur le compte 4 en combat laisse le widget figé. »*).

**Protégez vos données privées.** Ne publiez jamais de noms de comptes, chemins personnels, journaux bruts, fichiers de vidage mémoire (`.dmp`) ou profils privés.

---

La [licence MIT](LICENSE) couvre les contributions originales au projet. Elle ne s’étend pas au client DOFUS, aux marques ou aux contenus d’Ankama.
