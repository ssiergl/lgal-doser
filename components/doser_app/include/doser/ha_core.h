// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// The pumps in Home Assistant over MQTT: entities, states and commands (M6). Pure logic, host-tested
// (tests/host/test_ha.cpp); mqtt_ha.cpp feeds it. What every device has (alarm, warning, supply
// voltage, update of the firmware) and the way of the messages: lgal/ha.h.
//
// Topics below the base topic <b>:
//   <b>/pump/<n>/state        {"activity","total_ml","planned_ml","remaining_ml",
//                              "since_empty_ml","days","next","schedule","amount_ml",
//                              "tube_h","last"}
//   commands (only with "control" enabled):
//   <b>/pump/<n>/dose/set     "PRESS" = stored amount, or an amount in ml ("2.5")
//   <b>/pump/<n>/amount/set   amount in ml for "PRESS"
//   <b>/pump/<n>/schedule/set ON | OFF (mode auto / manual only)
//   <b>/pump/<n>/stop/set     any payload: stop the pump (as its stop button)
// Entities that do not apply (control off, pump not fitted) are announced as gone, which removes
// them in Home Assistant. So is always the "stop all" button of firmware up to 0.1.2.

#include <cstdint>
#include <string>
#include <string_view>

#include "doser/limits.h"
#include "lgal/ha_core.h"
#include "lgal/json.h"

namespace doser::ha {

constexpr int kPumps = kMaxPumps;

struct Pump {
    bool fitted = true;  // channel population
    std::string name;    // "" = "Pumpe n" / "Pump n"
};
void add_entities(lgal::ha::Entities& e, const Pump (&pumps)[kPumps]);

struct PumpState {
    const char* activity = "idle";
    uint64_t total_ul = 0;
    uint32_t planned_ul = 0;
    bool tracked = false;        // container size known
    int32_t remaining_ul = 0;    // below 0: amount since the container was empty
    float days = -1.0f;          // < 0 = unknown
    bool has_next = false;
    int64_t next_utc = 0;
    bool automatic = false;      // mode auto: the schedule runs
    uint32_t amount_ul = 0;
    float tube_h = 0.0f;         // tube operating hours
    const char* last = nullptr;  // result of the last job
};
void write_pump_state(lgal::Json& j, const PumpState& s);

enum class Cmd : uint8_t { None, Dose, Amount, Schedule, Stop };
struct Command {
    Cmd cmd = Cmd::None;
    int pump = -1;      // 0..4
    bool press = false; // dose: use the stored amount
    uint32_t ul = 0;    // dose/amount
    bool on = false;    // schedule: mode auto (ON) or manual only (OFF)
};
inline constexpr char kCommands[] = "pump/+/+/set";  // topics of the commands below the base topic
constexpr uint32_t kMaxCommandUl = 1000000;  // 1 l: plausibility only, dosing checks the limits
// topic without the base topic; false = no command of the doser, or not a valid one
bool parse_command(std::string_view topic, std::string_view payload, Command* out);
// Amount "2.5" (ml, up to 3 decimals) -> µl; false if not a number in 0 < x <= kMaxCommandUl
bool parse_ml(std::string_view s, uint32_t* ul);

// What "PRESS" doses per pump, as stored
struct Amounts {
    uint32_t ul[kPumps] = {1000, 1000, 1000, 1000, 1000};
};
bool valid(const Amounts& a);  // what amount/set can give

}  // namespace doser::ha
