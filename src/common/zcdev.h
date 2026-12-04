// SPDX-License-Identifier: GPL-2.0-or-later
// User-mode driver for the Labtec Webcam Notebook (USB 046d:08aa, ZC030x bridge, PAS202B sensor),
// talking to the device through the Microsoft inbox WinUSB driver.
#pragma once
#include <windows.h>
#include <winusb.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Device interface GUID that zcbind registers for the camera's video interface (MI_00).
// {A02D9791-6A55-441E-8842-450B7301B625}
inline constexpr GUID kZcInterfaceGuid = {0xa02d9791, 0x6a55, 0x441e, {0x88, 0x42, 0x45, 0x0b, 0x73, 0x01, 0xb6, 0x25}};

struct ZcSettings {
    int brightness = 128;  // 0..255
    int contrast = 128;    // 0..255
    int gamma = 4;         // 1..6
    int sharpness = 2;     // 0..3
    int lightFreq = 1;     // 0 = off (outdoor), 1 = 50 Hz, 2 = 60 Hz
    bool autogain = true;
    int quality = 1;       // 0..2 -> JPEG 50 / 75 / 87
    int preset = 0;        // auto exposure preset: 0 = camera Sombre (contrasted look), 1 = camera Claire, "ultra lumineux" (pushed to the max)
};

class ZcCamera {
public:
    // Receives one complete JPEG frame (header included). Called on the streaming thread.
    using FrameFn = std::function<void(const uint8_t* jpeg, size_t len)>;

    ZcCamera() = default;
    ZcCamera(const ZcCamera&) = delete;
    ZcCamera& operator=(const ZcCamera&) = delete;
    ~ZcCamera();

    bool Open(std::wstring* err);
    void Close();
    bool IsOpen() const { return usb_ != nullptr; }

    std::wstring Describe();               // USB descriptors, speed, sensor probe
    std::wstring Diagnose();               // full gspca sensor probe + PAS202B register read-back
    // Raw register access for diagnostics (serialised with streaming control transfers).
    uint8_t DebugReg(uint16_t idx);
    void DebugRegW(uint8_t val, uint16_t idx);
    uint16_t DebugI2c(uint8_t reg);
    void DebugI2cW(uint8_t reg, uint8_t val);
    bool Start(int width, const ZcSettings& s, FrameFn onFrame, std::wstring* err);  // width 640 or 320
    void Stop();
    void Apply(const ZcSettings& s);       // live change while streaming
    // Software auto exposure step: meanY = average luma (16..235) of a recent frame.
    // The bridge's own AE does not drive the PAS202B, so exposure and gain are set here.
    void AutoExpose(int meanY);
    bool Streaming() const { return running_; }
    bool Failed() const { return failed_; }  // streaming stopped on a USB error (unplug...)

private:
    bool RegW(uint8_t val, uint16_t idx);
    uint8_t RegR(uint16_t idx);
    void I2cW(uint8_t reg, uint8_t lo, uint8_t hi);
    uint16_t I2cR(uint8_t reg);
    void Exchange(const struct ZcAction* a);
    bool ProbePas202b();
    void SendStop();
    void SetContrast(int gamma, int brightness, int contrast);
    void SetSharpness(int v);
    void SetMatrix();
    void SetLightFreq(int v);
    void SetQuality(int q);
    void WriteExposure(bool force);
    // Longest frame time (sensor regs 0x04/0x05). Measured: 1300 streams fine, 1617 and more stop the
    // stream. Sombre keeps the first AE version's 2x (~7 img/s); Ultra lumineux goes to 1300 (~6 img/s).
    int FrameMax() const { return preset_ == 1 ? 1300 : frMin_ * 2; }
    double MaxExposure() const { return static_cast<double>(FrameMax()) / frMin_ * (1 + 31 / 8.0); }
    // Sombre keeps the bridge AE on: it fights the software AE and darkens the picture (its contrasted
    // look). Ultra lumineux turns it off so the software AE alone drives the sensor.
    uint8_t BridgeAe(const ZcSettings& s) const { return s.autogain && s.preset != 1 ? 0x42 : 0x02; }
    bool PickAltSetting(std::wstring* err);
    void StreamLoop();
    void OnPacket(const uint8_t* d, ULONG len);

    HANDLE file_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE usb_ = nullptr;
    std::mutex ctl_;                       // serialises control transfers
    bool ctlError_ = false;
    uint8_t i2cStatus_ = 0;                // last i2c status byte (reg 0x91), 0 = ok

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<bool> failed_{false};
    FrameFn onFrame_;
    int width_ = 640, height_ = 480;
    uint8_t reg08_ = 3;
    uint8_t pipeId_ = 0;
    ULONG maxBytes_ = 0;
    std::vector<uint8_t> frame_;
    bool inFrame_ = false;
    uint8_t reg07_ = 0;
    int brcGood_ = 0;
    // Exposure state. aeB_ = relative brightness (1.0 = full frame time at the anti-flicker frame
    // rate, gain 0). frMin_ = PAS202B frame-time control written by the light-frequency table.
    double aeB_ = 1.0;
    bool aeOn_ = false;                    // software AE active (autogain)
    int preset_ = 0;                       // ZcSettings::preset in use
    int frMin_ = 539;
    int aeFr_ = -1, aeGain_ = -1, aeExpo_ = -1;
};
