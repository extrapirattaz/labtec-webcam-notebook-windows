// SPDX-License-Identifier: GPL-2.0-or-later
// Keeps the physical camera running (reconnects after unplug), decodes its JPEG frames to NV12
// and holds the user settings (persisted in the registry of the Frame Server account).
#pragma once
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "zcdev.h"

constexpr UINT kVcamWidth = 640;
constexpr UINT kVcamHeight = 480;

class FrameProvider {
public:
    explicit FrameProvider(int preset);  // 0 = camera "Sombre", 1 = camera "Claire"
    ~FrameProvider();
    void Start();
    void Stop();
    // Writes the latest frame (or black while the camera is absent) as NV12 into dst.
    void FillNv12(BYTE* dst, LONG pitch);
    ZcSettings Settings();
    void SetSettings(const ZcSettings& s);  // applied asynchronously, saved to the registry

private:
    void Supervise();
    bool Decode(const std::vector<uint8_t>& jpeg);

    std::wstring regKey_;             // per camera, so each one keeps its own settings
    ZcCamera cam_;
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    bool running_ = false;
    bool applyPending_ = false;
    ZcSettings settings_;
    std::vector<uint8_t> jpeg_;       // latest frame from the camera
    bool newJpeg_ = false;
    ULONGLONG lastFrameTick_ = 0;
    std::vector<uint8_t> nv12_;       // last decoded frame
    int meanY_ = -1;                  // average luma of the last decoded frame, -1 = consumed
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
};
