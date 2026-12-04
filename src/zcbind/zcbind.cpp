// SPDX-License-Identifier: GPL-2.0-or-later
// LabtecSetup: installs the Labtec Webcam Notebook support on Windows 11.
//  1. attaches the Microsoft inbox WinUSB driver (winusb.inf, signed by Microsoft) to the camera's video
//     interface: no custom kernel code, no test signing, Secure Boot and HVCI stay on;
//  2. writes LabtecVcam.dll (embedded in this program) to Program Files, registers it and creates two
//     Windows virtual cameras for the same webcam: "Labtec Webcam - Sombre" and "Labtec Webcam - Claire";
//  3. adds an entry to Settings > Apps so it can be removed like any program.
//
//   (double-click)               simple window: install, reinstall or uninstall
//   LabtecSetup install [--dev]  admin; --dev also lets the logged-in user open the USB device
//   LabtecSetup uninstall        removes the cameras, the files, the settings and the WinUSB binding
//   LabtecSetup status
//   --gui                        with install/uninstall: windows instead of console text
#include <windows.h>
#include <cfgmgr32.h>
#include <commctrl.h>
#include <mfapi.h>
#include <mfvirtualcamera.h>
#include <newdev.h>
#include <setupapi.h>
#include <shlobj.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "newdev.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfsensorgroup.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "cfgmgr32.lib")
// Task dialogs need version 6 of the common controls.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

namespace fs = std::filesystem;

const wchar_t kVersion[] = L"" LABTEC_VERSION;
const wchar_t kTitle[] = L"Labtec Webcam Notebook";

const wchar_t kHwId[] = L"USB\\VID_046D&PID_08AA&MI_00";
const wchar_t kIfaceGuid[] = L"{A02D9791-6A55-441E-8842-450B7301B625}\0";  // REG_MULTI_SZ
const wchar_t kUsbDeviceClass[] = L"{88BAE032-5A81-49F0-BC3D-A4FF138216D6}";
// SYSTEM, Administrators and LOCAL SERVICE (the Windows Camera Frame Server account). Ordinary apps go
// through Frame Server, so Windows camera privacy settings keep applying.
const wchar_t kSddl[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)";
const wchar_t kSddlDev[] = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;LS)(A;;GRGW;;;IU)";

struct Camera {
    const wchar_t* name;
    const wchar_t* clsid;  // must match kCameras in src/vcam/vcam.cpp
};
const Camera kCameras[] = {
    {L"Labtec Webcam - Sombre", L"{DB6A484C-8D6F-46C5-B183-E7DC3D07EE62}"},
    {L"Labtec Webcam - Claire", L"{DB713261-0B71-4BD3-80E8-155DB435AB90}"},
};
const Camera kOldCamera = {L"Labtec Webcam Notebook", L"{DB6A484C-8D6F-46C5-B183-E7DC3D07EE62}"};  // version 1.0.0

const wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LabtecWebcamNotebook";
const wchar_t kSettingsKey[] = L"S-1-5-19\\Software\\LabtecWebcamNotebook";  // HKEY_USERS, LOCAL SERVICE account
constexpr int kDllResource = 1;                                              // RCDATA in setup.rc

std::string g_log;               // everything printed, shown in the window when something fails
bool g_noWebcam = false;         // install ran without the webcam plugged in
bool g_rebootPending = false;    // a file in use will only be deleted at the next restart

void Say(const char* fmt, ...) {
    char buf[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof(buf), fmt, a);
    va_end(a);
    std::fputs(buf, stdout);
    g_log += buf;
}

int Fail(const char* what) {
    const DWORD e = GetLastError();
    Say("ERREUR : %s (code %lu)\n", what, e);
    return 1;
}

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

// ---- WinUSB ----

int BindWinUsb(HDEVINFO set, SP_DEVINFO_DATA* d, bool dev) {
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
    Say("OK : WinUSB (Microsoft) attache a la webcam%s.\n", reboot ? " - redemarrage requis" : "");
    return 0;
}

// "Scan for hardware changes", as in Device Manager: once its driver is removed, the webcam only shows up
// again after a rescan or a replug.
void RescanDevices() {
    DEVINST root;
    if (CM_Locate_DevNodeW(&root, nullptr, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
        CM_Reenumerate_DevNode(root, CM_REENUMERATE_SYNCHRONOUS);
}

int UnbindWinUsb(HDEVINFO set, SP_DEVINFO_DATA* d) {
    BOOL reboot = FALSE;
    if (!DiUninstallDevice(nullptr, set, d, 0, &reboot)) return Fail("retrait du pilote WinUSB");
    Say("OK : pilote WinUSB retire de la webcam.\n");
    return 0;
}

// ---- files ----

fs::path InstallDir() {
    PWSTR pf = nullptr;
    SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &pf);
    fs::path p = fs::path(pf) / L"Labtec Webcam Notebook";
    CoTaskMemFree(pf);
    return p;
}

bool IsInstalled() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        RegCloseKey(k);
        return true;
    }
    std::error_code ec;
    return fs::exists(InstallDir() / L"LabtecVcam.dll", ec);  // version 1.0.0 had no Settings entry
}

void DeleteOrSchedule(const fs::path& p) {
    if (DeleteFileW(p.c_str())) return;
    MoveFileExW(p.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    g_rebootPending = true;
}

// A file still loaded by a camera app cannot be overwritten, but it can be renamed: the old copy is
// then deleted at the next restart.
bool PutFile(const fs::path& dst, const std::function<bool()>& write) {
    if (write()) return true;
    const fs::path old = dst.wstring() + L"." + std::to_wstring(GetTickCount64()) + L".old";
    if (!MoveFileExW(dst.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
    DeleteOrSchedule(old);
    return write();
}

bool WriteEmbeddedDll(const fs::path& dst) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(kDllResource), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    const void* data = g ? LockResource(g) : nullptr;
    const DWORD size = r ? SizeofResource(nullptr, r) : 0;
    if (!data || !size) return false;
    HANDLE f = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD done = 0;
    const bool ok = WriteFile(f, data, size, &done, nullptr) && done == size;
    CloseHandle(f);
    return ok;
}

bool CopyTo(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

DWORD FolderSizeKb(const fs::path& dir) {
    std::error_code ec;
    uintmax_t total = 0;
    for (const auto& e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file(ec)) total += e.file_size(ec);
    return static_cast<DWORD>(total / 1024);
}

// ---- virtual cameras ----

HRESULT CallDll(const fs::path& dll, const char* fn) {
    HMODULE m = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) return HRESULT_FROM_WIN32(GetLastError());
    auto f = reinterpret_cast<HRESULT(STDAPICALLTYPE*)()>(GetProcAddress(m, fn));
    HRESULT hr = f ? f() : E_NOINTERFACE;
    FreeLibrary(m);
    return hr;
}

HRESULT OpenVcam(const Camera& c, IMFVirtualCamera** vc) {
    return MFCreateVirtualCamera(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_System,
                                 MFVirtualCameraAccess_AllUsers, c.name, c.clsid, nullptr, 0, vc);
}

bool RemoveVcam(const Camera& c) {
    IMFVirtualCamera* vc = nullptr;
    HRESULT hr = OpenVcam(c, &vc);
    if (SUCCEEDED(hr)) hr = vc->Remove();
    if (vc) vc->Release();
    return SUCCEEDED(hr);
}

// The Camera Frame Server keeps LabtecVcam.dll loaded; stop it so the file can be replaced or deleted.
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

void RegisterUninstall(const fs::path& dir) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return;
    const std::wstring exe = (dir / L"LabtecSetup.exe").wstring();
    const std::pair<const wchar_t*, std::wstring> strings[] = {
        {L"DisplayName", L"Labtec Webcam Notebook (caméras Sombre et Claire)"},
        {L"DisplayVersion", kVersion},
        {L"DisplayIcon", exe},
        {L"InstallLocation", dir.wstring()},
        {L"UninstallString", L"\"" + exe + L"\" uninstall --gui"},
        {L"QuietUninstallString", L"\"" + exe + L"\" uninstall"},
        {L"URLInfoAbout", L"https://github.com/extrapirattaz/labtec-webcam-notebook-windows"},
    };
    for (const auto& [name, v] : strings)
        RegSetValueExW(k, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()), static_cast<DWORD>((v.size() + 1) * 2));
    const std::pair<const wchar_t*, DWORD> dwords[] = {{L"NoModify", 1}, {L"NoRepair", 1}, {L"EstimatedSize", FolderSizeKb(dir)}};
    for (const auto& [name, v] : dwords) RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
    RegCloseKey(k);
}

int InstallFiles() {
    const fs::path dir = InstallDir();
    RemoveVcam(kOldCamera);  // the single camera of version 1.0.0, replaced by the two below
    StopFrameServer();
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path exe = self, src = exe.parent_path();
    std::error_code ec;
    fs::create_directories(dir, ec);
    const bool fromInstallDir = fs::equivalent(src, dir, ec);

    if (!PutFile(dir / L"LabtecVcam.dll", [&] { return WriteEmbeddedDll(dir / L"LabtecVcam.dll"); }))
        return Say("ERREUR : ecriture de LabtecVcam.dll\n"), 1;
    if (!fromInstallDir) {
        if (!PutFile(dir / L"LabtecSetup.exe", [&] { return CopyTo(exe, dir / L"LabtecSetup.exe"); }))
            return Say("ERREUR : copie de LabtecSetup.exe\n"), 1;
        if (fs::exists(src / L"zcgrab.exe", ec))  // diagnostic tool, shipped in the zip only
            PutFile(dir / L"zcgrab.exe", [&] { return CopyTo(src / L"zcgrab.exe", dir / L"zcgrab.exe"); });
    }
    StopFrameServer();  // apps reopening a camera load the new DLL

    HRESULT hr = CallDll(dir / L"LabtecVcam.dll", "DllRegisterServer");
    if (FAILED(hr)) return Say("ERREUR : enregistrement de LabtecVcam.dll (0x%08lx)\n", hr), 1;
    for (const auto& c : kCameras) {
        IMFVirtualCamera* vc = nullptr;
        hr = OpenVcam(c, &vc);
        if (SUCCEEDED(hr)) hr = vc->Start(nullptr);
        if (vc) vc->Release();
        if (FAILED(hr)) return Say("ERREUR : creation de la camera \"%ls\" (0x%08lx)\n", c.name, hr), 1;
        Say("OK : camera \"%ls\" disponible pour toutes les applications.\n", c.name);
    }
    RegisterUninstall(dir);
    return 0;
}

// A running program cannot delete itself. A hidden command prompt deletes it, then the empty folder, as
// soon as it has exited (it retries for up to 10 minutes, the time the last window stays open).
// Not MOVEFILE_DELAY_UNTIL_REBOOT: a reinstall before the restart would lose its files.
void DeleteAfterExit(const fs::path& exe, const fs::path& dir) {
    const std::wstring e = exe.wstring(), d = dir.wstring();
    std::wstring cmd = L"cmd.exe /d /s /c \"for /l %i in (1,1,600) do (del /f /q \"" + e + L"\" 2>nul & if not exist \"" + e +
                       L"\" (rd \"" + d + L"\" & exit) & ping -n 2 127.0.0.1 >nul)\"";
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);  // the prompt must not sit in the folder it deletes
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return;
    }
    DeleteOrSchedule(exe);
    MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
}

int UninstallFiles() {
    for (const auto& c : kCameras) Say("Camera \"%ls\" : %s\n", c.name, RemoveVcam(c) ? "supprimee" : "absente");
    RemoveVcam(kOldCamera);
    for (const auto& c : kCameras) RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(L"Software\\Classes\\CLSID\\") + c.clsid).c_str());
    StopFrameServer();
    const fs::path dir = InstallDir();
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::error_code ec;
    if (fs::exists(dir, ec)) {
        bool selfInside = false;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (!e.is_regular_file(ec)) continue;
            if (fs::equivalent(e.path(), self, ec)) selfInside = true;
            else DeleteOrSchedule(e.path());
        }
        if (selfInside) DeleteAfterExit(self, dir);
        else if (!RemoveDirectoryW(dir.c_str())) MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        Say("Fichiers : %s\n", g_rebootPending ? "certains supprimes au prochain redemarrage" : "supprimes");
    }
    RegDeleteTreeW(HKEY_USERS, kSettingsKey);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
    return 0;
}

int Run(const std::wstring& cmd, bool dev) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);
    const bool install = cmd == L"install", uninstall = cmd == L"uninstall";
    int rc = 0;
    if (uninstall) rc |= UninstallFiles();
    if (install) RescanDevices();
    if (cmd == L"status") Say("Installe : %s\n", IsInstalled() ? "oui" : "non");

    // Uninstall also cleans the webcam's entries left on other USB ports.
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | (uninstall ? 0 : DIGCF_PRESENT));
    int n = 0;
    if (set == INVALID_HANDLE_VALUE) {
        rc |= Fail("enumeration USB");
    } else {
        SP_DEVINFO_DATA d{sizeof(d)};
        for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &d); i++) {
            if (!IsCamera(set, &d)) continue;
            n++;
            const std::wstring svc = Prop(set, &d, SPDRP_SERVICE);
            Say("Webcam Labtec trouvee, pilote actuel : %ls\n", svc.empty() ? L"(aucun)" : svc.c_str());
            const bool winusb = _wcsicmp(svc.c_str(), L"WINUSB") == 0;
            if (install && !winusb) rc |= BindWinUsb(set, &d, dev);
            if (uninstall && winusb) rc |= UnbindWinUsb(set, &d);
        }
        SetupDiDestroyDeviceInfoList(set);
        if (uninstall) RescanDevices();  // the webcam comes back as it was before installing: no video driver
    }
    if (!n && !uninstall) Say("Webcam Labtec 046d:08aa non branchee.\n");
    if (install) {
        g_noWebcam = n == 0;
        rc |= (n ? 0 : 1) | InstallFiles();
    }
    MFShutdown();
    CoUninitialize();
    return rc;
}

// ---- windows shown on double-click ----

constexpr int kInstallButton = 100, kUninstallButton = 101;
const wchar_t kCamerasText[] =
    L"• Labtec Webcam - Sombre : image contrastée, plus sombre\n"
    L"• Labtec Webcam - Claire : image très lumineuse, pour les pièces peu éclairées";

int Ask(PCWSTR icon, const wchar_t* instruction, const std::wstring& content, const TASKDIALOG_BUTTON* buttons, UINT count) {
    TASKDIALOGCONFIG c{sizeof(c)};
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION;
    c.pszWindowTitle = kTitle;
    c.pszMainIcon = icon;
    c.pszMainInstruction = instruction;
    c.pszContent = content.c_str();
    c.pButtons = buttons;
    c.cButtons = count;
    c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    int pressed = IDCANCEL;
    TaskDialogIndirect(&c, &pressed, nullptr, nullptr);
    return pressed;
}

void Tell(PCWSTR icon, const wchar_t* instruction, const std::wstring& content, bool withLog = false) {
    std::wstring log(g_log.size(), L' ');
    log.resize(MultiByteToWideChar(CP_ACP, 0, g_log.data(), static_cast<int>(g_log.size()), log.data(), static_cast<int>(log.size())));
    TASKDIALOGCONFIG c{sizeof(c)};
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_EXPAND_FOOTER_AREA;
    c.pszWindowTitle = kTitle;
    c.pszMainIcon = icon;
    c.pszMainInstruction = instruction;
    c.pszContent = content.c_str();
    c.dwCommonButtons = TDCBF_OK_BUTTON;
    if (withLog) {
        c.pszExpandedInformation = log.c_str();
        c.pszCollapsedControlText = L"Afficher le détail";
        c.pszExpandedControlText = L"Masquer le détail";
    }
    TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
}

struct Job {
    std::wstring cmd;
    std::thread worker;
    std::atomic<bool> done{false};
    int rc = 0;
};

HRESULT CALLBACK ProgressProc(HWND w, UINT msg, WPARAM, LPARAM, LONG_PTR ref) {
    auto* job = reinterpret_cast<Job*>(ref);
    switch (msg) {
        case TDN_CREATED:
            SendMessageW(w, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
            SendMessageW(w, TDM_ENABLE_BUTTON, IDCANCEL, FALSE);
            job->worker = std::thread([job] {
                job->rc = Run(job->cmd, false);
                job->done = true;
            });
            break;
        case TDN_TIMER:
            if (job->done) {
                SendMessageW(w, TDM_ENABLE_BUTTON, IDCANCEL, TRUE);
                SendMessageW(w, TDM_CLICK_BUTTON, IDCANCEL, 0);
            }
            break;
        case TDN_BUTTON_CLICKED:
            return job->done ? S_OK : S_FALSE;  // the work must not be cut halfway
    }
    return S_OK;
}

int RunWithProgress(const wchar_t* cmd, const wchar_t* instruction) {
    Job job;
    job.cmd = cmd;
    TASKDIALOGCONFIG c{sizeof(c)};
    c.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_CALLBACK_TIMER;
    c.pszWindowTitle = kTitle;
    c.pszMainInstruction = instruction;
    c.pszContent = L"Quelques secondes. Les applications qui filment perdent l'image un instant.";
    c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    c.pfCallback = ProgressProc;
    c.lpCallbackData = reinterpret_cast<LONG_PTR>(&job);
    const HRESULT hr = TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
    if (job.worker.joinable()) job.worker.join();
    else if (FAILED(hr)) job.rc = Run(cmd, false);  // no window available: do the work anyway
    return job.rc;
}

void GuiInstall() {
    const int rc = RunWithProgress(L"install", L"Installation en cours…");
    if (g_noWebcam)
        Tell(TD_WARNING_ICON, L"La webcam n'est pas branchée",
             L"Les deux caméras sont installées, mais la webcam doit être branchée pour finir.\n\n"
             L"Branchez la webcam Labtec, puis relancez ce programme et choisissez « Réinstaller ».", rc != 0 && !g_log.empty());
    else if (rc)
        Tell(TD_ERROR_ICON, L"L'installation a échoué",
             L"Relancez le programme. Si l'erreur revient, le détail ci-dessous indique l'étape en cause.", true);
    else
        Tell(TD_INFORMATION_ICON, L"Installation terminée",
             std::wstring(L"Dans OBS, Discord, Teams, Zoom, VTube Studio ou l'appli Caméra, choisissez :\n") + kCamerasText +
                 L"\n\nC'est la même webcam : utilisez une seule des deux caméras à la fois.\n"
                 L"Pour tout retirer : Paramètres > Applications > Labtec Webcam Notebook.");
}

void GuiUninstall() {
    const int rc = RunWithProgress(L"uninstall", L"Désinstallation en cours…");
    if (rc)
        Tell(TD_ERROR_ICON, L"La désinstallation n'est pas complète", L"Le détail ci-dessous indique l'étape en cause.", true);
    else
        Tell(TD_INFORMATION_ICON, L"Désinstallation terminée",
             g_rebootPending ? L"Les caméras sont retirées. Redémarrez l'ordinateur pour effacer les derniers fichiers."
                             : L"Les caméras, les fichiers et les réglages ont été retirés.");
}

int Gui(bool uninstallOnly) {
    FreeConsole();  // started by double-click: only the windows below are useful
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const TASKDIALOG_BUTTON install{kInstallButton, L"Installer"}, reinstall{kInstallButton, L"Réinstaller"},
        remove{kUninstallButton, L"Désinstaller"};
    int choice;
    if (uninstallOnly) {
        const TASKDIALOG_BUTTON b[] = {remove};
        choice = Ask(TD_WARNING_ICON, L"Désinstaller la webcam Labtec ?",
                     L"Les deux caméras, les fichiers et les réglages seront retirés de l'ordinateur.", b, 1);
    } else if (IsInstalled()) {
        const TASKDIALOG_BUTTON b[] = {reinstall, remove};
        choice = Ask(TD_INFORMATION_ICON, L"La webcam Labtec est déjà installée",
                     std::wstring(L"Les caméras présentes dans Windows :\n") + kCamerasText +
                         L"\n\n« Réinstaller » remet tout à neuf (et met à jour une ancienne version). "
                         L"« Désinstaller » retire tout.",
                     b, 2);
    } else {
        const TASKDIALOG_BUTTON b[] = {install};
        choice = Ask(TD_INFORMATION_ICON, L"Installer la webcam Labtec",
                     std::wstring(L"Deux caméras vont être ajoutées à Windows, pour la même webcam :\n") + kCamerasText +
                         L"\n\nBranchez la webcam avant de continuer.",
                     b, 1);
    }
    if (choice == kInstallButton) GuiInstall();
    if (choice == kUninstallButton) GuiUninstall();
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring cmd = argc > 1 ? argv[1] : L"";
    bool dev = false, gui = argc < 2;
    for (int i = 2; i < argc; i++) {
        dev |= wcscmp(argv[i], L"--dev") == 0;
        gui |= wcscmp(argv[i], L"--gui") == 0;
    }
    if (gui) return Gui(cmd == L"uninstall");
    if (cmd != L"install" && cmd != L"uninstall" && cmd != L"status")
        return std::printf("usage : LabtecSetup install [--dev] | uninstall | status   (sans argument : fenetre)\n"), 2;
    return Run(cmd, dev);
}
