// SPDX-License-Identifier: GPL-2.0-or-later
#include "frames.h"

#include <shlwapi.h>

#include <algorithm>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "shlwapi.lib")

namespace {

const wchar_t* const kRegKeys[] = {L"Software\\LabtecWebcamNotebook\\Sombre", L"Software\\LabtecWebcamNotebook\\Claire"};
constexpr ULONGLONG kStaleMs = 1500;     // no frame for this long -> show black
constexpr DWORD kRetryMs = 2000;         // reconnection attempt period
constexpr DWORD kAeMs = 250;             // auto exposure period

void FillBlack(std::vector<uint8_t>& nv12) {
    nv12.assign(kVcamWidth * kVcamHeight * 3 / 2, 128);
    std::fill_n(nv12.begin(), kVcamWidth * kVcamHeight, static_cast<uint8_t>(16));
}

int Load(HKEY k, const wchar_t* name, int def, int lo, int hi) {
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(k, nullptr, name, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return def;
    return std::clamp(static_cast<int>(v), lo, hi);
}

}  // namespace

FrameProvider::FrameProvider(int preset) {
    FillBlack(nv12_);
    settings_.preset = std::clamp(preset, 0, 1);
    regKey_ = kRegKeys[settings_.preset];
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, regKey_.c_str(), 0, KEY_READ, &k) == ERROR_SUCCESS) {
        settings_.brightness = Load(k, L"Brightness", 128, 0, 255);
        settings_.contrast = Load(k, L"Contrast", 128, 0, 255);
        settings_.gamma = Load(k, L"Gamma", 4, 1, 6);
        settings_.sharpness = Load(k, L"Sharpness", 2, 0, 3);
        settings_.lightFreq = Load(k, L"PowerLineFrequency", 1, 0, 2);
        settings_.autogain = Load(k, L"AutoGain", 1, 0, 1) != 0;
        settings_.quality = Load(k, L"Quality", 1, 0, 2);
        RegCloseKey(k);
    }
}

FrameProvider::~FrameProvider() { Stop(); }

void FrameProvider::Start() {
    std::lock_guard<std::mutex> lk(m_);
    if (running_) return;
    running_ = true;
    thread_ = std::thread(&FrameProvider::Supervise, this);
}

void FrameProvider::Stop() {
    {
        std::lock_guard<std::mutex> lk(m_);
        if (!running_) return;
        running_ = false;
    }
    cv_.notify_all();
    thread_.join();
}

void FrameProvider::Supervise() {
    std::unique_lock<std::mutex> lk(m_);
    while (running_) {
        if (!cam_.Streaming()) {
            const ZcSettings s = settings_;
            lk.unlock();
            cam_.Close();
            std::wstring err;
            if (cam_.Open(&err)) {
                cam_.Start(kVcamWidth, s, [this](const uint8_t* d, size_t n) {
                    std::lock_guard<std::mutex> g(m_);
                    jpeg_.assign(d, d + n);
                    newJpeg_ = true;
                    lastFrameTick_ = GetTickCount64();
                }, &err);
            }
            lk.lock();
        } else if (applyPending_) {
            applyPending_ = false;
            const ZcSettings s = settings_;
            lk.unlock();
            cam_.Apply(s);
            lk.lock();
        } else if (settings_.autogain && meanY_ >= 0) {
            const int mean = meanY_;
            meanY_ = -1;
            lk.unlock();
            cam_.AutoExpose(mean);
            lk.lock();
        }
        // kAeMs leaves the sensor a few frames to show the previous exposure change
        cv_.wait_for(lk, std::chrono::milliseconds(cam_.Streaming() ? kAeMs : kRetryMs),
                     [this] { return !running_ || applyPending_; });
    }
    lk.unlock();
    cam_.Close();
}

bool FrameProvider::Decode(const std::vector<uint8_t>& jpeg) {
    using Microsoft::WRL::ComPtr;
    if (!wic_ && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_))))
        return false;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(jpeg.data(), static_cast<UINT>(jpeg.size())));
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapSource> bgr;
    UINT w = 0, h = 0;
    if (!stream || FAILED(wic_->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR, frame.Get(), &bgr)) ||
        FAILED(bgr->GetSize(&w, &h)) || w != kVcamWidth || h != kVcamHeight)
        return false;
    std::vector<uint8_t> rgb(w * h * 3);
    if (FAILED(bgr->CopyPixels(nullptr, w * 3, static_cast<UINT>(rgb.size()), rgb.data()))) return false;

    // BGR -> NV12, BT.601 limited range
    uint8_t* y = nv12_.data();
    uint8_t* uv = y + w * h;
    for (UINT r = 0; r < h; r++) {
        const uint8_t* p = &rgb[r * w * 3];
        for (UINT c = 0; c < w; c++, p += 3) y[r * w + c] = static_cast<uint8_t>(((66 * p[2] + 129 * p[1] + 25 * p[0] + 128) >> 8) + 16);
    }
    uint64_t sum = 0;
    for (UINT i = 0; i < w * h; i += 7) sum += y[i];  // sparse sample is enough for exposure
    {
        std::lock_guard<std::mutex> lk(m_);
        meanY_ = static_cast<int>(sum / ((w * h + 6) / 7));
    }
    for (UINT r = 0; r < h; r += 2) {
        for (UINT c = 0; c < w; c += 2) {
            int R = 0, G = 0, B = 0;
            for (UINT dy = 0; dy < 2; dy++)
                for (UINT dx = 0; dx < 2; dx++) {
                    const uint8_t* p = &rgb[((r + dy) * w + c + dx) * 3];
                    B += p[0]; G += p[1]; R += p[2];
                }
            R /= 4; G /= 4; B /= 4;
            uv[(r / 2) * w + c] = static_cast<uint8_t>(((-38 * R - 74 * G + 112 * B + 128) >> 8) + 128);
            uv[(r / 2) * w + c + 1] = static_cast<uint8_t>(((112 * R - 94 * G - 18 * B + 128) >> 8) + 128);
        }
    }
    return true;
}

void FrameProvider::FillNv12(BYTE* dst, LONG pitch) {
    std::vector<uint8_t> jpeg;
    bool stale;
    {
        std::lock_guard<std::mutex> lk(m_);
        if (newJpeg_) jpeg.swap(jpeg_);
        newJpeg_ = false;
        stale = GetTickCount64() - lastFrameTick_ > kStaleMs;
    }
    if (!jpeg.empty()) Decode(jpeg);  // a corrupt frame keeps the previous image
    else if (stale) FillBlack(nv12_);
    for (UINT r = 0; r < kVcamHeight * 3 / 2; r++) memcpy(dst + r * pitch, &nv12_[r * kVcamWidth], kVcamWidth);
}

ZcSettings FrameProvider::Settings() {
    std::lock_guard<std::mutex> lk(m_);
    return settings_;
}

void FrameProvider::SetSettings(const ZcSettings& s) {
    {
        std::lock_guard<std::mutex> lk(m_);
        settings_ = s;
        applyPending_ = true;
    }
    cv_.notify_all();
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, regKey_.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return;
    const std::pair<const wchar_t*, DWORD> vals[] = {
        {L"Brightness", s.brightness}, {L"Contrast", s.contrast},        {L"Gamma", s.gamma},
        {L"Sharpness", s.sharpness},   {L"PowerLineFrequency", s.lightFreq}, {L"AutoGain", s.autogain ? 1u : 0u},
        {L"Quality", s.quality}};
    for (const auto& [name, v] : vals) RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
    RegCloseKey(k);
}
