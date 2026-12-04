# Labtec Webcam Notebook pour Windows 11 (64 bits)

Pilote libre pour la webcam **Labtec Webcam Notebook** (USB `046D:08AA`), qui n'a plus de pilote utilisable sur un Windows récent.

Une fois installée, la webcam apparaît dans toutes les applications (OBS, Teams, Zoom, Discord, navigateurs, appli Caméra, VTube Studio…) sous la forme de **deux caméras**, qui filment avec la même webcam :

| Caméra | Image |
|---|---|
| **Labtec Webcam - Sombre** | contrastée, plus sombre, avec un « effet » marqué |
| **Labtec Webcam - Claire** | très lumineuse : tout est poussé au maximum, pour les pièces peu éclairées |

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
2. Dans l'onglet **Releases**, téléchargez **`LabtecWebcamNotebook-Setup-1.1.0.exe`** (un seul fichier).
3. Double-cliquez dessus, acceptez la demande d'autorisation de Windows, puis cliquez sur **Installer**.
4. Dans votre application, choisissez **Labtec Webcam - Sombre** ou **Labtec Webcam - Claire**.

C'est tout. Le programme n'est pas signé par un certificat payant : au premier lancement, Windows SmartScreen peut afficher « Windows a protégé votre ordinateur ». Cliquez alors sur *Informations complémentaires*, puis sur *Exécuter quand même*.

L'installation :
- attache à la webcam le pilote **WinUSB de Microsoft**, déjà présent dans Windows et signé par Microsoft ;
- place les fichiers dans `C:\Program Files\Labtec Webcam Notebook\` ;
- crée les deux caméras virtuelles Windows (API Media Foundation de Windows 11, `MFCreateVirtualCamera`) pour tous les utilisateurs ;
- ajoute « Labtec Webcam Notebook » à la liste *Paramètres → Applications*.

**Mise à jour depuis la 1.0.0** : lancez simplement le nouvel installateur. L'ancienne caméra unique « Labtec Webcam Notebook » est remplacée par les deux nouvelles.

### Désinstallation

Au choix :
- *Paramètres → Applications → Applications installées → Labtec Webcam Notebook → Désinstaller* ;
- ou double-cliquez sur l'installateur, puis sur **Désinstaller**.

Les deux caméras, les fichiers et les réglages sont supprimés, et la webcam revient à son état d'origine, sans pilote vidéo. Rien ne reste sur l'ordinateur.

### En ligne de commande (administrateur)

```powershell
.\LabtecSetup.exe install      # installer ou mettre à jour
.\LabtecSetup.exe uninstall    # tout retirer
.\LabtecSetup.exe status       # état
```

## Les deux caméras

Le capteur de cette webcam est peu sensible. Le pilote règle lui-même l'exposition plusieurs fois par seconde, d'une façon propre à chaque caméra :

| Caméra | Fonctionnement |
|---|---|
| **Labtec Webcam - Sombre** | Exposition visant une image assez sombre ; la régulation intégrée de la puce reste active, ce qui donne le rendu contrasté. |
| **Labtec Webcam - Claire** | Temps de pose long, gain maximal, régulation de la puce coupée. Dans le noir, l'image descend vers 6 images/s. |

Les deux caméras filment avec **la même webcam** : n'en utilisez qu'**une seule à la fois**. Pour changer, désactivez ou fermez la source qui utilise l'une avant d'ouvrir l'autre (dans OBS : masquer ou supprimer la source, puis choisir l'autre caméra).

## Réglages

Exposés par l'interface standard Windows (*VideoProcAmp*), visibles dans OBS (*Configurer la vidéo*) et dans les applications DirectShow / Media Foundation. Chaque caméra garde ses propres réglages d'une session à l'autre.

| Réglage | Plage | Défaut |
|---|---|---|
| Luminosité | 0–255 | 128 |
| Contraste | 0–255 | 128 |
| Gamma | 1–6 | 4 |
| Netteté | 0–3 | 2 |
| Anti-scintillement | 0 = extérieur, 1 = 50 Hz, 2 = 60 Hz | 50 Hz |

La mise au point se fait à la main en tournant la bague de l'objectif.

## Sécurité

- **Aucun pilote noyau** : la connexion USB passe par WinUSB, le pilote générique signé par Microsoft. Secure Boot, l'intégrité de la mémoire (HVCI) et l'antivirus restent actifs.
- **Accès restreint** : le périphérique USB n'est ouvrable que par le système, les administrateurs et le service caméra de Windows (*Frame Server*, compte `LOCAL SERVICE`). Les applications passent par ce service : les paramètres de **confidentialité de la caméra** de Windows s'appliquent normalement.
- Le pilote vidéo (`LabtecVcam.dll`) tourne dans le service caméra de Windows, avec les droits limités de `LOCAL SERVICE`.
- Aucun accès réseau, aucune télémétrie.

## Limites connues

- **Un port USB à la fois** : WinUSB est attaché à la webcam *sur le port où elle est branchée*. Sur un autre port, relancez `LabtecSetup.exe install`.
- **Une seule caméra Labtec à la fois, dans une seule application** : il n'y a qu'une webcam physique. La seconde caméra ouverte reste noire tant que la première filme.
- Les deux caméras restent listées quand la webcam est débranchée (image noire) ; elles reprennent toutes seules au rebranchement.
- L'installation et la désinstallation redémarrent le service caméra de Windows : les applications qui filment perdent l'image un instant.
- Windows 11 requis pour la caméra virtuelle (API `MFCreateVirtualCamera`, build 22000 et plus).

## Diagnostic

`zcgrab.exe`, fourni dans l'archive `.zip` de la release (administrateur, caméras fermées dans les autres applications) :

```powershell
.\zcgrab.exe info                 # descripteurs USB, détection du capteur
.\zcgrab.exe diag                 # détection complète + relecture des registres du capteur
.\zcgrab.exe snap photo.jpg 30    # enregistre la 30e image et mesure les images/s
.\zcgrab.exe ae 1                 # trace l'exposition automatique (0 Sombre, 1 Claire)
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
Caméras virtuelles Windows « Labtec Webcam - Sombre » et « Labtec Webcam - Claire » → toutes les applications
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
- La régulation intégrée de la puce (registre `0x180`, bit `0x40`) réécrit l'exposition du capteur environ 2 secondes après le démarrage. Elle reste active dans la caméra *Sombre* et coupée dans la caméra *Claire*.
- Le gain global du capteur (registre `0x10`, 0–31) éclaircit peu ; le temps de pose est le levier principal.

## Compiler

Prérequis : Visual Studio 2022 (C++ desktop), Windows SDK 10.0.22621 ou plus récent, CMake 3.20+.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Résultat dans `build\bin\` : `LabtecSetup.exe`, qui contient `LabtecVcam.dll` (c'est le seul fichier à distribuer), ainsi que `LabtecVcam.dll` et `zcgrab.exe`. Le runtime C++ est statique : aucun redistribuable à installer.

## Crédits et licence

- Protocole Vimicro ZC030x et séquences du capteur PAS202B : pilote Linux **gspca zc3xx** (Jean-François Moine, Michel Xhaard, Serge A. Suchkov), GPL-2.0-or-later.
- Signification des registres du PAS202B : pilote Linux **gspca sonixb**, GPL-2.0-or-later.
- Structure de la caméra virtuelle Media Foundation : **VCamSample** de Simon Mourier, licence MIT (voir `third_party/VCamSample-LICENSE.txt`).

Ce projet est distribué sous licence **GNU GPL version 2 ou ultérieure** (`GPL-2.0-or-later`), voir [LICENSE](LICENSE).

Logitech et Labtec sont des marques de leurs propriétaires respectifs. Ce projet n'est ni affilié à Logitech ni approuvé par elle.

---

## English summary

Free user-mode driver for the **Labtec Webcam Notebook** (USB `046D:08AA`, Vimicro ZC030x bridge, PAS202B sensor) on 64-bit Windows 11. It binds Microsoft's signed inbox **WinUSB** driver to the camera (no kernel code, no test signing, Secure Boot/HVCI stay on). It then exposes the webcam to every application as two Windows virtual cameras: "Labtec Webcam - Sombre" (contrasted, darker) and "Labtec Webcam - Claire" (maximum brightness). Use one of them at a time.

Install: download `LabtecWebcamNotebook-Setup-1.1.0.exe` from Releases, double-click it, accept the Windows prompt, then click *Installer*. Remove it from *Settings → Apps* like any other program. Licensed under GPL-2.0-or-later.
