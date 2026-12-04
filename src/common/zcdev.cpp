// SPDX-License-Identifier: GPL-2.0-or-later
// Protocol logic ported from Linux drivers/media/usb/gspca/zc3xx.c and gspca.c
// (Jean-Francois Moine, Serge A. Suchkov, Mauro Carvalho Chehab and contributors).
#include "zcdev.h"

#include <setupapi.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

#include "pas202b_tables.h"
#include "zc_jpeg.h"

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "winusb.lib")

namespace {

constexpr int kJpegQual[] = {50, 75, 87};
constexpr size_t kMaxFrame = 640 * 480 * 2;     // a JPEG frame is far smaller; guards a lost end marker
constexpr int kXfers = 8;                        // isochronous transfers kept in flight
constexpr int kPacketsPerXfer = 32;              // 32 ms of full-speed frames per transfer
constexpr int kPas202bSensor = 0x0e;

std::wstring LastErr(const wchar_t* what) {
    std::wstringstream s;
    s << what << L" (erreur Windows " << GetLastError() << L")";
    return s.str();
}

}  // namespace

ZcCamera::~ZcCamera() { Close(); }

bool ZcCamera::Open(std::wstring* err) {
    Close();
    HDEVINFO set = SetupDiGetClassDevsW(&kZcInterfaceGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) {
        if (err) *err = LastErr(L"Enumeration impossible");
        return false;
    }
    SP_DEVICE_INTERFACE_DATA ifd{sizeof(ifd)};
    std::wstring path;
    if (SetupDiEnumDeviceInterfaces(set, nullptr, &kZcInterfaceGuid, 0, &ifd)) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &ifd, nullptr, 0, &need, nullptr);
        std::vector<uint8_t> buf(need);
        auto* det = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        det->cbSize = sizeof(*det);
        if (SetupDiGetDeviceInterfaceDetailW(set, &ifd, det, need, nullptr, nullptr)) path = det->DevicePath;
    }
    SetupDiDestroyDeviceInfoList(set);
    if (path.empty()) {
        if (err) *err = L"Webcam Labtec introuvable (branchee ? installee avec zcbind ?)";
        return false;
    }
    file_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
        if (err) *err = LastErr(L"Ouverture refusee (deja utilisee par une autre application ?)");
        return false;
    }
    if (!WinUsb_Initialize(file_, &usb_)) {
        if (err) *err = LastErr(L"WinUsb_Initialize a echoue");
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
        usb_ = nullptr;
        return false;
    }
    ULONG timeout = 500;
    WinUsb_SetPipePolicy(usb_, 0, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
    return true;
}

void ZcCamera::Close() {
    Stop();
    if (usb_) WinUsb_Free(usb_);
    usb_ = nullptr;
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
}

// ---- register access (vendor requests 0xa0 / 0xa1 to the device) ----

bool ZcCamera::RegW(uint8_t val, uint16_t idx) {
    if (ctlError_) return false;
    WINUSB_SETUP_PACKET s{0x40, 0xa0, val, idx, 0};
    ULONG n = 0;
    if (!WinUsb_ControlTransfer(usb_, s, nullptr, 0, &n, nullptr)) ctlError_ = true;
    return !ctlError_;
}

uint8_t ZcCamera::RegR(uint16_t idx) {
    if (ctlError_) return 0;
    WINUSB_SETUP_PACKET s{0xc0, 0xa1, 0x01, idx, 1};
    uint8_t b = 0;
    ULONG n = 0;
    if (!WinUsb_ControlTransfer(usb_, s, &b, 1, &n, nullptr) || n != 1) ctlError_ = true;
    return b;
}

void ZcCamera::I2cW(uint8_t reg, uint8_t lo, uint8_t hi) {
    RegW(reg, 0x92);
    RegW(lo, 0x93);
    RegW(hi, 0x94);
    RegW(0x01, 0x90);
    Sleep(1);
    i2cStatus_ = RegR(0x91);
}

uint16_t ZcCamera::I2cR(uint8_t reg) {
    RegW(reg, 0x92);
    RegW(0x02, 0x90);
    Sleep(20);
    i2cStatus_ = RegR(0x91);
    uint16_t v = RegR(0x95);
    v |= static_cast<uint16_t>(RegR(0x96) << 8);
    return v;
}

void ZcCamera::Exchange(const ZcAction* a) {
    for (; a->req; a++) {
        switch (a->req) {
            case 0xa0: RegW(a->val, a->idx); break;
            case 0xa1: RegR(a->idx); break;
            case 0xaa: I2cW(a->val, a->idx & 0xff, a->idx >> 8); break;
            case 0xbb: I2cW(a->idx >> 8, a->idx & 0xff, a->val); break;
            default: Sleep(a->idx); break;
        }
        Sleep(1);
    }
}

// ---- sensor ----

bool ZcCamera::ProbePas202b() {
    // start_2wr_probe(0x0e) then the PAS202BCB check of vga_2wr_probe()
    RegW(0x01, 0x0000);
    RegW(kPas202bSensor, 0x0010);
    RegW(0x01, 0x0001);
    RegW(0x03, 0x0012);
    RegW(0x01, 0x0012);
    RegW(0x08, 0x008d);
    I2cW(0x03, 0xaa, 0x00);
    Sleep(50);
    const bool found = I2cR(0x03) != 0;
    if (found) SendStop();
    RegR(0x0010);
    RegW(0x01, 0x0000);  // LED off
    return found && !ctlError_;
}

void ZcCamera::SendStop() {  // send_unknown(SENSOR_PAS202B)
    RegW(0x01, 0x0000);
    RegW(0x03, 0x003b);
    RegW(0x0c, 0x003a);
    RegW(0x0b, 0x0039);
    RegW(0x0b, 0x0038);
}

void ZcCamera::SetMatrix() {
    static const uint8_t m[9] = {0x4c, 0xf5, 0xff, 0xf9, 0x51, 0xf5, 0xfb, 0xed, 0x5f};
    for (int i = 0; i < 9; i++) RegW(m[i], static_cast<uint16_t>(0x010a + i));
}

void ZcCamera::SetSharpness(int v) {
    static const uint8_t tb[4][2] = {{0x02, 0x03}, {0x04, 0x07}, {0x08, 0x0f}, {0x10, 0x1e}};
    v = std::clamp(v, 0, 3);
    RegW(tb[v][0], 0x01c6);
    RegR(0x01c8);
    RegR(0x01c9);
    RegR(0x01ca);
    RegW(tb[v][1], 0x01cb);
}

void ZcCamera::SetContrast(int gamma, int brightness, int contrast) {
    static const uint8_t deltaB[16] = {0x50, 0x38, 0x2d, 0x28, 0x24, 0x21, 0x1e, 0x1d,
                                       0x1d, 0x1b, 0x1b, 0x1b, 0x19, 0x18, 0x18, 0x18};
    static const uint8_t deltaC[16] = {0x2c, 0x1a, 0x12, 0x0c, 0x0a, 0x06, 0x06, 0x06,
                                       0x04, 0x06, 0x04, 0x04, 0x03, 0x03, 0x02, 0x02};
    static const uint8_t gammaTb[6][16] = {
        {0x00, 0x00, 0x03, 0x0d, 0x1b, 0x2e, 0x45, 0x5f, 0x79, 0x93, 0xab, 0xc1, 0xd4, 0xe5, 0xf3, 0xff},
        {0x01, 0x0c, 0x1f, 0x3a, 0x53, 0x6d, 0x85, 0x9c, 0xb0, 0xc2, 0xd1, 0xde, 0xe9, 0xf2, 0xf9, 0xff},
        {0x04, 0x16, 0x30, 0x4e, 0x68, 0x81, 0x98, 0xac, 0xbe, 0xcd, 0xda, 0xe4, 0xed, 0xf5, 0xfb, 0xff},
        {0x13, 0x38, 0x59, 0x79, 0x92, 0xa7, 0xb9, 0xc8, 0xd4, 0xdf, 0xe7, 0xee, 0xf4, 0xf9, 0xfc, 0xff},
        {0x20, 0x4b, 0x6e, 0x8d, 0xa3, 0xb5, 0xc5, 0xd2, 0xdc, 0xe5, 0xec, 0xf2, 0xf6, 0xfa, 0xfd, 0xff},
        {0x24, 0x44, 0x64, 0x84, 0x9d, 0xb2, 0xc4, 0xd3, 0xe0, 0xeb, 0xf4, 0xff, 0xff, 0xff, 0xff, 0xff},
    };
    const uint8_t* tg = gammaTb[std::clamp(gamma, 1, 6) - 1];
    contrast = std::clamp(contrast, 0, 255) - 128;
    brightness = std::clamp(brightness, 0, 255) - 128;
    int adj = 0, gp1 = 0, gp2 = 0;
    uint8_t gr[16];
    for (int i = 0; i < 16; i++) {
        int g = tg[i] + deltaB[i] * brightness / 256 - deltaC[i] * contrast / 256 - adj / 2;
        g = std::clamp(g, 0, 0xff);
        RegW(static_cast<uint8_t>(g), static_cast<uint16_t>(0x0120 + i));
        if (contrast > 0) adj--;
        else if (contrast < 0) adj++;
        if (i > 1) gr[i - 1] = static_cast<uint8_t>((g - gp2) / 2);
        else if (i != 0) gr[0] = static_cast<uint8_t>(gp1 == 0 ? 0 : (g - gp1));
        gp2 = gp1;
        gp1 = g;
    }
    gr[15] = static_cast<uint8_t>((0xff - gp2) / 2);
    for (int i = 0; i < 16; i++) RegW(gr[i], static_cast<uint16_t>(0x0130 + i));
}

void ZcCamera::SetLightFreq(int v) {
    static const ZcAction* tb[3][2] = {{pas202b_NoFlicker, pas202b_NoFlickerScale},
                                       {pas202b_50HZ, pas202b_50HZScale},
                                       {pas202b_60HZ, pas202b_60HZScale}};
    v = std::clamp(v, 0, 2);
    Exchange(tb[v][width_ == 640 ? 0 : 1]);
    RegW(0x00, 0x01a7);
    // frame-time control (sensor regs 0x04/0x05) each 640x480 table writes: off 0x08/0x06, 50 Hz 0x08/0x1b, 60 Hz 0x08/0x00
    static const int kFr[3] = {(0x08 << 6) | 0x06, (0x08 << 6) | 0x1b, (0x08 << 6) | 0x00};
    frMin_ = kFr[v];
}

// PAS202B registers (see Linux sonixb.c): 0x04/0x05 frame time (bits 6-11 / 0-5, never below 500),
// 0x0f partial exposure (0 = whole frame, 255 = none), 0x10 global gain 0..31, 0x11 = 1 applies.
void ZcCamera::WriteExposure(bool force) {
    constexpr double kGainMid = 3.0;  // gain 16 ~ x3 (assumed 1 + gain/8; the AE loop corrects the error)
    // Frame time is the main lever on this sensor; the global gain adds less (measured with zcgrab exp).
    const int frMax = FrameMax();
    const double b = aeB_;
    int fr = frMin_, gain = 0, expo = 0;
    if (b <= 1.0) {
        expo = std::clamp(static_cast<int>(std::lround(256 * (1 - b))), 0, 255);
    } else if (b <= kGainMid) {
        gain = static_cast<int>(std::lround((b - 1) * 8));
    } else if (b <= kGainMid * frMax / frMin_) {
        gain = 16;
        fr = static_cast<int>(std::lround(frMin_ * b / kGainMid));
    } else {
        fr = frMax;
        gain = std::min(31, static_cast<int>(std::lround((b * frMin_ / frMax - 1) * 8)));
    }
    if (!force && fr == aeFr_ && gain == aeGain_ && expo == aeExpo_) return;
    if (force || fr != aeFr_) {
        I2cW(0x04, static_cast<uint8_t>(fr >> 6), 0x00);
        I2cW(0x05, static_cast<uint8_t>(fr & 0x3f), 0x00);
    }
    if (force || expo != aeExpo_) I2cW(0x0f, static_cast<uint8_t>(expo), 0x00);
    if (force || gain != aeGain_) I2cW(0x10, static_cast<uint8_t>(gain), 0x00);
    I2cW(0x11, 0x01, 0x00);
    aeFr_ = fr;
    aeGain_ = gain;
    aeExpo_ = expo;
}

void ZcCamera::AutoExpose(int meanY) {
    // Limited-range luma (16..235). Sombre: moderate target (118), contrasted look;
    // Ultra lumineux aims much higher and allows longer frames.
    constexpr int kTargets[2] = {118, 175};
    constexpr int kDeadZone = 10;
    constexpr double kMinB = 1.0 / 256;
    if (!running_) return;
    std::lock_guard<std::mutex> lk(ctl_);
    const int target = kTargets[preset_];
    if (!aeOn_ || std::abs(meanY - target) <= kDeadZone) return;
    // brightness ~ exposure x gain: go half-way (in log scale) towards the target to stay stable
    const double ratio = std::sqrt(static_cast<double>(target - 16) / std::max(meanY - 16, 1));
    ctlError_ = false;
    aeB_ = std::clamp(aeB_ * std::clamp(ratio, 0.5, 2.0), kMinB, MaxExposure());
    WriteExposure(false);
}

void ZcCamera::SetQuality(int q) {
    reg08_ = static_cast<uint8_t>((std::clamp(q, 0, 2) << 1) | 1);
    RegW(reg08_, 0x0008);
}

// ---- streaming ----

bool ZcCamera::PickAltSetting(std::wstring* err) {
    struct Alt { UCHAR alt; UCHAR pipe; ULONG bytes; };
    std::vector<Alt> alts;
    USB_INTERFACE_DESCRIPTOR id;
    for (UCHAR a = 0; WinUsb_QueryInterfaceSettings(usb_, a, &id); a++) {
        for (UCHAR e = 0; e < id.bNumEndpoints; e++) {
            WINUSB_PIPE_INFORMATION_EX p{};
            if (WinUsb_QueryPipeEx(usb_, a, e, &p) && p.PipeType == UsbdPipeTypeIsochronous && (p.PipeId & 0x80) &&
                p.MaximumBytesPerInterval)
                alts.push_back({a, p.PipeId, p.MaximumBytesPerInterval});
        }
    }
    std::sort(alts.begin(), alts.end(), [](const Alt& x, const Alt& y) { return x.bytes > y.bytes; });
    for (const Alt& a : alts) {  // highest bandwidth first, like gspca
        if (WinUsb_SetCurrentAlternateSetting(usb_, a.alt)) {
            pipeId_ = a.pipe;
            maxBytes_ = a.bytes;
            return true;
        }
    }
    if (err) *err = alts.empty() ? L"Aucun point de terminaison isochrone" : LastErr(L"Bande passante USB insuffisante");
    return false;
}

bool ZcCamera::Start(int width, const ZcSettings& s, FrameFn onFrame, std::wstring* err) {
    if (!usb_ || running_) {
        if (err) *err = L"Camera non ouverte ou deja en cours";
        return false;
    }
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    if (!ProbePas202b()) {
        if (err) *err = ctlError_ ? LastErr(L"Dialogue USB impossible") : L"Capteur PAS202B non detecte";
        return false;
    }
    width_ = width == 320 ? 320 : 640;
    height_ = width_ == 640 ? 480 : 240;
    if (!PickAltSetting(err)) return false;

    // sd_start() for SENSOR_PAS202B
    Exchange(width_ == 640 ? pas202b_Initial : pas202b_InitialScale);
    RegW(0x03, 0x003b);
    RegW(0x0c, 0x003a);
    RegW(0x0b, 0x0039);
    SetMatrix();
    RegR(0x0008);
    RegW(0x03, 0x0008);
    SetSharpness(s.sharpness);
    SetContrast(s.gamma, s.brightness, s.contrast);
    SetMatrix();
    RegR(0x0180);
    RegW(0x00, 0x0180);
    SetQuality(s.quality);
    RegW(0x00, 0x0007);  // bit rate control off, StreamLoop enables it on FIFO overflow
    SetLightFreq(s.lightFreq);
    RegR(0x0180);
    RegW(BridgeAe(s), 0x0180);
    aeOn_ = s.autogain;
    preset_ = std::clamp(s.preset, 0, 1);
    aeB_ = aeOn_ ? 2.0 : 1.0;  // start brighter than the Linux tables (gain 0), AE refines it
    WriteExposure(true);
    if (ctlError_) {
        if (err) *err = LastErr(L"Initialisation de la camera echouee");
        WinUsb_SetCurrentAlternateSetting(usb_, 0);
        return false;
    }
    onFrame_ = std::move(onFrame);
    inFrame_ = false;
    reg07_ = 0;
    brcGood_ = 0;
    failed_ = false;
    running_ = true;
    thread_ = std::thread(&ZcCamera::StreamLoop, this);
    return true;
}

void ZcCamera::Stop() {
    if (!thread_.joinable()) return;
    running_ = false;
    thread_.join();
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    SendStop();
    WinUsb_SetCurrentAlternateSetting(usb_, 0);
}

void ZcCamera::Apply(const ZcSettings& s) {
    if (!running_) return;
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    SetContrast(s.gamma, s.brightness, s.contrast);
    SetSharpness(s.sharpness);
    SetLightFreq(s.lightFreq);
    if (s.autogain != aeOn_) aeB_ = s.autogain ? 2.0 : 1.0;
    aeOn_ = s.autogain;
    preset_ = std::clamp(s.preset, 0, 1);
    aeB_ = std::min(aeB_, MaxExposure());  // Sombre has a lower ceiling than Ultra lumineux
    WriteExposure(true);  // the light-frequency table overwrote the sensor exposure registers
    RegW(BridgeAe(s), 0x0180);
    SetQuality(s.quality);
}

void ZcCamera::OnPacket(const uint8_t* d, ULONG len) {  // sd_pkt_scan()
    if (len >= 3 && d[len - 3] == 0xff && d[len - 2] == 0xd9) {
        if (inFrame_) {
            frame_.insert(frame_.end(), d, d + len - 1);
            if (onFrame_) onFrame_(frame_.data(), frame_.size());
        }
        inFrame_ = false;
        return;
    }
    if (len >= 18 && d[0] == 0xff && d[1] == 0xd8) {
        // drop the bridge header: ff d8 ff fe 00 0e 00 00 ss ss 00 01 ww ww hh hh pp pp
        frame_.resize(zcjpeg::kHeaderSize);
        zcjpeg::Define(frame_.data(), width_, height_, kJpegQual[reg08_ >> 1]);
        inFrame_ = true;
        d += 18;
        len -= 18;
    }
    if (!inFrame_) return;
    frame_.insert(frame_.end(), d, d + len);
    if (frame_.size() > kMaxFrame) inFrame_ = false;
}

void ZcCamera::StreamLoop() {
    const ULONG xferLen = kPacketsPerXfer * maxBytes_;
    std::vector<uint8_t> buf(static_cast<size_t>(xferLen) * kXfers);
    WINUSB_ISOCH_BUFFER_HANDLE ib = nullptr;
    if (!WinUsb_RegisterIsochBuffer(usb_, pipeId_, buf.data(), static_cast<ULONG>(buf.size()), &ib)) {
        failed_ = true;
        running_ = false;
        return;
    }
    OVERLAPPED ov[kXfers]{};
    USBD_ISO_PACKET_DESCRIPTOR pk[kXfers][kPacketsPerXfer]{};
    bool pending[kXfers]{};
    auto submit = [&](int i, BOOL cont) {
        ResetEvent(ov[i].hEvent);
        BOOL ok = WinUsb_ReadIsochPipeAsap(ib, i * xferLen, xferLen, cont, kPacketsPerXfer, pk[i], &ov[i]);
        pending[i] = ok || GetLastError() == ERROR_IO_PENDING;
        return pending[i];
    };
    for (int i = 0; i < kXfers; i++) {
        ov[i].hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        submit(i, i > 0);
    }

    int errors = 0;
    ULONGLONG lastBrc = GetTickCount64();
    for (int i = 0; running_; i = (i + 1) % kXfers) {
        if (pending[i] && WaitForSingleObject(ov[i].hEvent, 2000) == WAIT_OBJECT_0) {
            ULONG n = 0;
            if (WinUsb_GetOverlappedResult(usb_, &ov[i], &n, FALSE)) {
                errors = 0;
                for (const auto& p : pk[i])
                    if (p.Status == 0 && p.Length) OnPacket(buf.data() + i * xferLen + p.Offset, p.Length);
            } else {
                errors++;
            }
        } else {
            errors++;
        }
        if (errors > 3 * kXfers) {  // unplugged or stalled for good
            failed_ = true;
            break;
        }
        if (!submit(i, errors == 0) && !submit(i, FALSE)) errors++;

        // transfer_update(): lower the bit rate when the bridge FIFO overflows
        if (GetTickCount64() - lastBrc >= 100) {
            lastBrc = GetTickCount64();
            std::lock_guard<std::mutex> lk(ctl_);
            ctlError_ = false;
            bool change = RegR(0x0011) & 0x01;
            if (change) {
                brcGood_ = 0;
                if (reg07_ == 0) reg07_ = 0x32;
                else if (reg07_ > 2) reg07_ -= 2;
                else change = false;
            } else if (++brcGood_ >= 10) {
                brcGood_ = 0;
                if (reg07_) {
                    change = true;
                    reg07_ = reg07_ < 0x32 ? reg07_ + 2 : 0;
                }
            }
            if (change) RegW(reg07_, 0x0007);
        }
    }

    WinUsb_AbortPipe(usb_, pipeId_);
    for (int i = 0; i < kXfers; i++) {
        ULONG n = 0;
        if (pending[i]) WinUsb_GetOverlappedResult(usb_, &ov[i], &n, TRUE);
        CloseHandle(ov[i].hEvent);
    }
    WinUsb_UnregisterIsochBuffer(ib);
    running_ = false;
}

std::wstring ZcCamera::Describe() {
    if (!usb_) return L"(non ouverte)\n";
    std::wstringstream s;
    UCHAR speed = 0;
    ULONG len = sizeof(speed);
    WinUsb_QueryDeviceInformation(usb_, DEVICE_SPEED, &len, &speed);
    s << L"Vitesse USB : " << (speed == HighSpeed ? L"haute (480 Mb/s)" : L"pleine/basse (12 Mb/s)") << L"\n";
    USB_INTERFACE_DESCRIPTOR id;
    for (UCHAR a = 0; WinUsb_QueryInterfaceSettings(usb_, a, &id); a++) {
        s << L"Interface " << id.bInterfaceNumber << L" alt " << id.bAlternateSetting << L" classe 0x" << std::hex
          << id.bInterfaceClass << std::dec << L", " << id.bNumEndpoints << L" endpoint(s)\n";
        for (UCHAR e = 0; e < id.bNumEndpoints; e++) {
            WINUSB_PIPE_INFORMATION_EX p{};
            if (!WinUsb_QueryPipeEx(usb_, a, e, &p)) continue;
            static const wchar_t* types[] = {L"control", L"isochrone", L"bulk", L"interrupt"};
            s << L"   EP 0x" << std::hex << p.PipeId << std::dec << L" " << types[p.PipeType & 3] << L" "
              << p.MaximumPacketSize << L" o/paquet, " << p.MaximumBytesPerInterval << L" o/intervalle\n";
        }
    }
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    const bool pas = ProbePas202b();
    s << L"Capteur PAS202B : " << (pas ? L"detecte" : (ctlError_ ? L"erreur USB" : L"non detecte")) << L"\n";
    return s.str();
}
