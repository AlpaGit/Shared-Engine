<p align="center">
  <img src=".github/mark.svg" width="92" alt="Shared Engine">
</p>

<h1 align="center">Shared Engine (Fork autonome)</h1>
<p align="center"><strong>Un seul moteur Unity pour plusieurs fenêtres de DOFUS 3, sans compilation manuelle ni fichiers privés.</strong></p>
<p align="center">
  <kbd>Windows x64</kbd> &nbsp; <kbd>100 % open source</kbd> &nbsp; <kbd>Adaptation automatique</kbd> &nbsp; <kbd>Projet indépendant</kbd>
</p>

Shared Engine permet de faire tourner plusieurs comptes DOFUS 3 (jusqu'à huit fenêtres indépendantes) au sein d'un même processus Unity afin de réduire fortement la consommation de **RAM, CPU et GPU**. Chaque fenêtre conserve sa propre scène, son interface et ses entrées, tandis que la fenêtre active garde la priorité pour le rendu et l'audio.

> [!WARNING]
> **Projet indépendant, sans affiliation avec Ankama.** Ankama ne l'approuve pas et ne le soutient pas.
> Cette extension modifie le comportement du client en mémoire. [Ankama interdit les clients modifiés](https://support.ankama.com/hc/fr/articles/201376953-Reconna%C3%AEtre-le-phishing-et-s-en-prot%C3%A9ger) ; son utilisation se fait à vos risques et peut exposer votre compte à une [sanction](https://support.ankama.com/hc/fr/articles/203883193-Les-diff%C3%A9rents-types-de-sanction).
> Le logiciel est fourni « en l'état », sans aucune garantie : les auteurs et contributeurs déclinent toute responsabilité en cas de sanction, dysfonctionnement, perte de données ou tout autre dommage lié à son utilisation.

## Crédits

Ce dépôt est un fork de **[Eternam001/Shared-Engine](https://github.com/Eternam001/Shared-Engine)** (licence MIT), créé par **Eternam001 (Alkentarrere)**.

Tout le travail de fond sur l'architecture du moteur partagé vient du projet original : isolation des sessions et des services métier, présentation multi-fenêtres Direct3D 12, routage indépendant du clavier et de la souris, gestion des caches partagés et ajustements de performances (ramasse-miettes, animations 2D, cadence des fenêtres en arrière-plan).

## Vision et mise en perspective technique

Ce fork repose sur deux idées simples :

1. **Un outil ouvert et direct, sans barrière artificielle.** L'objectif est que n'importe qui puisse auditer le code, le compiler depuis GitHub ou installer la dernière release en quelques secondes, sans passer par un site à énigmes, un serveur Discord ou des fichiers privés retenus à part.
2. **Rester lucide sur ce que permet (et ne permet pas) cette approche.** Techniquement, Shared Engine est une expérimentation intéressante qui montre ce qu'il est possible d'obtenir en contournant le modèle mono-fenêtre d'Unity. En revanche, cette méthode repose sur des hooks très bas niveau dans le moteur et dans le binaire IL2CPP : **elle n'est pas viable pour être livrée et maintenue en production par un studio**. Les limites constatées en multi-compte découlent avant tout des contraintes structurelles du choix de moteur, pas d'un manque de compétence des équipes d'Ankama. Ce projet n'a donc pas vocation à donner des leçons au studio, mais simplement à proposer une base technique transparente et maintenable pour ceux qui souhaitent l'étudier ou l'essayer à leurs risques.

## Différences par rapport au projet d'origine

| Aspect | Dépôt d'origine (`Eternam001/Shared-Engine`) | Ce fork (`AlpaGit/Shared-Engine`) |
| :--- | :--- | :--- |
| **Compilation depuis GitHub** | Incomplète sans 3 fichiers distribués sur Discord (`patch_profiles.py`, `profile-*.json`, `symbols-*.json`) | Entièrement compilable depuis ce dépôt public via `scripts/build_universal.py` |
| **Offsets et profils** | Figés dans `version.dll` au moment de la compilation pour une seule version de DOFUS | Chargés et assemblés dynamiquement en mémoire (C++17), aucun offset figé dans le binaire |
| **Mises à jour de DOFUS 3** | Nécessite une nouvelle compilation ou un nouveau build à chaque mise à jour du client | Moteur de migration embarqué dans `version.dll` : régénération et validation locales à la volée |
| **Contrôle `FileCheck`** | Intercepté pour déclarer `version.dll` comme absent | **Hook entièrement retiré** : aucune interception ni dissimulation vis-à-vis du client |
| **Distribution** | Fichiers et binaires partagés sur Discord | Releases GitHub automatiques à chaque mise à jour (`version.dll` unique ou archive 1 clic) |

### Détail des changements

- **Suppression complète du hook `FileCheck` :** le dépôt d'origine détournait la vérification `FileCheck` pour faire croire au client que `version.dll` n'existait pas. Falsifier un contrôle d'intégrité ajoute un risque inutile de détection ou de sanction pour un outil qui ne relève pas de la triche. Ce hook, son point de dispatch et ses tests ont été supprimés : le fork fonctionne à découvert.
- **Adaptation automatique aux mises à jour du client :** `version.dll` intègre un outil autonome (`shared-engine-migrator.exe`) accompagné d'une recette structurelle compacte (`core/recipes/reference-recipe.json.gz`, sans aucun binaire Ankama). Lors du premier lancement ou après une mise à jour de DOFUS 3, il lit directement `global-metadata.dat`, `GameAssembly.dll` et `UnityPlayer.dll` sur votre machine, reconstruit et vérifie `symbols.json` et `profile.json`, puis les met en cache dans `%LOCALAPPDATA%\DofusSharedEngine\profiles\<sha256>\`.
- **Expérience fluide au lancement :** l'adaptation prend une quinzaine à une vingtaine de secondes la première fois (une petite fenêtre indique l'avancement et coordonne les comptes si plusieurs fenêtres sont lancées ensemble). Tous les lancements suivants chargent le cache en quelques millisecondes.
- **Livraison clé en main :** GitHub Actions vérifie les tests et publie automatiquement un unique fichier `version.dll` prêt à l'emploi ainsi qu'une archive contenant les scripts `Install-SharedEngine.bat` et `Uninstall-SharedEngine.bat` et leurs empreintes SHA-256.

## Installation clé en main (Windows x64)

1. Fermez toutes les fenêtres de DOFUS 3.
2. Téléchargez la dernière version depuis les [Releases GitHub](https://github.com/AlpaGit/Shared-Engine/releases/latest).
3. Choisissez l'une des deux méthodes :
   - **Installation en un clic :** extrayez `Shared-Engine-win64.zip` et double-cliquez sur `Install-SharedEngine.bat`.
   - **Fichier unique (manuel) :** copiez uniquement `version.dll` dans le dossier d'installation de DOFUS 3, à côté de `Dofus.exe`.
4. Lancez vos comptes normalement depuis Ankama Launcher.

Pour désinstaller, fermez DOFUS puis lancez `Uninstall-SharedEngine.bat` ou supprimez `version.dll` du dossier du jeu. Vous pouvez également supprimer le dossier de cache `%LOCALAPPDATA%\DofusSharedEngine` si vous souhaitez tout nettoyer.

## Compatibilité

| Plateforme | Statut |
| :--- | :--- |
| Windows 10 et 11 (x64) | Pris en charge |
| macOS | Non pris en charge |
| Linux | Non pris en charge |

Une mise à jour majeure de DOFUS 3 ou d'Unity qui modifie profondément la structure interne du jeu peut tout de même dépasser les capacités de la migration automatique et nécessiter une mise à jour de la recette.

## Compiler depuis les sources

Le dépôt contient tout le nécessaire pour exécuter les tests et produire un `version.dll` universel sous Windows (Visual Studio Build Tools MSVC x64 + Python 3.12 + `pefile`, `capstone`, `pyinstaller`) :

```powershell
# Lancer les tests Python
$env:PYTHONPATH = "$PWD/tests"
python -m unittest discover -s tests -p "*_tests.py" -v

# Empaqueter le moteur de migration autonome
$recipe = (Resolve-Path "core/recipes/reference-recipe.json.gz").Path
pyinstaller --onefile --noconsole --name shared-engine-migrator `
  --paths scripts --collect-binaries capstone --add-data "$recipe;." `
  --distpath build-migrator --workpath build-pyinstaller --specpath build-pyinstaller `
  scripts/runtime_migrator.py

# Compiler le binaire universel version.dll
python scripts/build_universal.py --out release-stage --work build-obj --migrator build-migrator/shared-engine-migrator.exe
```

## Signaler un problème

Si vous ouvrez une issue sur ce dépôt, indiquez les versions de Windows, de DOFUS 3 et de la release utilisée, ainsi que votre configuration matérielle (processeur, carte graphique, mémoire vive, nombre d'écrans), le nombre de fenêtres ouvertes et la manière de reproduire le problème. Si le souci survient pendant l'adaptation automatique après une mise à jour, le journal local se trouve dans `%LOCALAPPDATA%\DofusSharedEngine\migrator.log`.

**Protégez vos données personnelles :** retirez toujours les noms de comptes, chemins utilisateurs complets ou journaux contenant des informations privées avant de partager un retour.

---

La [licence MIT](LICENSE) couvre les contributions originales de Shared Engine ainsi que celles de ce fork. Elle ne s'étend pas au client DOFUS, aux marques ni aux contenus d'Ankama.
