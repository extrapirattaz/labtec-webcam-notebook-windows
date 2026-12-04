# Labtec Webcam Notebook pour Windows 11 (64 bits)

Pilote libre pour la webcam **Labtec Webcam Notebook** (USB `046D:08AA`), qui n'a plus de pilote utilisable sur un Windows récent.

Une fois installé, la webcam apparaît comme une caméra normale, sous le nom **« Labtec Webcam Notebook »**, dans toutes les applications : OBS, Teams, Zoom, Discord, navigateurs, appli Caméra, VTube Studio…

- Pas de pilote 32 bits.
- Pas besoin de désactiver l'antivirus, Secure Boot, l'intégrité de la mémoire ou la signature des pilotes.
- Aucun code ne s'exécute dans le noyau.

> **Uniquement pour cette webcam.** Le programme ne s'attache qu'au matériel `USB\VID_046D&PID_08AA&MI_00`. Les autres webcams Logitech/Labtec, même avec la même puce, ne sont pas prises en charge.

*English summary at the end.*

---

## Matériel pris en charge

| | |
|---|---|
| Modèle | Labtec Webcam Notebook (étiquette `V-UAM36`) |
| Identifiant USB | `046D:08AA` (Logitech / Labtec) |
| Puce USB | Vimicro ZC030x, USB 1.1 (12 Mb/s) |
| Capteur | PixArt PAS202B (détecté automatiquement) |
| Image | 640 × 480, JPEG converti en NV12 |
| Micro intégré | géré par Windows tel quel (audio USB standard) |

## Installation

1. Branchez la webcam.
2. Téléchargez l'archive de la dernière version (onglet **Releases**) et décompressez-la.
3. Clic droit sur **`LabtecSetup.exe`** → *Exécuter en tant qu'administrateur*, ou en PowerShell administrateur :

   ```powershell
   .\LabtecSetup.exe install
   ```

4. Ouvrez votre application : choisissez la caméra **« Labtec Webcam Notebook »**.

L'installation :
- attache à la webcam le pilote **WinUSB de Microsoft**, déjà présent dans Windows et signé par Microsoft ;
- copie les fichiers dans `C:\Program Files\Labtec Webcam Notebook\` ;
- inscrit la caméra virtuelle Windows (API Media Foundation de Windows 11, `MFCreateVirtualCamera`) pour tous les utilisateurs.

Les exécutables ne sont pas signés par un certificat commercial : Windows SmartScreen peut afficher un avertissement au premier lancement (*Informations complémentaires → Exécuter quand même*).

### Désinstallation

```powershell
& "C:\Program Files\Labtec Webcam Notebook\LabtecSetup.exe" uninstall
```

La caméra virtuelle est retirée et la webcam revient à son état d'origine, sans pilote vidéo. Le dossier `C:\Program Files\Labtec Webcam Notebook` peut ensuite être supprimé à la main.

### État

```powershell
& "C:\Program Files\Labtec Webcam Notebook\LabtecSetup.exe" status
```

## Les deux rendus d'image

Le capteur de cette webcam est peu sensible. Le pilote règle lui-même l'exposition plusieurs fois par seconde, avec deux préréglages :

| Préréglage | Rendu |
|---|---|
| **Sombre** (par défaut) | Image contrastée et assez sombre, avec un « effet » marqué. La régulation intégrée de la puce reste active. |
| **Ultra lumineux** | Tout est poussé au maximum : temps de pose long, gain maximal, régulation de la puce coupée. Idéal dans une pièce peu éclairée ; l'image descend vers 6 images/s dans le noir. |

**Changer de rendu dans OBS** (sans redémarrer) : clic droit sur la source → *Propriétés* → *Configurer la vidéo* → **Compensation de contre-jour** (*Backlight Comp*) : `0` = Sombre, `1` = Ultra lumineux.

**Changer de rendu sans application** (administrateur, pris en compte à la prochaine ouverture de la caméra) :

```powershell
& "C:\Program Files\Labtec Webcam Notebook\LabtecSetup.exe" preset ultra
& "C:\Program Files\Labtec Webcam Notebook\LabtecSetup.exe" preset sombre
```

## Réglages

Exposés par l'interface standard Windows (*VideoProcAmp*), visibles dans OBS (*Configurer la vidéo*) et les applications DirectShow / Media Foundation. Ils sont conservés d'une session à l'autre.

| Réglage | Plage | Défaut |
|---|---|---|
| Luminosité | 0–255 | 128 |
| Contraste | 0–255 | 128 |
| Gamma | 1–6 | 4 |
| Netteté | 0–3 | 2 |
| Anti-scintillement | 0 = extérieur, 1 = 50 Hz, 2 = 60 Hz | 50 Hz |
| Compensation de contre-jour | 0 = Sombre, 1 = Ultra lumineux | 0 |

La mise au point se fait à la main en tournant la bague de l'objectif.

## Sécurité

- **Aucun pilote noyau** : la connexion USB passe par WinUSB, le pilote générique signé par Microsoft. Secure Boot, l'intégrité de la mémoire (HVCI) et l'antivirus restent actifs.
- **Accès restreint** : le périphérique USB n'est ouvrable que par le système, les administrateurs et le service caméra de Windows (*Frame Server*, compte `LOCAL SERVICE`). Les applications passent par ce service : les paramètres de **confidentialité de la caméra** de Windows s'appliquent normalement.
- Le pilote vidéo (`LabtecVcam.dll`) tourne dans le service caméra de Windows, avec les droits limités de `LOCAL SERVICE`.
- Aucun accès réseau, aucune télémétrie.

## Limites connues

- **Un port USB à la fois** : WinUSB est attaché à la webcam *sur le port où elle est branchée*. Sur un autre port, relancez `LabtecSetup.exe install`.
- **Une application à la fois** : fermez l'application qui utilise la caméra avant d'en ouvrir une autre.
- La caméra reste listée même webcam débranchée (image noire) ; elle reprend toute seule au rebranchement.
- Une mise à jour (`install`) redémarre le service caméra de Windows : les applications qui filment perdent l'image un instant.
- Windows 11 requis pour la caméra virtuelle (API `MFCreateVirtualCamera`, build 22000 et plus).

## Diagnostic

`zcgrab.exe` (administrateur, caméra fermée dans les autres applications) :

```powershell
.\zcgrab.exe info                 # descripteurs USB, détection du capteur
.\zcgrab.exe diag                 # détection complète + relecture des registres du capteur
.\zcgrab.exe snap photo.jpg 30    # enregistre la 30e image et mesure les images/s
.\zcgrab.exe ae 1                 # trace l'exposition automatique (0 Sombre, 1 Ultra lumineux)
```

## Fonctionnement

```
Webcam USB 046D:08AA
   │  isochrone + requêtes de contrôle fournisseur
WinUSB (pilote Microsoft inclus dans Windows)
   │
LabtecVcam.dll, chargée par le service caméra Windows (Frame Server)
   ├─ initialisation Vimicro ZC030x + PAS202B (séquences du pilote Linux gspca/zc3xx)
   ├─ assemblage des images JPEG, ajout de l'en-tête JPEG
   ├─ exposition automatique logicielle (temps de pose, gain)
   ├─ décodage WIC → NV12 640×480 à 30 i/s
   └─ réglages VideoProcAmp (IKsControl)
   │
Caméra virtuelle Windows « Labtec Webcam Notebook » → toutes les applications
```

| Fichier | Rôle |
|---|---|
| `src/common/zcdev.*` | dialogue USB avec la webcam (registres, i2c du capteur, flux isochrone, exposition) |
| `src/common/pas202b_tables.h` | séquences de registres ZC030x + PAS202B |
| `src/common/zc_jpeg.h` | en-tête JPEG ajouté aux images de la puce |
| `src/common/zcdiag.cpp` | diagnostic du capteur |
| `src/vcam/` | source Media Foundation de la caméra virtuelle (`LabtecVcam.dll`) |
| `src/zcbind/` | installateur `LabtecSetup.exe` (WinUSB, caméra virtuelle, préréglage) |
| `src/zcgrab/` | outil de diagnostic `zcgrab.exe` |

### Mesures faites sur le matériel

- Temps de trame du capteur (registres `0x04/0x05`) : stable jusqu'à 1300 ; à partir d'environ 1600, la puce cesse d'envoyer des images.
- La régulation intégrée de la puce (registre `0x180`, bit `0x40`) réécrit l'exposition du capteur environ 2 secondes après le démarrage. Elle reste active en *Sombre* et est coupée en *Ultra lumineux*.
- Le gain global du capteur (registre `0x10`, 0–31) éclaircit peu ; le temps de pose est le levier principal.

## Compiler

Prérequis : Visual Studio 2022 (C++ desktop), Windows SDK 10.0.22621 ou plus récent, CMake 3.20+.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Résultat dans `build\Release\` : `LabtecSetup.exe`, `LabtecVcam.dll`, `zcgrab.exe` (runtime C++ statique, aucun redistribuable à installer).

## Crédits et licence

- Protocole Vimicro ZC030x et séquences du capteur PAS202B : pilote Linux **gspca zc3xx** (Jean-François Moine, Michel Xhaard, Serge A. Suchkov), GPL-2.0-or-later.
- Signification des registres du PAS202B : pilote Linux **gspca sonixb**, GPL-2.0-or-later.
- Structure de la caméra virtuelle Media Foundation : **VCamSample** de Simon Mourier, licence MIT (voir `third_party/VCamSample-LICENSE.txt`).

Ce projet est distribué sous licence **GNU GPL version 2 ou ultérieure** (`GPL-2.0-or-later`), voir [LICENSE](LICENSE).

Logitech et Labtec sont des marques de leurs propriétaires respectifs. Ce projet n'est ni affilié à Logitech ni approuvé par elle.

---

## English summary

Free user-mode driver for the **Labtec Webcam Notebook** (USB `046D:08AA`, Vimicro ZC030x bridge, PAS202B sensor) on 64-bit Windows 11. It binds Microsoft's signed inbox **WinUSB** driver to the camera (no kernel code, no test signing, Secure Boot/HVCI stay on). It then exposes the camera to every application as a Windows virtual camera named "Labtec Webcam Notebook".

Two picture presets are available: *Sombre* (contrasted, default) and *Ultra lumineux* (maximum brightness). Switch with the *Backlight Compensation* control (0/1) or `LabtecSetup preset sombre|ultra`.

Install: run `LabtecSetup.exe install` as administrator. Remove: `LabtecSetup.exe uninstall`. Licensed under GPL-2.0-or-later.
