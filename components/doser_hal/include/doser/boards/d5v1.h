// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Board d5v1: LGAL Doser 5, five pumps. Circuit boards v1.0 (11/2026) and
// v1.1 share the pins; v1.1 adds the 24 V sense (GPIO6).
// Source: CLAUDE.md / schematic "Dosingpump 5x Kamoer". Do not change.
// Included through doser/pins.h only.
//
// Schematic note: the net names STEP1..STEP5 run opposite to the
// pump number (net STEP5 = GPIO40 = U4 = pump 1). Only the pump number
// as printed on housing/board applies here.

#include <array>
#include <cstdint>

#include "driver/gpio.h"
#include "lgal/supply_core.h"

namespace doser::pins {

// Ethernet, I²C (DS3231 0x68, AT24C32 0x57, extension J16), RGB light, button and supply sense are
// those of every LGAL device: lgal/base_pins.h, the common start (lgal/start.h) uses them

constexpr int kPumpCount = 5;

// STEP inputs of the drivers, index 0 = pump 1
constexpr std::array<gpio_num_t, kPumpCount> kStep = {
    GPIO_NUM_40,  // pump 1, U4
    GPIO_NUM_41,  // pump 2, U5
    GPIO_NUM_42,  // pump 3, U6
    GPIO_NUM_2,   // pump 4, U7
    GPIO_NUM_1,   // pump 5, U8
};

// EN of all drivers, active low, external pull-up 10k -> OFF after reset
constexpr gpio_num_t kDriverEnable = GPIO_NUM_21;

// TMC2209 UART: TX through 1k to PDN_UART of the drivers, RX directly on the bus
struct UartBus {
    gpio_num_t tx;
    gpio_num_t rx;
};
constexpr std::array<UartBus, 2> kUartBus = {{
    {GPIO_NUM_38, GPIO_NUM_4},  // bus A: pumps 1-4, addresses 0-3
    {GPIO_NUM_39, GPIO_NUM_5},  // bus B: pump 5, address 0
}};

struct TmcAddress {
    uint8_t bus;   // index in kUartBus
    uint8_t addr;  // MS1/MS2
};
constexpr std::array<TmcAddress, kPumpCount> kTmc = {{
    {0, 0},
    {0, 1},
    {0, 2},
    {0, 3},
    {1, 0},
}};

// Driver module Ulegqin TMC2209 V2.0: Rsense R6/R7 = "R110" (0.11 Ω, photo 11/2026)
constexpr uint16_t kTmcRsenseMohm = 110;
constexpr uint32_t kTmcBaud = 115200;

// 24 V sense (lgal::base::kSupplySense) from board v1.1 on (lgal::device::board_rev() >= kSupplySenseRev):
// divider R15 / R16, C16. Board v1.0 leaves GPIO6 open; the firmware does not touch it there.
constexpr uint8_t kSupplySenseRev = 11;
// Below 12 V the board 3.3 V rail is not powered (e.g. USB power only, then the I/O pins back-feed
// it): its peripherals (TMC2209, W5500, DS3231/EEPROM) are left alone. From 12 to 20 V the supply
// is too low, no new dose starts.
constexpr lgal::supply::Limits kSupplyLimits = {.missing_mv = 12000, .low_mv = 20000};

}  // namespace doser::pins
