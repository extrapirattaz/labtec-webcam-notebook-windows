// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostic: replays the full sensor probe of Linux gspca zc3xx.c (vga_2wr_probe / vga_3wr_probe)
// and reads the PAS202B registers back after the init sequence, to tell a wrong sensor guess
// from i2c writes that do not reach the sensor.
#include <cstdio>

#include "pas202b_tables.h"
#include "zcdev.h"

namespace {
std::wstring Fmt(const wchar_t* f, unsigned a = 0, unsigned b = 0, unsigned c = 0) {
    wchar_t buf[160];
    swprintf_s(buf, f, a, b, c);
    return buf;
}
}  // namespace

uint8_t ZcCamera::DebugReg(uint16_t idx) {
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    return RegR(idx);
}

void ZcCamera::DebugRegW(uint8_t val, uint16_t idx) {
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    RegW(val, idx);
}

uint16_t ZcCamera::DebugI2c(uint8_t reg) {
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    return I2cR(reg);
}

void ZcCamera::DebugI2cW(uint8_t reg, uint8_t val) {
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    I2cW(reg, val, 0x00);
}

std::wstring ZcCamera::Diagnose() {
    if (!usb_) return L"Camera non ouverte\n";
    std::lock_guard<std::mutex> lk(ctl_);
    ctlError_ = false;
    std::wstring out = L"-- Sondes 2 fils (ordre de Linux) --\n";
    auto start2 = [&](uint8_t sensor) {
        RegW(0x01, 0x0000);
        RegW(sensor, 0x0010);
        RegW(0x01, 0x0001);
        RegW(0x03, 0x0012);
        RegW(0x01, 0x0012);
    };
    struct Probe { const wchar_t* name; uint8_t id; uint8_t reg; uint8_t lo; uint8_t hi; bool r8d; };
    const Probe probes[] = {
        {L"HV7131B", 0x00, 0x01, 0xaa, 0x00, false}, {L"CS2102", 0x04, 0x01, 0xaa, 0x00, false},
        {L"OmniVision", 0x06, 0x11, 0xaa, 0x00, true}, {L"HDCS2020", 0x08, 0x15, 0xaa, 0x00, false},
        {L"PB0330", 0x0a, 0x07, 0xaa, 0xaa, false},    {L"ICM105A", 0x0c, 0x01, 0x11, 0x00, false},
        {L"PAS202B", 0x0e, 0x03, 0xaa, 0x00, true},    {L"TAS5130C", 0x02, 0x01, 0xaa, 0x00, false},
    };
    for (const Probe& p : probes) {
        start2(p.id);
        if (p.r8d) RegW(0x08, 0x008d);
        if (p.id == 0x08) I2cW(0x1c, 0x00, 0x00);
        I2cW(p.reg, p.lo, p.hi);
        const unsigned ws = i2cStatus_;
        if (p.id == 0x0e) Sleep(50);
        const unsigned v = I2cR(p.reg);
        out += L"  ";
        out += p.name;
        out += Fmt(L" : lecture reg 0x%02x = 0x%04x", p.reg, v);
        out += Fmt(L" (statut ecriture %u, lecture %u)\n", ws, i2cStatus_);
    }

    out += L"-- Revision du pont (sonde 3 fils) --\n";
    RegW(0x02, 0x0010);
    RegR(0x0010);
    RegW(0x01, 0x0000);
    RegW(0x00, 0x0010);
    RegW(0x01, 0x0001);
    RegW(0x91, 0x008b);
    RegW(0x03, 0x0012);
    RegW(0x01, 0x0012);
    RegW(0x05, 0x0012);
    const unsigned h14 = I2cR(0x14), h15 = I2cR(0x15), h16 = I2cR(0x16);
    out += Fmt(L"  HV7131R regs 14/15/16 = 0x%04x 0x%04x 0x%04x\n", h14, h15, h16);
    RegW(0x02, 0x0010);
    unsigned rev = static_cast<unsigned>(RegR(0x000b)) << 8;
    rev |= RegR(0x000a);
    out += Fmt(L"  revision 0x%04x\n", rev);

    out += L"-- PAS202B : registres relus apres la sequence d'init --\n";
    start2(0x0e);
    RegW(0x08, 0x008d);
    Exchange(pas202b_Initial);
    unsigned bad = 0;
    for (const ZcAction* a = pas202b_Initial; a->req; a++) {
        if (a->req != 0xaa) continue;
        const unsigned got = I2cR(a->val) & 0xff;
        const unsigned want = a->idx & 0xff;
        if (got != want) bad++;
        out += Fmt(L"  reg 0x%02x : ecrit 0x%02x, relu 0x%02x", a->val, want, got);
        out += got == want ? L"\n" : L"  <-- different\n";
    }
    out += Fmt(L"  %u registre(s) differents, dernier statut i2c %u\n", bad, i2cStatus_);
    if (ctlError_) out += L"ERREUR de transfert USB pendant le diagnostic\n";
    SendStop();
    RegW(0x01, 0x0000);
    return out;
}
