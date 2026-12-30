// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Alarm and warning of the status LED from the pump state (functional spec
// chapter 10). Pure logic, host-tested; main.cpp collects the input.
//   critical (prio 1, red fast): container empty (tracked, 0 ml left), a
//            scheduled dose skipped today because of the daily limit, driver
//            fault, a dose that failed for a technical reason, clock module
//            not answering, no 24 V supply (board with sense input,
//            lgal/supply.h)
//   warning  (prio 6, yellow slow): container almost empty (lasts fewer days
//            than the pump's alarm threshold, default 4), a dose that was
//            missed, tube lifetime reached, no valid time, EEPROM not
//            answering, 24 V supply too low
// An empty container is also almost empty: both conditions hold at 0 ml and
// end together when it is refilled. Disabled pumps are ignored.

#include <cstdint>
#include <string>
#include <vector>

#include "doser/limits.h"

namespace doser::alarms {

// What it means that a dose did not run, or not to its end, by the reason (dosing::Status::dose_alarm):
// red for a technical one, yellow if the device was off, the dose waited too long or its amount does
// not fit. Nothing for one that has an alarm of its own (container, daily limit) or was intended.
enum class Level : uint8_t { None, Warning, Critical };
Level dose_level(const char* reason);
inline constexpr char kDriverUnavailable[] = "driver_unavailable";
// A driver that does not answer (or not take its configuration) for so long is an alarm, and a dose
// waits as long for it: after a disturbed line it is back within a second or two.
constexpr uint32_t kDriverSilentS = 30;

struct Pump {
    bool active = true;            // operating mode is not "disabled"
    bool fault = false;            // last job ended with a driver fault
    const char* dose_alarm = nullptr;  // scheduler::Status::dose_alarm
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

// Conditions for MQTT and the history. Faults and the daily limit are not among them.
enum class Cond : uint8_t { ContainerLow, TubeWorn, ContainerEmpty, Driver, DoseFailed, DoseMissed };
constexpr int kConds = 6;
constexpr int kRtcBit = 63;            // device: clock module not answering
constexpr int kSupplyMissingBit = 62;  // device: no 24 V supply
constexpr int kSupplyLowBit = 61;      // device: 24 V supply too low
constexpr int kEepromBit = 60;         // device: EEPROM not answering
static_assert(kMaxPumps * kConds <= kEepromBit, "pump bits below the device bits");
// The history gets an entry when a condition starts and when it ends. It has the dose that failed or
// was missed already.
constexpr bool logged(Cond c) { return c != Cond::DoseFailed && c != Cond::DoseMissed; }
struct DeviceCond {
    int bit;
    const char* code;  // history code string
};
constexpr DeviceCond kDeviceConds[] = {{kRtcBit, "rtc_fault"},
                                       {kSupplyMissingBit, "supply_missing"},
                                       {kSupplyLowBit, "supply_low"},
                                       {kEepromBit, "eeprom_fault"}};
inline uint64_t cond_bit(int pump, Cond c) { return uint64_t(1) << (pump * kConds + static_cast<int>(c)); }
uint64_t conditions(const Input& in);
const char* cond_code(Cond c);  // name in MQTT, for a logged one also the history code
// Names of all that hold, for MQTT: {"supply_low", "pump1_container_low"}
std::vector<std::string> condition_codes(uint64_t conditions);

}  // namespace doser::alarms
