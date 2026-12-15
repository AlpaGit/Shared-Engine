<p align="center">
  <img src=".github/mark.svg" width="92" alt="Shared Engine">
</p>

<h1 align="center">Shared Engine</h1>
<p align="center"><strong>Un seul moteur Unity pour plusieurs fenêtres de DOFUS 3.</strong></p>
<p align="center">
  <kbd>Bêta ouverte</kbd> &nbsp; <kbd>Windows x64</kbd> &nbsp; <kbd>Projet indépendant</kbd>
</p>

Shared Engine vise à réduire l’empreinte **mémoire, CPU et GPU** quand vous jouez avec plusieurs comptes, tout en appliquant divers ajustements de performances (gestion du ramasse-miettes, multithreading des animations 2D, cadence adaptative des vues en arrière-plan). Jusqu’à huit fenêtres partagent une même instance d’Unity. Chaque compte conserve sa propre vue, et la fenêtre active garde la priorité pour le rendu et le son.

> [!WARNING]
> **Shared Engine est un projet indépendant, sans affiliation avec Ankama. Ankama ne l’approuve pas et ne le soutient pas.**
> L’extension modifie le fonctionnement du client en mémoire. [Ankama interdit les clients modifiés](https://support.ankama.com/hc/fr/articles/201376953-Reconna%C3%AEtre-le-phishing-et-s-en-prot%C3%A9ger) ; son utilisation se fait à vos risques et peut exposer votre compte à une [sanction](https://support.ankama.com/hc/fr/articles/203883193-Les-diff%C3%A9rents-types-de-sanction).
> Le logiciel est fourni « en l’état », sans aucune garantie : les auteurs et contributeurs déclinent toute responsabilité en cas de sanction, dysfonctionnement, perte de données ou tout autre dommage lié à son utilisation.

## Installation clé en main (Windows x64)

1. Téléchargez la dernière version dans les [Releases GitHub](https://github.com/AlpaGit/Shared-Engine/releases/latest).
2. **Option 1 (1 clic)** : extrayez `Shared-Engine-win64.zip`, fermez Dofus et double-cliquez sur `Install-SharedEngine.bat`.
3. **Option 2 (fichier unique)** : copiez simplement **`version.dll`** dans le dossier d’installation de Dofus 3 (à côté de `Dofus.exe`).
4. Lancez vos comptes normalement via Ankama Launcher.

> [!NOTE]
> **Mises à jour Dofus automatiques et transparence :**
> - `version.dll` est compilé sans offsets figés et embarque son propre moteur d’adaptation. Après une mise à jour de DOFUS 3, il régénère et vérifie automatiquement `symbols.json` et `profile.json` à la volée dans `%LOCALAPPDATA%\DofusSharedEngine\profiles\` (une petite fenêtre de progression apparaît une seule fois), puis les lancements suivants sont instantanés.
> - Ce fork **retire complètement** le hook `FileCheck` : aucune interception n’est effectuée sur les contrôles de fichiers du client.
> - Pour désinstaller proprement, double-cliquez sur `Uninstall-SharedEngine.bat` ou supprimez `version.dll`.

## Bêta ouverte

La bêta sert à évaluer la **stabilité** et la **compatibilité** sur des machines variées. Les gains de mémoire, de CPU/GPU et de fluidité restent à mesurer pour chaque configuration. Une mise à jour de DOFUS peut rendre l’extension incompatible.

| Plateforme | Disponibilité |
| :--- | :--- |
| Windows 10 et 11 · x64 | Seule version proposée en bêta |
| macOS | Aucune version disponible |
| Linux | Aucune version disponible |

**Vous utilisez macOS ou Linux ?** Rejoignez [le Discord du projet](https://discord.gg/V4t4Xg8Ahz) pour participer aux travaux de portage et aux futurs essais.

> [!NOTE]
> Le dépôt public permet d’exécuter les tests portables, mais **ne compilera pas tel quel** : la compilation complète de `version.dll` nécessite trois fichiers non distribués sur GitHub (`scripts/patch_profiles.py`, `core/profiles/profile-<version>.json` et `core/profiles/symbols-<version>.json` de même version). Ces fichiers sont disponibles sur [le Discord du projet](https://discord.gg/V4t4Xg8Ahz).

## Partager un retour

Un résultat stable après deux heures nous aide autant qu’un plantage reproductible. Dans une issue GitHub, précisez les versions de Windows, de DOFUS et de Shared Engine, le processeur, la carte graphique, la mémoire vive et le nombre d’écrans.

Indiquez ensuite le nombre de fenêtres, la durée de l’essai et ce qui s’est passé. Par exemple, « Après 45 minutes avec quatre fenêtres, le son reste sur la première quand je passe à la deuxième. »

**Gardez vos données privées.** Écartez les noms de comptes, les chemins personnels, les journaux bruts et les fichiers de vidage mémoire.

---

La [licence MIT](LICENSE) couvre les contributions originales au projet. Elle ne s’étend pas au client DOFUS, aux marques ou aux contenus d’Ankama.
