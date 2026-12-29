// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// MQTT topics, Home Assistant discovery and command parsing (M6). Pure
// logic, host-tested (tests/host/test_ha.cpp); mqtt_ha.cpp feeds it.
//
// Topics below the base topic <b>:
//   <b>/status                online | offline (retained, last will)
//   <b>/state                 {"critical","warning","conditions":[...],"supply_v"?}
//   <b>/pump/<n>/state        {"activity","total_ml","planned_ml","remaining_ml",
//                              "since_empty_ml","days","next","schedule","amount_ml",
//                              "tube_h","last"}
//   <b>/update                {"installed_version","latest_version","release_url"?,
//                              "in_progress","update_percentage"} (update entity)
//   commands (only with "control" enabled):
//   <b>/pump/<n>/dose/set     "PRESS" = stored amount, or an amount in ml ("2.5")
//   <b>/pump/<n>/amount/set   amount in ml for "PRESS"
//   <b>/pump/<n>/schedule/set ON | OFF (mode auto / manual only)
//   <b>/pump/<n>/stop/set     any payload: stop the pump (as its stop button)
//   <b>/update/set            "install": newer release of the update source
// Discovery: one retained device message <prefix>/device/<id>/config with
// all entities. Entities that do not apply (control off) are sent with the
// platform only, which removes them in Home Assistant. The "stop all" button
// of firmware up to 0.1.2 is always sent so, to remove it.

#include <cstdint>
#include <string>

#include "doser/limits.h"
#include "lgal/json.h"

namespace doser::ha {

constexpr int kPumps = kMaxPumps;

struct DeviceInfo {
    std::string id;       // "lgal_doser_eeff" (unique, object id)
    std::string name;     // device name in Home Assistant
    std::string model = "LGAL Doser";  // model of the board ("LGAL Doser 5")
    std::string firmware;
    std::string url;      // configuration URL, "" = none
    std::string base;     // base topic
    bool german = false;  // entity names in German
    bool control = false;
    bool update_source = false;   // firmware update entity (update source set)
    bool supply = false;          // 24 V sense input (board v1.1): diagnostic voltage sensor
    bool unfitted[kPumps] = {};   // channel population: pumps that are not fitted are removed
    std::string pump_names[kPumps];  // "" = "Pumpe n" / "Pump n"
};

std::string discovery_topic(const std::string& prefix, const std::string& id);
void write_discovery(lgal::Json& j, const DeviceInfo& d);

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

struct DeviceState {
    bool critical = false;
    bool warning = false;
    uint64_t conditions = 0;  // alarms::conditions() bits
    float supply_v = -1.0f;   // 24 V supply in V, < 0 = no sense input (key left out)
};
void write_device_state(lgal::Json& j, const DeviceState& s);

// Firmware update entity. latest = installed unless a newer release is
// known, so Home Assistant only offers real updates.
struct UpdateState {
    std::string installed;
    std::string latest;      // "" = none known
    bool available = false;  // latest is newer
    std::string notes;       // release page, "" = none
    bool in_progress = false;
    int percent = -1;        // -1 = unknown
};
void write_update_state(lgal::Json& j, const UpdateState& s);

// "2026-11-07T07:00:00+00:00"
void fmt_iso_utc(int64_t utc, char (&out)[26]);

enum class Cmd : uint8_t { None, Dose, Amount, Schedule, Stop, Install };
struct Command {
    Cmd cmd = Cmd::None;
    int pump = -1;      // 0..4
    bool press = false; // dose: use the stored amount
    uint32_t ul = 0;    // dose/amount
    bool on = false;    // schedule: mode auto (ON) or manual only (OFF)
};
constexpr uint32_t kMaxCommandUl = 1000000;  // 1 l: plausibility only, dosing checks the limits
// Topic and payload as received (not terminated). false = not ours, invalid
// or retained: a command kept by the broker would run again after every
// connect (a dose, a stop, an update), so only live ones count.
bool parse_command(const std::string& base, const char* topic, int topic_len, const char* data, int data_len,
                   bool retained, Command* out);
// Amount "2.5" (ml, up to 3 decimals) -> µl; false if not a number in 0 < x <= kMaxCommandUl
bool parse_ml(const char* s, int len, uint32_t* ul);

// What "PRESS" doses per pump, as stored
struct Amounts {
    uint32_t ul[kPumps] = {1000, 1000, 1000, 1000, 1000};
};
bool valid(const Amounts& a);  // what amount/set can give

}  // namespace doser::ha
