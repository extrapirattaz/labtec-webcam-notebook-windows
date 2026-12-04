# Historique

## 1.1.0 — 2026-12-04

Installation en un double-clic et deux caméras.

- **Deux caméras** pour la même webcam : « Labtec Webcam - Sombre » (rendu contrasté de la 1.0.0) et « Labtec Webcam - Claire » (tout poussé au maximum). Chacune garde ses propres réglages.
- **Installateur en un seul fichier** (`LabtecWebcamNotebook-Setup-1.1.0.exe`) : double-clic, puis *Installer*. La DLL de la caméra est intégrée à l'exe.
- Une fenêtre au double-clic propose *Installer*, *Réinstaller* ou *Désinstaller*.
- Entrée « Labtec Webcam Notebook » dans *Paramètres → Applications*, pour désinstaller comme n'importe quel programme.
- La désinstallation retire tout : caméras, fichiers, dossier, réglages, WinUSB (y compris sur les autres ports USB). La webcam revient à son état d'origine sans avoir à la rebrancher.
- La mise à jour depuis la 1.0.0 remplace l'ancienne caméra « Labtec Webcam Notebook ».
- Retiré : le choix du préréglage par « Compensation de contre-jour » et la commande `preset`, remplacés par les deux caméras.

## 1.0.0 — 2026-12-04

Première version.

- Connexion par le pilote WinUSB de Microsoft (aucun pilote noyau, aucune désactivation de la sécurité).
- Initialisation Vimicro ZC030x + PAS202B, flux JPEG 640 × 480.
- Caméra virtuelle Windows 11 « Labtec Webcam Notebook », visible par les applications Media Foundation et DirectShow.
- Exposition automatique logicielle, deux préréglages : Sombre et Ultra lumineux.
- Réglages VideoProcAmp : luminosité, contraste, gamma, netteté, anti-scintillement, préréglage.
- Reconnexion automatique après débranchement.
- Installateur `LabtecSetup.exe` (install, uninstall, status, preset) et outil de diagnostic `zcgrab.exe`.
