// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/ha_core.h"

namespace doser::ha {

namespace {

// Entity names (German / English)
struct Names {
    const char* pump;  // "Pumpe" + number
    const char* state;
    const char* total;
    const char* planned;
    const char* remaining;
    const char* days;
    const char* next;
    const char* tube;
    const char* schedule;
    const char* amount;
    const char* dose;
    const char* stop;
    const char* since_empty;
};
constexpr Names kDe = {"Pumpe",       "Status",           "Dosiert gesamt",                "Geplant heute", "Vorrat",
                       "Reicht noch", "Nächste Dosierung", "Pumpenschlauch-Betriebsstunden", "Zeitplan",
                       "Dosiermenge", "Dosieren",         "Stoppen",                       "Seit leer"};
constexpr Names kEn = {"Pump",      "State",           "Total dosed", "Planned today", "Container", "Days left",
                       "Next dose", "Pump tube hours", "Schedule",    "Dose amount",   "Dose",      "Stop",
                       "Since empty"};

double ml(int64_t ul) { return static_cast<double>(ul) / 1000.0; }

void add_pump(lgal::ha::Entities& e, const Names& n, int p, const Pump& pump) {
    const std::string number = std::to_string(p + 1);
    const std::string label = pump.name.empty() ? n.pump + (" " + number) : pump.name;
    const std::string t = e.topic("pump/") + number + "/";
    const std::string state = t + "state";
    const bool on = pump.fitted;  // a pump that is not fitted has no entities
    const bool control = on && e.info().control;
    // Opens an entity and names it after the pump; nullptr = Home Assistant removes it
    const auto open = [&](const char* key, const char* platform, bool exists, const char* what) {
        lgal::Json* j = e.add("p" + number + "_" + key, platform, exists);
        if (j) j->kv("name", label + " " + what);
        return j;
    };

    if (auto* j = open("state", "sensor", on, n.state)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.activity }}").kv("device_class", "enum");
        j->arr("options").v("idle").v("dosing").v("priming").v("calibrating").v("draining").end();
        j->kv("icon", "mdi:pump").end();
    }
    if (auto* j = open("total", "sensor", on, n.total)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.total_ml }}");
        j->kv("unit_of_measurement", "mL").kv("device_class", "volume").kv("state_class", "total_increasing");
        j->kv("suggested_display_precision", 1).end();
    }
    // Home Assistant allows the device class volume only for totals (total,
    // total_increasing): planned today and since empty are plain measurements
    if (auto* j = open("planned", "sensor", on, n.planned)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.planned_ml }}");
        j->kv("unit_of_measurement", "mL").kv("state_class", "measurement");
        j->kv("suggested_display_precision", 1).end();
    }
    if (auto* j = open("remaining", "sensor", on, n.remaining)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.remaining_ml }}");
        j->kv("unit_of_measurement", "mL").kv("device_class", "volume_storage").kv("state_class", "measurement");
        j->kv("suggested_display_precision", 2).end();
    }
    // dosed (or skipped while paused) since the container was empty, 0 after refilling;
    // an aborted dose credits its rest, so it can drop: no total_increasing
    if (auto* j = open("since_empty", "sensor", on, n.since_empty)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.since_empty_ml }}");
        j->kv("unit_of_measurement", "mL").kv("state_class", "measurement");
        j->kv("suggested_display_precision", 2).end();
    }
    if (auto* j = open("days", "sensor", on, n.days)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.days }}");
        j->kv("unit_of_measurement", "d").kv("device_class", "duration").kv("state_class", "measurement");
        j->kv("suggested_display_precision", 1).end();
    }
    if (auto* j = open("next", "sensor", on, n.next))
        j->kv("state_topic", state).kv("value_template", "{{ value_json.next }}").kv("device_class", "timestamp").end();
    if (auto* j = open("tube", "sensor", on, n.tube)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.tube_h }}");
        j->kv("unit_of_measurement", "h").kv("device_class", "duration").kv("state_class", "total_increasing");
        j->kv("entity_category", "diagnostic").kv("suggested_display_precision", 1).kv("icon", "mdi:pipe").end();
    }
    if (auto* j = open("schedule", "switch", control, n.schedule)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.schedule }}");
        j->kv("command_topic", t + "schedule/set").kv("icon", "mdi:calendar-clock").end();
    }
    if (auto* j = open("amount", "number", control, n.amount)) {
        j->kv("state_topic", state).kv("value_template", "{{ value_json.amount_ml }}");
        j->kv("command_topic", t + "amount/set").kv("min", 0.01, 2).kv("max", 500.0, 1).kv("step", 0.01, 2);
        j->kv("mode", "box").kv("unit_of_measurement", "mL").end();
    }
    if (auto* j = open("dose", "button", control, n.dose))
        j->kv("command_topic", t + "dose/set").kv("payload_press", "PRESS").kv("icon", "mdi:water-plus").end();
    if (auto* j = open("stop", "button", control, n.stop))
        j->kv("command_topic", t + "stop/set").kv("payload_press", "PRESS").kv("icon", "mdi:stop-circle").end();
}

}  // namespace

void add_entities(lgal::ha::Entities& e, const Pump (&pumps)[kPumps]) {
    const Names& n = e.info().german ? kDe : kEn;
    for (int p = 0; p < kPumps; ++p) add_pump(e, n, p, pumps[p]);
    // "stop all" of firmware up to 0.1.2: removed, one pump stops at a time as in the web UI
    e.add("stop", "button", false);
}

void write_pump_state(lgal::Json& j, const PumpState& s) {
    j.obj().kv("activity", s.activity).kv("total_ml", ml(static_cast<int64_t>(s.total_ul)), 3);
    j.kv("planned_ml", ml(s.planned_ul), 3);
    // below 0 the container counts the amount since empty
    if (s.tracked) {
        j.kv("remaining_ml", ml(s.remaining_ul > 0 ? s.remaining_ul : 0), 2);
        j.kv("since_empty_ml", ml(s.remaining_ul < 0 ? -int64_t(s.remaining_ul) : 0), 2);
    } else {
        j.null("remaining_ml").null("since_empty_ml");
    }
    if (s.days >= 0) j.kv("days", static_cast<double>(s.days), 1);
    else j.null("days");
    if (s.has_next) j.kv("next", lgal::ha::iso_utc(s.next_utc));
    else j.null("next");
    j.kv("schedule", s.automatic ? "ON" : "OFF");
    j.kv("amount_ml", ml(s.amount_ul), 3).kv("tube_h", static_cast<double>(s.tube_h), 1);
    if (s.last) j.kv("last", s.last);
    else j.null("last");
    j.end();
}

bool parse_ml(std::string_view s, uint32_t* ul) {
    while (s.starts_with(' ')) s.remove_prefix(1);
    while (s.ends_with(' ')) s.remove_suffix(1);
    if (s.empty() || s.size() > 16) return false;
    uint64_t v = 0;
    int digits = 0, decimals = -1;
    for (const char c : s) {
        if (c == '.' || c == ',') {
            if (decimals >= 0) return false;
            decimals = 0;
            continue;
        }
        if (c < '0' || c > '9') return false;
        if (decimals >= 0 && ++decimals > 3) return false;
        v = v * 10 + uint64_t(c - '0');
        ++digits;
        if (v > uint64_t(kMaxCommandUl) * 1000) return false;
    }
    if (!digits) return false;
    for (int d = decimals < 0 ? 0 : decimals; d < 3; ++d) v *= 10;
    if (v == 0 || v > kMaxCommandUl) return false;
    *ul = static_cast<uint32_t>(v);
    return true;
}

bool valid(const Amounts& a) {
    for (const uint32_t ul : a.ul)
        if (ul == 0 || ul > kMaxCommandUl) return false;
    return true;
}

bool parse_command(std::string_view topic, std::string_view payload, Command* out) {
    // "pump/<n>/…", n one digit
    if (!topic.starts_with("pump/") || topic.size() < 7 || topic[6] != '/') return false;
    Command c;
    c.pump = topic[5] - '1';
    if (c.pump < 0 || c.pump >= kPumps) return false;
    topic.remove_prefix(7);
    if (topic == "dose/set") {
        c.cmd = Cmd::Dose;
        if (payload == "PRESS") c.press = true;
        else if (!parse_ml(payload, &c.ul)) return false;
    } else if (topic == "amount/set") {
        c.cmd = Cmd::Amount;
        if (!parse_ml(payload, &c.ul)) return false;
    } else if (topic == "schedule/set") {
        c.cmd = Cmd::Schedule;
        if (payload == "ON") c.on = true;
        else if (payload != "OFF") return false;
    } else if (topic == "stop/set") {
        c.cmd = Cmd::Stop;
    } else {
        return false;
    }
    *out = c;
    return true;
}

}  // namespace doser::ha
