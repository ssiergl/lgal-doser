// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host tests for the status LED alarms and the night mode window.
#include <cstdio>
#include <string>
#include <vector>

#include "doser/alarms.h"
#include "lgal/led_night.h"

using namespace doser;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_fail;                                                        \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                    \
    } while (0)

static alarms::Output eval_one(const alarms::Pump& p, bool rtc_ok = true, bool clock_valid = true) {
    alarms::Input in;
    in.pumps[2] = p;
    in.rtc_ok = rtc_ok;
    in.clock_valid = clock_valid;
    return alarms::evaluate(in);
}

static void test_device() {
    std::printf("Alarms: 24 V supply and EEPROM\n");
    alarms::Input in;
    in.supply_missing = true;
    auto o = alarms::evaluate(in);
    CHECK(o.critical && !o.warning);
    CHECK(alarms::conditions(in) == (uint64_t(1) << alarms::kSupplyMissingBit));
    in = {};
    in.supply_low = true;
    o = alarms::evaluate(in);
    CHECK(!o.critical && o.warning);
    CHECK(alarms::conditions(in) == (uint64_t(1) << alarms::kSupplyLowBit));
    // the EEPROM: a warning, the run state is kept in NVS meanwhile
    in = {};
    in.eeprom_ok = false;
    o = alarms::evaluate(in);
    CHECK(!o.critical && o.warning);
    CHECK(alarms::conditions(in) == (uint64_t(1) << alarms::kEepromBit));
    // device bits stay clear of the pump bits
    in = {};
    for (auto& p : in.pumps) {
        p.tracked = true;
        p.remaining_days = 0.0f;
        p.empty = true;
        p.tube_percent = 100.0f;
        p.dose_alarm = "missed";
    }
    const uint64_t pumps = alarms::conditions(in);
    for (const auto& d : alarms::kDeviceConds) CHECK(!(pumps >> d.bit & 1));
    CHECK(pumps & alarms::cond_bit(4, alarms::Cond::DoseMissed));  // highest pump bit is set
}

// A dose that did not run: red for a technical reason, yellow for one that was missed, nothing for
// what has an alarm of its own or was intended
static void test_dose() {
    std::printf("Alarms: doses that did not run\n");
    using alarms::Cond;
    using alarms::Level;
    struct Case {
        const char* reason;
        Level level;
        Cond cond;
    };
    for (const Case& c : {
             Case{nullptr, Level::None, {}},
             Case{"success", Level::None, {}},
             Case{"aborted", Level::None, {}},
             Case{"daily_limit", Level::None, {}},
             Case{"container_empty", Level::None, {}},
             Case{"pump_disabled", Level::None, {}},
             Case{"pump_manual_only", Level::None, {}},
             Case{"missed", Level::Warning, Cond::DoseMissed},
             Case{"interrupted", Level::Warning, Cond::DoseMissed},
             Case{"collision_lock", Level::Warning, Cond::DoseMissed},
             Case{"delay_timeout", Level::Warning, Cond::DoseMissed},
             Case{"locked", Level::Warning, Cond::DoseMissed},
             Case{"pump_busy", Level::Warning, Cond::DoseMissed},
             Case{"dose_too_small", Level::Warning, Cond::DoseMissed},
             Case{"dose_too_large", Level::Warning, Cond::DoseMissed},
             Case{"driver_unavailable", Level::Critical, Cond::Driver},
             Case{"fault", Level::Critical, Cond::DoseFailed},
             Case{"supply_missing", Level::Critical, Cond::DoseFailed},
             Case{"supply_low", Level::Critical, Cond::DoseFailed},
             Case{"time_invalid", Level::Critical, Cond::DoseFailed},
             Case{"other", Level::Critical, Cond::DoseFailed},  // a code of a newer firmware
         }) {
        CHECK(alarms::dose_level(c.reason) == c.level);
        alarms::Input in;
        in.pumps[3].dose_alarm = c.reason;
        const auto o = alarms::evaluate(in);
        CHECK(o.critical == (c.level == Level::Critical) && o.warning == (c.level == Level::Warning));
        CHECK(alarms::conditions(in) == (c.level == Level::None ? 0 : alarms::cond_bit(3, c.cond)));
        in.pumps[3].active = false;
        CHECK(!alarms::evaluate(in).critical && !alarms::evaluate(in).warning && !alarms::conditions(in));
    }
    // the dose is in the history already, a driver that does not answer is not
    for (const Cond c : {Cond::ContainerLow, Cond::TubeWorn, Cond::ContainerEmpty, Cond::Driver}) CHECK(alarms::logged(c));
    CHECK(!alarms::logged(Cond::DoseFailed) && !alarms::logged(Cond::DoseMissed));
    CHECK(std::string(alarms::cond_code(Cond::Driver)) == "driver_unavailable");
    CHECK(std::string(alarms::cond_code(Cond::DoseFailed)) == "dose_failed");
    CHECK(std::string(alarms::cond_code(Cond::DoseMissed)) == "dose_missed");
}

static void test_alarms() {
    std::printf("Alarms\n");
    alarms::Pump p;
    auto o = eval_one(p);
    CHECK(!o.critical && !o.warning);

    // critical
    p = {};
    p.fault = true;
    CHECK(eval_one(p).critical);
    p = {};
    p.limit_hit_today = true;
    CHECK(eval_one(p).critical);
    o = eval_one(alarms::Pump{}, false);
    CHECK(o.critical && !o.warning);

    // warning: container lasts fewer days than the alarm threshold, only when tracked
    p = {};
    p.tracked = true;
    p.remaining_days = 3.9f;
    o = eval_one(p);
    CHECK(o.warning && !o.critical);
    p.remaining_days = 4.0f;
    CHECK(!eval_one(p).warning);
    p.low_days = 5.0f;  // own threshold
    CHECK(eval_one(p).warning);
    p.low_days = 0.0f;  // off
    p.remaining_days = 0.1f;
    CHECK(!eval_one(p).warning);
    p.low_days = 4.0f;
    p.remaining_days = -1.0f;  // unknown (no schedule)
    CHECK(!eval_one(p).warning);
    p = {};  // not tracked: no warning
    p.remaining_days = 0.5f;
    CHECK(!eval_one(p).warning);

    // empty container: critical, and almost empty as well; only when tracked
    p = {};
    p.tracked = true;
    p.empty = true;
    p.remaining_days = 0.0f;
    o = eval_one(p);
    CHECK(o.critical && o.warning);
    p.remaining_days = -1.0f;  // no schedule: still both
    o = eval_one(p);
    CHECK(o.critical && o.warning);
    p.low_days = 0.0f;  // "almost empty" off: empty stays an alarm
    o = eval_one(p);
    CHECK(o.critical && !o.warning);
    p = {};
    p.empty = true;  // not tracked: nothing
    o = eval_one(p);
    CHECK(!o.critical && !o.warning);

    // tube lifetime, no valid time
    p = {};
    p.tube_percent = 99.9f;
    CHECK(!eval_one(p).warning);
    p.tube_percent = 100.0f;
    CHECK(eval_one(p).warning);
    o = eval_one(alarms::Pump{}, true, false);
    CHECK(o.warning && !o.critical);

    // disabled pumps are ignored completely
    p = {};
    p.active = false;
    p.fault = p.limit_hit_today = true;
    p.tracked = true;
    p.remaining_days = 0.0f;
    p.tube_percent = 200.0f;
    o = eval_one(p);
    CHECK(!o.critical && !o.warning);

    // any pump counts
    alarms::Input in;
    in.pumps[4].fault = true;
    in.pumps[0].tube_percent = 150.0f;
    o = alarms::evaluate(in);
    CHECK(o.critical && o.warning);
}

static void test_night() {
    std::printf("Night mode\n");
    using lgal::led::in_window;
    // same day window
    CHECK(!in_window(8 * 60, 12 * 60, 8 * 60 - 1));
    CHECK(in_window(8 * 60, 12 * 60, 8 * 60));
    CHECK(in_window(8 * 60, 12 * 60, 12 * 60 - 1));
    CHECK(!in_window(8 * 60, 12 * 60, 12 * 60));
    // over midnight
    CHECK(in_window(22 * 60, 7 * 60, 22 * 60));
    CHECK(in_window(22 * 60, 7 * 60, 23 * 60 + 59));
    CHECK(in_window(22 * 60, 7 * 60, 0));
    CHECK(in_window(22 * 60, 7 * 60, 7 * 60 - 1));
    CHECK(!in_window(22 * 60, 7 * 60, 7 * 60));
    CHECK(!in_window(22 * 60, 7 * 60, 12 * 60));
    // empty window, invalid minutes
    CHECK(!in_window(600, 600, 600));
    CHECK(!in_window(22 * 60, 7 * 60, -1));
    CHECK(!in_window(22 * 60, 7 * 60, 1440));

    lgal::led::NightMode n;
    CHECK(lgal::led::valid(n));
    CHECK(lgal::led::idle_brightness(n, 23 * 60) == 100);  // off by default
    n.enabled = true;
    n.brightness = 15;
    CHECK(lgal::led::idle_brightness(n, 23 * 60) == 15);
    CHECK(lgal::led::idle_brightness(n, 12 * 60) == 100);
    CHECK(lgal::led::idle_brightness(n, -1) == 100);  // no valid time: full
    n.brightness = 0;
    CHECK(lgal::led::idle_brightness(n, 3 * 60) == 0);

    n.start_min = 1440;
    CHECK(!lgal::led::valid(n));
    n.start_min = 0;
    n.brightness = 101;
    CHECK(!lgal::led::valid(n));
}

static void test_conditions() {
    std::printf("Alarm conditions\n");
    alarms::Input in;
    CHECK(alarms::conditions(in) == 0);
    in.rtc_ok = false;
    in.pumps[0].tracked = true;
    in.pumps[0].remaining_days = 1.0f;
    in.pumps[2].tracked = true;
    in.pumps[2].remaining_days = 2.0f;
    in.pumps[4].tube_percent = 120.0f;
    in.pumps[3].fault = true;  // logged as dose result, no condition
    const uint64_t m = alarms::conditions(in);
    CHECK(m == ((uint64_t(1) << alarms::kRtcBit) | alarms::cond_bit(0, alarms::Cond::ContainerLow) |
                alarms::cond_bit(2, alarms::Cond::ContainerLow) | alarms::cond_bit(4, alarms::Cond::TubeWorn)));
    in.pumps[0].active = false;
    CHECK(!(alarms::conditions(in) & alarms::cond_bit(0, alarms::Cond::ContainerLow)));
    CHECK(std::string(alarms::cond_code(alarms::Cond::ContainerLow)) == "container_low");

    // empty: both conditions at once, they end together on refill
    in = {};
    in.pumps[1].tracked = true;
    in.pumps[1].empty = true;
    in.pumps[1].remaining_days = 0.0f;
    CHECK(alarms::conditions(in) ==
          (alarms::cond_bit(1, alarms::Cond::ContainerLow) | alarms::cond_bit(1, alarms::Cond::ContainerEmpty)));
    in.pumps[1].empty = false;
    in.pumps[1].remaining_days = 30.0f;
    CHECK(alarms::conditions(in) == 0);
    CHECK(std::string(alarms::cond_code(alarms::Cond::ContainerEmpty)) == "container_empty");
}

// The names in MQTT: the device first, then pump by pump
static void test_condition_codes() {
    std::printf("Alarm conditions: names in MQTT\n");
    using alarms::Cond;
    using alarms::cond_bit;
    using Codes = std::vector<std::string>;
    CHECK(alarms::condition_codes(0).empty());
    CHECK(alarms::condition_codes((uint64_t(1) << alarms::kRtcBit) | cond_bit(0, Cond::ContainerLow) |
                                  cond_bit(4, Cond::TubeWorn) | cond_bit(4, Cond::ContainerLow) |
                                  cond_bit(4, Cond::ContainerEmpty)) ==
          Codes({"rtc_fault", "pump1_container_low", "pump5_container_low", "pump5_tube_worn", "pump5_container_empty"}));
    uint64_t device = 0;
    for (const auto& d : alarms::kDeviceConds) device |= uint64_t(1) << d.bit;
    CHECK(alarms::condition_codes(device) == Codes({"rtc_fault", "supply_missing", "supply_low", "eeprom_fault"}));
    CHECK(alarms::condition_codes(cond_bit(1, Cond::Driver) | cond_bit(3, Cond::DoseMissed) |
                                  cond_bit(4, Cond::DoseFailed)) ==
          Codes({"pump2_driver_unavailable", "pump4_dose_missed", "pump5_dose_failed"}));
}

int main() {
    test_alarms();
    test_device();
    test_dose();
    test_conditions();
    test_condition_codes();
    test_night();
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
