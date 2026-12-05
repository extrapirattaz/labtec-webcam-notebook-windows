# Changelog

## 1.1.0 — 2026-12-04

One double-click install and two cameras.

- **Two cameras** for the same webcam: "Labtec Webcam - Sombre" (the contrasted image of 1.0.0) and "Labtec Webcam - Claire" (everything pushed to the maximum). Each keeps its own settings.
- **Single-file installer** (`LabtecWebcamNotebook-Setup-1.1.0.exe`): double-click, then *Installer*. The camera DLL is embedded in the exe.
- A window opened by double-click offers *Installer* (install), *Réinstaller* (reinstall) or *Désinstaller* (uninstall).
- "Labtec Webcam Notebook" entry in *Settings → Apps*, to uninstall like any other program.
- Uninstalling removes everything: cameras, files, folder, settings, WinUSB (including on other USB ports). The webcam returns to its original state without being unplugged.
- Upgrading from 1.0.0 replaces the old "Labtec Webcam Notebook" camera.
- Removed: preset selection through "backlight compensation" and the `preset` command, replaced by the two cameras.

## 1.0.0 — 2026-12-04

First version.

- Connection through Microsoft's WinUSB driver (no kernel driver, no security feature disabled).
- Vimicro ZC030x + PAS202B initialisation, 640 × 480 JPEG stream.
- Windows 11 virtual camera "Labtec Webcam Notebook", visible to Media Foundation and DirectShow applications.
- Software auto exposure with two presets: dark and ultra bright.
- VideoProcAmp settings: brightness, contrast, gamma, sharpness, anti-flicker, preset.
- Automatic reconnection after unplugging.
- `LabtecSetup.exe` installer (install, uninstall, status, preset) and `zcgrab.exe` diagnostic tool.
