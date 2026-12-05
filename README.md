# Labtec Webcam Notebook for Windows 11 (64-bit)

A free driver for the **Labtec Webcam Notebook** webcam (USB `046D:08AA`), which no longer has a usable driver on a recent Windows.

Once installed, the webcam appears in every application (OBS, Teams, Zoom, Discord, browsers, the Camera app, VTube Studio…) as **two cameras** that film with the same webcam:

| Camera | Image |
|---|---|
| **Labtec Webcam - Sombre** ("dark") | contrasted, darker, with a marked "look" |
| **Labtec Webcam - Claire** ("bright") | very bright: everything pushed to the maximum, for poorly lit rooms |

- No 32-bit driver.
- No need to disable the antivirus, Secure Boot, memory integrity or driver signature enforcement.
- No code runs in the kernel.

> **For this webcam only.** The program binds only to the hardware `USB\VID_046D&PID_08AA&MI_00`. Other Logitech/Labtec webcams, even with the same chip, are not supported.

The installer window and the camera names are in French.

## Status

Current version: **1.1.0**, tested on real hardware (install, uninstall, reinstall without unplugging the webcam). History: [CHANGELOG.md](CHANGELOG.md).

## Supported hardware

| | |
|---|---|
| Model | Labtec Webcam Notebook (label `V-UAM36`) |
| USB ID | `046D:08AA` (Logitech / Labtec) |
| USB chip | Vimicro ZC030x, USB 1.1 (12 Mb/s) |
| Sensor | PixArt PAS202B (detected automatically) |
| Image | 640 × 480, JPEG converted to NV12 |
| Built-in microphone | handled by Windows as is (standard USB audio) |

## Installation

1. Plug in the webcam.
2. From the **Releases** tab, download **`LabtecWebcamNotebook-Setup-1.1.0.exe`** (a single file).
3. Double-click it, accept the Windows permission prompt, then click **Installer** (install).
4. In your application, choose **Labtec Webcam - Sombre** or **Labtec Webcam - Claire**.

That's all. The program is not signed with a paid certificate: on first launch, Windows SmartScreen may show "Windows protected your PC". Click *More info*, then *Run anyway*.

The installer:
- binds **Microsoft's WinUSB** driver, already part of Windows and signed by Microsoft, to the webcam;
- copies the files to `C:\Program Files\Labtec Webcam Notebook\`;
- creates the two Windows virtual cameras (Windows 11 Media Foundation API, `MFCreateVirtualCamera`) for all users;
- adds "Labtec Webcam Notebook" to *Settings → Apps*.

**Upgrading from 1.0.0**: just run the new installer. The old single camera "Labtec Webcam Notebook" is replaced by the two new ones.

### Uninstall

Either:
- *Settings → Apps → Installed apps → Labtec Webcam Notebook → Uninstall*;
- or double-click the installer, then click **Désinstaller** (uninstall).

Both cameras, the files and the settings are removed, and the webcam returns to its original state, without a video driver. Nothing is left on the computer.

### Command line (administrator)

```powershell
.\LabtecSetup.exe install      # install or update
.\LabtecSetup.exe uninstall    # remove everything
.\LabtecSetup.exe status       # state
```

## The two cameras

This webcam's sensor is not very sensitive. The driver adjusts the exposure itself several times per second, differently for each camera:

| Camera | How it works |
|---|---|
| **Labtec Webcam - Sombre** | Exposure aims for a fairly dark image; the chip's built-in regulation stays on, which gives the contrasted look. |
| **Labtec Webcam - Claire** | Long exposure time, maximum gain, chip regulation off. In the dark, the frame rate drops to about 6 fps. |

Both cameras film with **the same webcam**: use **only one at a time**. To switch, disable or close the source using one before opening the other (in OBS: hide or remove the source, then choose the other camera).

## Settings

Exposed through the standard Windows interface (*VideoProcAmp*), visible in OBS (*Configure Video*) and in DirectShow / Media Foundation applications. Each camera keeps its own settings between sessions.

| Setting | Range | Default |
|---|---|---|
| Brightness | 0–255 | 128 |
| Contrast | 0–255 | 128 |
| Gamma | 1–6 | 4 |
| Sharpness | 0–3 | 2 |
| Anti-flicker | 0 = outdoor, 1 = 50 Hz, 2 = 60 Hz | 50 Hz |

Focus is set by hand by turning the lens ring.

## Security

- **No kernel driver**: the USB connection goes through WinUSB, the generic driver signed by Microsoft. Secure Boot, memory integrity (HVCI) and the antivirus stay on.
- **Restricted access**: the USB device can only be opened by the system, administrators and the Windows camera service (*Frame Server*, `LOCAL SERVICE` account). Applications go through that service, so the Windows **camera privacy** settings apply as usual.
- The video driver (`LabtecVcam.dll`) runs inside the Windows camera service, with the limited rights of `LOCAL SERVICE`.
- No network access, no telemetry.

## Known limits

- **One USB port at a time**: WinUSB is bound to the webcam *on the port it is plugged into*. On another port, run `LabtecSetup.exe install` again.
- **One Labtec camera at a time, in one application**: there is only one physical webcam. The second camera opened stays black while the first one is filming.
- Both cameras remain listed when the webcam is unplugged (black image); they resume on their own when it is plugged back in.
- Installing and uninstalling restart the Windows camera service: applications that are filming lose the image for a moment.
- Windows 11 is required for the virtual camera (`MFCreateVirtualCamera` API, build 22000 or later).

## Diagnostics

`zcgrab.exe`, shipped in the release `.zip` (run as administrator, with the cameras closed in other applications):

```powershell
.\zcgrab.exe info                 # USB descriptors, sensor detection
.\zcgrab.exe diag                 # full detection + read-back of the sensor registers
.\zcgrab.exe snap photo.jpg 30    # saves the 30th frame and measures fps
.\zcgrab.exe ae 1                 # traces auto exposure (0 Sombre, 1 Claire)
```

## How it works

```
USB webcam 046D:08AA
   │  isochronous + vendor control requests
WinUSB (Microsoft driver included in Windows)
   │
LabtecVcam.dll, loaded by the Windows camera service (Frame Server)
   ├─ Vimicro ZC030x + PAS202B initialisation (sequences from the Linux gspca/zc3xx driver)
   ├─ JPEG frame assembly, JPEG header added
   ├─ software auto exposure (exposure time, gain)
   ├─ WIC decoding → NV12 640×480 at 30 fps
   └─ VideoProcAmp settings (IKsControl)
   │
Windows virtual cameras "Labtec Webcam - Sombre" and "Labtec Webcam - Claire" → all applications
```

| File | Role |
|---|---|
| `src/common/zcdev.*` | USB dialogue with the webcam (registers, sensor i2c, isochronous stream, exposure) |
| `src/common/pas202b_tables.h` | ZC030x + PAS202B register sequences |
| `src/common/zc_jpeg.h` | JPEG header added to the chip's frames |
| `src/common/zcdiag.cpp` | sensor diagnostics |
| `src/vcam/` | Media Foundation source of the virtual camera (`LabtecVcam.dll`) |
| `src/zcbind/` | `LabtecSetup.exe` installer (WinUSB, virtual camera, preset) |
| `src/zcgrab/` | `zcgrab.exe` diagnostic tool |

### Measurements made on the hardware

- Sensor frame time (registers `0x04/0x05`): stable up to 1300; from about 1600 the chip stops sending frames.
- The chip's built-in regulation (register `0x180`, bit `0x40`) rewrites the sensor exposure about 2 seconds after start. It stays on in the *Sombre* camera and off in the *Claire* camera.
- The sensor's global gain (register `0x10`, 0–31) brightens little; exposure time is the main lever.

## Building

Requirements: Visual Studio 2022 (C++ desktop), Windows SDK 10.0.22621 or later, CMake 3.20+.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output in `build\bin\`: `LabtecSetup.exe`, which contains `LabtecVcam.dll` (it is the only file to distribute), plus `LabtecVcam.dll` and `zcgrab.exe`. The C++ runtime is statically linked: no redistributable to install.

## Credits and licence

- Vimicro ZC030x protocol and PAS202B sensor sequences: Linux driver **gspca zc3xx** (Jean-François Moine, Michel Xhaard, Serge A. Suchkov), GPL-2.0-or-later.
- Meaning of the PAS202B registers: Linux driver **gspca sonixb**, GPL-2.0-or-later.
- Structure of the Media Foundation virtual camera: **VCamSample** by Simon Mourier, MIT licence (see `third_party/VCamSample-LICENSE.txt`).

This project is distributed under the **GNU General Public License version 2 or later** (`GPL-2.0-or-later`), see [LICENSE](LICENSE).

Logitech and Labtec are trademarks of their respective owners. This project is neither affiliated with nor endorsed by Logitech.
