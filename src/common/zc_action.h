// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

// One step of a register sequence, same encoding as Linux gspca/zc3xx:
// 0xa0 = write bridge register, 0xa1 = read bridge register,
// 0xaa = write sensor register (val = reg, idx = value), 0xdd = sleep idx ms.
struct ZcAction {
    uint8_t req;
    uint8_t val;
    uint16_t idx;
};
