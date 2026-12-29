// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Alarm and warning of the status LED from the pump state (functional spec
// chapter 10). Pure logic, host-tested; main.cpp collects the input.
//   critical (prio 1, red fast): container empty (tracked, 0 ml left), a
//            scheduled dose skipped today because of the daily limit, driver
//            fault, clock module not answering, no 24 V supply (board with
//            sense input, lgal/supply.h)
//   warning  (prio 6, yellow slow): container almost empty (lasts fewer days
//            than the pump's alarm threshold, default 4), tube lifetime
//            reached, no valid time, EEPROM not answering, 24 V supply too low
// An empty container is also almost empty: both conditions hold at 0 ml and
// end together when it is refilled. Disabled pumps are ignored.

#include <cstdint>

#include "doser/limits.h"

namespace doser::alarms {

struct Pump {
    bool active = true;            // operating mode is not "disabled"
    bool fault = false;            // last job ended with a driver fault
    bool limit_hit_today = false;  // scheduled dose skipped today: daily limit
    bool tracked = false;          // container size known
    bool empty = false;            // nothing left in the container (counts only when tracked)
    float low_days = 4.0f;         // almost empty below (0 = off)
    float remaining_days = -1.0f;  // < 0 = unknown
    float tube_percent = 0.0f;     // tube runtime / lifetime
};

struct Input {
    Pump pumps[kMaxPumps];
    bool rtc_ok = true;
    bool eeprom_ok = true;
    bool clock_valid = true;
    bool supply_missing = false;  // below 12 V: board peripherals off
    bool supply_low = false;      // 12-20 V: no dose starts
};

struct Output {
    bool critical = false;
    bool warning = false;
};

Output evaluate(const Input& in);

// Conditions for the history: an entry is written when one starts. Faults
// and the daily limit are already logged as dose result / skipped slot.
enum class Cond : uint8_t { ContainerLow, TubeWorn, ContainerEmpty };
constexpr int kConds = 3;
constexpr int kRtcBit = 31;            // device: clock module not answering
constexpr int kSupplyMissingBit = 30;  // device: no 24 V supply
constexpr int kSupplyLowBit = 29;      // device: 24 V supply too low
constexpr int kEepromBit = 28;         // device: EEPROM not answering
static_assert(kMaxPumps * kConds <= kEepromBit, "pump bits below the device bits");
struct DeviceCond {
    int bit;
    const char* code;  // history code string
};
constexpr DeviceCond kDeviceConds[] = {{kRtcBit, "rtc_fault"},
                                       {kSupplyMissingBit, "supply_missing"},
                                       {kSupplyLowBit, "supply_low"},
                                       {kEepromBit, "eeprom_fault"}};
inline uint32_t cond_bit(int pump, Cond c) { return uint32_t(1u) << (pump * kConds + static_cast<int>(c)); }
uint32_t conditions(const Input& in);
const char* cond_code(Cond c);  // history code string

}  // namespace doser::alarms
