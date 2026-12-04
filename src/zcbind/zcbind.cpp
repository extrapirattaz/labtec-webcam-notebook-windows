// SPDX-License-Identifier: GPL-2.0-or-later
// LabtecSetup: installs the Labtec Webcam Notebook support on Windows 11.
//  1. attaches the Microsoft inbox WinUSB driver (winusb.inf, signed by Microsoft) to the camera's video
//     interface: no custom kernel code, no test signing, Secure Boot and HVCI stay on;
//  2. copies LabtecVcam.dll to Program Files, registers it and creates a Windows virtual camera with it.
//
//   LabtecSetup install [--dev]  everything (admin). --dev also lets the logged-in user open the USB device.
//   LabtecSetup uninstall        removes the virtual camera, the COM class and the WinUSB binding
//   LabtecSetup status
//   LabtecSetup preset sombre|ultra   image preset (contrasted look / ultra bright)
#include <windows.h>
#include <mfapi.h>
#include <mfvirtualcamera.h>
#include <newdev.h>
#include <setupapi.h>
#include <shlobj.h>

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "newdev.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfsensorgroup.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

namespace {

const wchar_t kHwId[] = L"USB\\VID_046D&PID_08AA&MI_00";
const wchar_t kIfaceGuid[] = L"{A02D9791-6A55-441E-8842-450B7301B625}\0";  // REG_MULTI_SZ
const wchar_t kUsbDeviceClass[] = L"{88BAE032-5A81-49F0-BC3D-A4FF138216D6}";
// SYSTEM, Administrators and LOCAL SERVICE (the Windows Camera Frame Server account). Ordinary apps go
// through Frame Server, so Windows camera privacy settings keep applying.
const wchar_t kSddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)";
const wchar_t kSddlDev[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)(A;;GRGW;;;IU)";

std::wstring Prop(HDEVINFO set, SP_DEVINFO_DATA* d, DWORD prop) {
    wchar_t buf[2048] = {};
    if (!SetupDiGetDeviceRegistryPropertyW(set, d, prop, nullptr, reinterpret_cast<BYTE*>(buf), sizeof(buf) - 4, nullptr))
        return L"";
    return buf;  // first string of a multi-sz
}

bool IsCamera(HDEVINFO set, SP_DEVINFO_DATA* d) {
    wchar_t buf[2048] = {};
    if (!SetupDiGetDeviceRegistryPropertyW(set, d, SPDRP_HARDWAREID, nullptr, reinterpret_cast<BYTE*>(buf), sizeof(buf) - 4, nullptr))
        return false;
    for (const wchar_t* p = buf; *p; p += wcslen(p) + 1)
        if (_wcsicmp(p, kHwId) == 0) return true;
    return false;
}

int Fail(const char* what) {
    std::printf("ERREUR : %s (code %lu)\n", what, GetLastError());
    return 1;
}

int Install(HDEVINFO set, SP_DEVINFO_DATA* d, bool dev) {
    // 1. Interface GUID read by WinUSB at start-up (same mechanism as Microsoft OS descriptors).
    HKEY k = SetupDiCreateDevRegKeyW(set, d, DICS_FLAG_GLOBAL, 0, DIREG_DEV, nullptr, nullptr);
    if (k == INVALID_HANDLE_VALUE) return Fail("ouverture de la cle du peripherique");
    LSTATUS st = RegSetValueExW(k, L"DeviceInterfaceGUIDs", 0, REG_MULTI_SZ, reinterpret_cast<const BYTE*>(kIfaceGuid),
                                sizeof(kIfaceGuid));
    RegCloseKey(k);
    if (st != ERROR_SUCCESS) return SetLastError(st), Fail("ecriture de DeviceInterfaceGUIDs");

    // 2. Restrictive access rights on the device object.
    const wchar_t* sddl = dev ? kSddlDev : kSddl;
    if (!SetupDiSetDeviceRegistryPropertyW(set, d, SPDRP_SECURITY_SDS, reinterpret_cast<const BYTE*>(sddl),
                                           static_cast<DWORD>((wcslen(sddl) + 1) * sizeof(wchar_t))))
        return Fail("droits d'acces");

    // 3. Pick "WinUsb Device" from the inbox winusb.inf, as Device Manager does with "Have disk / pick from list".
    SetupDiSetDeviceRegistryPropertyW(set, d, SPDRP_CLASSGUID, reinterpret_cast<const BYTE*>(kUsbDeviceClass),
                                      sizeof(kUsbDeviceClass));
    SP_DEVINSTALL_PARAMS_W ip{sizeof(ip)};
    if (!SetupDiGetDeviceInstallParamsW(set, d, &ip)) return Fail("parametres d'installation");
    wchar_t win[MAX_PATH];
    GetWindowsDirectoryW(win, MAX_PATH);
    swprintf_s(ip.DriverPath, L"%s\\INF\\winusb.inf", win);
    ip.Flags |= DI_ENUMSINGLEINF;
    ip.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if (!SetupDiSetDeviceInstallParamsW(set, d, &ip)) return Fail("parametres d'installation");
    if (!SetupDiBuildDriverInfoList(set, d, SPDIT_CLASSDRIVER)) return Fail("lecture de winusb.inf");

    SP_DRVINFO_DATA_W drv{sizeof(drv)};
    bool found = false;
    for (DWORD i = 0; SetupDiEnumDriverInfoW(set, d, SPDIT_CLASSDRIVER, i, &drv); i++) {
        DWORD need = 0;
        SetupDiGetDriverInfoDetailW(set, d, &drv, nullptr, 0, &need);
        std::vector<BYTE> b(need);
        auto* det = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W*>(b.data());
        det->cbSize = sizeof(*det);
        if (SetupDiGetDriverInfoDetailW(set, d, &drv, det, need, nullptr) && _wcsicmp(det->HardwareID, L"USB\\MS_COMP_WINUSB") == 0) {
            found = true;
            break;
        }
    }
    if (!found) return Fail("modele \"WinUsb Device\" absent de winusb.inf");
    if (!SetupDiSetSelectedDriverW(set, d, &drv)) return Fail("selection du pilote");
    BOOL reboot = FALSE;
    if (!DiInstallDevice(nullptr, set, d, &drv, DIIRFLAG_FORCE_INF, &reboot)) return Fail("installation de WinUSB");
    std::printf("OK : WinUSB (Microsoft) attache a la webcam%s.\n", reboot ? " - redemarrage requis" : "");
    return 0;
}

// ---- virtual camera ----

const wchar_t kVcamClsid[] = L"{DB6A484C-8D6F-46C5-B183-E7DC3D07EE62}";
const wchar_t kVcamName[] = L"Labtec Webcam Notebook";

std::filesystem::path InstallDir() {
    PWSTR pf = nullptr;
    SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf);
    std::filesystem::path p = std::filesystem::path(pf) / L"Labtec Webcam Notebook";
    CoTaskMemFree(pf);
    return p;
}

HRESULT CallDll(const std::filesystem::path& dll, const char* fn) {
    HMODULE m = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) return HRESULT_FROM_WIN32(GetLastError());
    auto f = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(m, fn));
    HRESULT hr = f ? f() : E_NOINTERFACE;
    FreeLibrary(m);
    return hr;
}

HRESULT OpenVcam(IMFVirtualCamera** vc) {
    return MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System,
                                 MFVirtualCameraAccess_AllUsers, kVcamName, kVcamClsid, nullptr, 0, vc);
}

// The Camera Frame Server keeps LabtecVcam.dll loaded; stop it so an update can replace the file.
// Windows restarts it on demand the next time an app opens a camera.
void StopFrameServer() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return;
    SC_HANDLE svc = OpenServiceW(scm, L"FrameServer", SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (svc) {
        SERVICE_STATUS ss{};
        if (ControlService(svc, SERVICE_CONTROL_STOP, &ss) || GetLastError() == ERROR_SERVICE_NOT_ACTIVE) {
            for (int i = 0; i < 50 && QueryServiceStatus(svc, &ss) && ss.dwCurrentState != SERVICE_STOPPED; i++) Sleep(200);
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
}

int InstallVcam() {
    const auto dir = InstallDir();
    StopFrameServer();
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const auto src = std::filesystem::path(self).parent_path();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    for (const wchar_t* f : {L"LabtecVcam.dll", L"LabtecSetup.exe", L"zcgrab.exe"}) {
        ec.clear();
        if (!std::filesystem::exists(src / f) || std::filesystem::equivalent(src, dir, ec)) continue;
        std::filesystem::copy_file(src / f, dir / f, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            // Still loaded by a camera app: a loaded file can be renamed, the old copy goes at next reboot.
            const auto old = dir / (std::wstring(f) + L"." + std::to_wstring(GetTickCount64()) + L".old");
            if (MoveFileExW((dir / f).c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                MoveFileExW(old.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
                ec.clear();
                std::filesystem::copy_file(src / f, dir / f, std::filesystem::copy_options::overwrite_existing, ec);
            }
        }
        if (ec) return std::printf("ERREUR : copie de %ls (%s)\n", f, ec.message().c_str()), 1;
    }
    StopFrameServer();  // apps reopening the camera load the new DLL
    HRESULT hr = CallDll(dir / L"LabtecVcam.dll", "DllRegisterServer");
    if (FAILED(hr)) return std::printf("ERREUR : enregistrement de LabtecVcam.dll (0x%08lx)\n", hr), 1;
    IMFVirtualCamera* vc = nullptr;
    hr = OpenVcam(&vc);
    if (SUCCEEDED(hr)) hr = vc->Start(nullptr);
    if (vc) vc->Release();
    if (FAILED(hr)) return std::printf("ERREUR : creation de la camera virtuelle (0x%08lx)\n", hr), 1;
    std::printf("OK : camera \"%ls\" disponible pour toutes les applications.\n", kVcamName);
    return 0;
}

int UninstallVcam() {
    IMFVirtualCamera* vc = nullptr;
    HRESULT hr = OpenVcam(&vc);
    if (SUCCEEDED(hr)) hr = vc->Remove();
    if (vc) vc->Release();
    std::printf("Camera virtuelle : %s\n", SUCCEEDED(hr) ? "supprimee" : "absente ou deja supprimee");
    CallDll(InstallDir() / L"LabtecVcam.dll", "DllUnregisterServer");
    return 0;
}

int UnbindWinUsb(HDEVINFO set, SP_DEVINFO_DATA* d) {
    BOOL reboot = FALSE;
    if (!DiUninstallDevice(nullptr, set, d, 0, &reboot)) return Fail("retrait du pilote WinUSB");
    std::printf("OK : pilote WinUSB retire de la webcam.\n");
    return 0;
}

}  // namespace

// Image preset, read by LabtecVcam.dll from the registry of the Frame Server account (LOCAL SERVICE)
// the next time an app opens the camera.
int SetPreset(const wchar_t* name) {
    const DWORD v = _wcsicmp(name, L"sombre") == 0 ? 0 : _wcsicmp(name, L"ultra") == 0 ? 1 : 2;
    if (v > 1) return std::printf("usage : LabtecSetup preset sombre | ultra\n"), 2;
    HKEY k;
    LSTATUS st = RegCreateKeyExW(HKEY_USERS, L"S-1-5-19\\Software\\LabtecWebcamNotebook", 0, nullptr, 0, KEY_SET_VALUE,
                                 nullptr, &k, nullptr);
    if (st == ERROR_SUCCESS) {
        st = RegSetValueExW(k, L"Preset", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
        RegCloseKey(k);
    }
    if (st != ERROR_SUCCESS) return SetLastError(st), Fail("ecriture du preset");
    std::printf("OK : preset %ls, applique a la prochaine ouverture de la camera.\n", v ? L"Ultra lumineux" : L"Sombre");
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    const std::wstring cmd = argc > 1 ? argv[1] : L"status";
    const bool dev = argc > 2 && wcscmp(argv[2], L"--dev") == 0;
    if (cmd == L"preset" && argc > 2) return SetPreset(argv[2]);
    if (cmd != L"install" && cmd != L"uninstall" && cmd != L"status")
        return std::printf("usage : LabtecSetup install [--dev] | uninstall | status | preset sombre|ultra\n"), 2;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);
    int rc = 0;
    if (cmd == L"uninstall") rc |= UninstallVcam();

    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return Fail("enumeration USB");
    int n = 0;
    SP_DEVINFO_DATA d{sizeof(d)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &d); i++) {
        if (!IsCamera(set, &d)) continue;
        n++;
        std::wstring svc = Prop(set, &d, SPDRP_SERVICE);
        std::printf("Webcam Labtec trouvee, pilote actuel : %ls\n", svc.empty() ? L"(aucun)" : svc.c_str());
        if (cmd == L"install" && _wcsicmp(svc.c_str(), L"WINUSB") != 0) rc |= Install(set, &d, dev);
        if (cmd == L"uninstall" && _wcsicmp(svc.c_str(), L"WINUSB") == 0) rc |= UnbindWinUsb(set, &d);
    }
    SetupDiDestroyDeviceInfoList(set);
    if (!n) std::printf("Webcam Labtec 046d:08aa non branchee.\n");
    if (cmd == L"install") rc |= (n ? 0 : 1) | InstallVcam();
    MFShutdown();
    return rc;
}
