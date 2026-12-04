// SPDX-License-Identifier: GPL-2.0-or-later
// zcgrab: diagnostic tool.
//   zcgrab info                 USB descriptors + sensor detection
//   zcgrab diag                 full sensor probe + PAS202B register read-back
//   zcgrab snap <file.jpg> [n]  save the n-th frame (default 30) and print the frame rate
//   zcgrab ae [preset] [target] trace the auto exposure for 20 s (preset 0 Sombre, 1 Ultra lumineux;
//                               target = hex bridge AE target, bridge AE alone)
//   zcgrab exp <dir>            frame time / digital gain sweep, one JPEG per step in <dir>
// Every command needs administrator rights: the USB device is only open to the system and the
// Windows Camera Frame Server. Close the apps using the camera first.
#include <windows.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <vector>

#include "../common/zcdev.h"

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

namespace {
// Prints the sensor registers and the bridge exposure/brightness registers.
void Dump(ZcCamera& cam, const char* tag) {
    std::printf("[%s] capteur 00-1f :", tag);
    for (int r = 0; r < 0x20; r++) std::printf(" %02x", cam.DebugI2c(static_cast<uint8_t>(r)) & 0xff);
    static const uint16_t regs[] = {0x0180, 0x0007, 0x0011, 0x0019, 0x001d, 0x001e, 0x001f, 0x0020, 0x0087,
                                    0x0088, 0x018c, 0x018d, 0x018f, 0x0190, 0x0191, 0x0192, 0x0195, 0x0196,
                                    0x0197, 0x01a7, 0x01a8, 0x01a9, 0x01aa, 0x011d};
    std::printf("\n[%s] pont :", tag);
    for (uint16_t r : regs) std::printf(" %03x=%02x", r, cam.DebugReg(r));
    std::printf("\n");
}

// Experiment: stream, dump registers, then force sensor latch / gain / exposure and save a frame after each step.
int Experiment(ZcCamera& cam, const std::wstring& dir) {
    std::mutex m;
    std::vector<uint8_t> last;
    int count = 0;
    std::wstring err;
    ZcSettings s;
    if (!cam.Start(640, s, [&](const uint8_t* d, size_t n) {
            std::lock_guard<std::mutex> lk(m);
            last.assign(d, d + n);
            count++;
        }, &err)) {
        std::printf("ERREUR : %ls\n", err.c_str());
        return 1;
    }
    auto save = [&](const char* tag) {
        Sleep(2500);
        std::vector<uint8_t> f;
        int c;
        {
            std::lock_guard<std::mutex> lk(m);
            f = last;
            c = count;
        }
        const std::wstring path = dir + L"\\exp_" + std::wstring(tag, tag + std::strlen(tag)) + L".jpg";
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(f.data()), f.size());
        std::printf("[%s] %d images recues, derniere %zu octets\n", tag, c, f.size());
        Dump(cam, tag);
    };
    // frame-time control fr (sensor regs 0x04/0x05) and global gain (0x10), applied with 0x11 = 1
    auto set = [&](int fr, int gain) {
        cam.DebugI2cW(0x04, static_cast<uint8_t>(fr >> 6));
        cam.DebugI2cW(0x05, static_cast<uint8_t>(fr & 0x3f));
        cam.DebugI2cW(0x10, static_cast<uint8_t>(gain));
        cam.DebugI2cW(0x11, 0x01);
    };
    cam.DebugRegW(0x02, 0x0180);  // bridge AE off: it rewrites the sensor exposure on its own
    struct Step { int fr, dgain; };
    for (const Step st : {Step{1078, 0x64}, Step{1078, 0xa0}, Step{1078, 0xff}, Step{1300, 0x64}, Step{1078, 0x64}}) {
        set(st.fr, 16);
        cam.DebugRegW(static_cast<uint8_t>(st.dgain), 0x011d);  // bridge digital global gain
        char tag[32];
        std::snprintf(tag, sizeof(tag), "fr%04d_dg%02x", st.fr, st.dgain);
        save(tag);
    }
    cam.Stop();
    return 0;
}
// Average luma (0..255, full range) of a JPEG frame, decoded with WIC.
int MeanLuma(IWICImagingFactory* wic, const std::vector<uint8_t>& jpeg) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IStream> st;
    st.Attach(SHCreateMemStream(jpeg.data(), static_cast<UINT>(jpeg.size())));
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> fr;
    ComPtr<IWICBitmapSource> gray;
    UINT w = 0, h = 0;
    if (!st || FAILED(wic->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &fr)) || FAILED(WICConvertBitmapSource(GUID_WICPixelFormat8bppGray, fr.Get(), &gray)) ||
        FAILED(gray->GetSize(&w, &h)))
        return -1;
    std::vector<uint8_t> px(static_cast<size_t>(w) * h);
    if (FAILED(gray->CopyPixels(nullptr, w, static_cast<UINT>(px.size()), px.data()))) return -1;
    uint64_t sum = 0;
    for (uint8_t v : px) sum += v;
    return static_cast<int>(sum / px.size());
}

// Runs the vcam auto exposure loop (every 250 ms) and traces it, 30 s.
int AeTrace(ZcCamera& cam, int preset, int bridgeTarget) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return 1;
    std::mutex m;
    std::vector<uint8_t> last;
    int count = 0;
    std::wstring err;
    ZcSettings s;
    s.preset = preset;
    if (!cam.Start(640, s, [&](const uint8_t* d, size_t n) {
            std::lock_guard<std::mutex> lk(m);
            last.assign(d, d + n);
            count++;
        }, &err)) {
        std::printf("ERREUR : %ls\n", err.c_str());
        return 1;
    }
    if (bridgeTarget) {  // bridge AE only: brighter Y target, exposure limit raised to frame time 1078
        cam.DebugRegW(static_cast<uint8_t>(bridgeTarget), 0x018d);
        cam.DebugRegW(0x00, 0x0190);
        cam.DebugRegW(0x04, 0x0191);
        cam.DebugRegW(0x36, 0x0192);
    }
    for (int t = 0; t < 80 && !cam.Failed(); t++) {
        Sleep(250);
        std::vector<uint8_t> f;
        int c;
        {
            std::lock_guard<std::mutex> lk(m);
            f = last;
            c = count;
        }
        const int full = f.empty() ? -1 : MeanLuma(wic.Get(), f);
        const int limited = full < 0 ? -1 : 16 + full * 219 / 255;  // what the vcam measures
        if (limited >= 0 && !bridgeTarget) cam.AutoExpose(limited);
        if (t % 4) continue;
        const int fr = (cam.DebugI2c(0x04) & 0xff) << 6 | (cam.DebugI2c(0x05) & 0x3f);
        std::printf("t=%5.2fs img=%3d taille=%6zu Y=%3d fr=%4d gain=%2u expo=%3u r07=%02x r11=%02x r180=%02x\n", t * 0.25, c,
                    f.size(), limited, fr, cam.DebugI2c(0x10) & 0xff, cam.DebugI2c(0x0f) & 0xff, cam.DebugReg(0x0007),
                    cam.DebugReg(0x0011), cam.DebugReg(0x0180));
    }
    cam.Stop();
    return 0;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring cmd = argc > 1 ? argv[1] : L"info";
    ZcCamera cam;
    std::wstring err;
    if (!cam.Open(&err)) {
        std::printf("ERREUR : %ls\n", err.c_str());
        return 1;
    }
    if (cmd == L"info") {
        std::printf("%ls", cam.Describe().c_str());
        return 0;
    }
    if (cmd == L"diag") {
        std::printf("%ls", cam.Diagnose().c_str());
        return 0;
    }
    if (cmd == L"exp" && argc > 2) return Experiment(cam, argv[2]);
    if (cmd == L"ae") return AeTrace(cam, argc > 2 ? _wtoi(argv[2]) : 1, argc > 3 ? wcstol(argv[3], nullptr, 16) : 0);
    if (cmd != L"snap" || argc < 3) {
        std::printf("usage : zcgrab info | diag | snap fichier.jpg [n] | ae [preset] [cible] | exp dossier\n");
        return 2;
    }
    const int wanted = argc > 3 ? _wtoi(argv[3]) : 30;
    std::mutex m;
    std::condition_variable cv;
    std::vector<uint8_t> shot;
    int count = 0;
    auto t0 = std::chrono::steady_clock::now();
    ZcSettings s;
    if (!cam.Start(640, s, [&](const uint8_t* d, size_t n) {
            std::lock_guard<std::mutex> lk(m);
            if (++count == wanted) {
                shot.assign(d, d + n);
                cv.notify_one();
            }
        }, &err)) {
        std::printf("ERREUR : %ls\n", err.c_str());
        return 1;
    }
    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait_for(lk, std::chrono::seconds(20), [&] { return !shot.empty() || cam.Failed(); });
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    cam.Stop();
    if (shot.empty()) {
        std::printf("ERREUR : aucune image complete recue (%d image(s) en %.1f s)%s\n", count, secs,
                    cam.Failed() ? ", flux USB interrompu" : "");
        return 1;
    }
    std::ofstream(argv[2], std::ios::binary).write(reinterpret_cast<const char*>(shot.data()), shot.size());
    std::printf("OK : image %d enregistree (%zu octets), %.1f images/s\n", wanted, shot.size(), wanted / secs);
    return 0;
}
