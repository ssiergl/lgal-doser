// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// LGAL Doser – entry point
//
// The order is safety-relevant: first the pump drivers are switched off, only then does anything
// else start. What every LGAL device does the same way are the steps of lgal/start.h.

#include <atomic>
#include <cstring>
#include <utility>

#include "doser/alarms.h"
#include "doser/backup_api.h"
#include "doser/dosing.h"
#include "doser/dosing_api.h"
#include "doser/eeprom.h"
#include "doser/engineering_api.h"
#include "doser/history.h"
#include "doser/history_api.h"
#include "doser/hwconfig.h"
#include "doser/hwtest_api.h"
#include "doser/motion.h"
#include "doser/mqtt_ha.h"
#include "doser/pins.h"
#include "doser/rtc_trim_adopt.h"
#include "doser/safe_init.h"
#include "doser/schedule_api.h"
#include "doser/schedule_core.h"
#include "doser/scheduler.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lgal/device.h"
#include "lgal/events.h"
#include "lgal/led.h"
#include "lgal/mqtt.h"
#include "lgal/ota.h"
#include "lgal/ota_manifest.h"
#include "lgal/settings.h"
#include "lgal/start.h"
#include "lgal/supply.h"
#include "lgal/sysapi.h"
#include "lgal/timesync.h"
#include "lgal/ws.h"
#include "nvs.h"
#include "webui/webui.h"

namespace {
constexpr const char* TAG = "main";

// The run state is kept in the EEPROM. Without 24 V it is off, not faulty.
bool eeprom_ok() { return doser::eeprom::ok() || lgal::supply::state() == lgal::supply::State::Missing; }

// Alarm input from the pump, schedule and clock state (doser/alarms.h)
doser::alarms::Input alarm_input(const lgal::timesync::Status& ts) {
    doser::alarms::Input in;
    const auto supply = lgal::supply::state();
    in.supply_missing = supply == lgal::supply::State::Missing;
    in.supply_low = supply == lgal::supply::State::Low;
    // without 24 V the clock module is off, not faulty
    in.rtc_ok = ts.rtc_ok || in.supply_missing;
    in.eeprom_ok = eeprom_ok();
    in.clock_valid = ts.valid;
    const int32_t today = doser::scheduler::today();
    const auto eng = doser::dosing::engineering();
    for (int i = 0; i < doser::kMaxPumps; ++i) {
        const auto d = doser::dosing::status(i);
        const auto s = doser::scheduler::status(i);
        auto& a = in.pumps[i];
        a.active = doser::hwconfig::fitted(i) && d.settings.mode != doser::dose::Mode::Disabled;
        a.fault = d.last_result && std::strcmp(d.last_result, "fault") == 0;
        a.dose_alarm = s.dose_alarm;
        a.limit_hit_today = today >= 0 && s.last_skip_reason && std::strcmp(s.last_skip_reason, "daily_limit") == 0 &&
                            doser::sched::day_of(doser::scheduler::to_local(s.last_skip_at)) == today;
        a.tracked = d.settings.capacity_ul > 0;
        a.empty = d.state.remaining_ul <= 0;
        a.low_days = doser::dose::low_days(d.settings, eng);
        a.remaining_days = s.remaining_days;
        if (eng.tube_life_h) a.tube_percent = static_cast<float>(d.state.tube_ms) / 36000.0f / eng.tube_life_h;
    }
    return in;
}

// History entries when an alarm condition starts or ends. Conditions already
// present at boot were logged before the restart; without a valid clock
// record() drops.
void log_alarm_changes(uint64_t now) {
    using doser::alarms::Cond;
    namespace history = doser::history;
    static bool first = true;
    static uint64_t prev = 0;
    if (first) {
        first = false;
        prev = now;
        return;
    }
    const uint64_t started = now & ~prev, ended = prev & ~now;
    prev = now;
    for (const auto& [bits, kind] : {std::pair{started, history::Kind::Alarm}, std::pair{ended, history::Kind::AlarmEnd}}) {
        if (!bits) continue;
        for (const auto& d : doser::alarms::kDeviceConds)
            if (bits >> d.bit & 1) history::note(kind, -1, history::Source::None, d.code);
        for (int i = 0; i < doser::kMaxPumps; ++i)
            for (int c = 0; c < doser::alarms::kConds; ++c) {
                const auto cond = static_cast<Cond>(c);
                if (doser::alarms::logged(cond) && (bits & doser::alarms::cond_bit(i, cond)))
                    history::note(kind, i, history::Source::None, doser::alarms::cond_code(cond));
            }
    }
}

// "1.2.3" -> 10203 for the history (0 = not a version)
int32_t version_value(const char* s) {
    lgal::ota::Version v;
    if (!lgal::ota::parse_version(s, &v) || v.major > 9999 || v.minor > 99 || v.patch > 99) return 0;
    return static_cast<int32_t>(v.major * 10000 + v.minor * 100 + v.patch);
}

// Start of the device and a changed firmware for the history, as soon as the
// clock is valid (from the RTC right away, else after the first time sync)
void log_boot(const lgal::timesync::Status& ts) {
    namespace history = doser::history;
    static bool done = false;
    if (done || !ts.valid || !history::ready()) return;
    done = true;
    history::Event e;
    e.utc = static_cast<uint32_t>(ts.utc - esp_timer_get_time() / 1000000);
    e.kind = history::Kind::System;
    e.code = history::code_of("boot");
    e.value = static_cast<int32_t>(esp_reset_reason());
    history::record(e);
    if (lgal::start::emergency()) {
        e.code = history::code_of("emergency");
        e.value = 0;
        history::record(e);
    }

    const char* version = esp_app_get_description()->version;
    nvs_handle_t h;
    if (nvs_open("doser", NVS_READWRITE, &h) != ESP_OK) return;
    char last[32] = "";
    size_t len = sizeof(last);
    const bool known = nvs_get_str(h, "fw", last, &len) == ESP_OK;
    if (!known || std::strcmp(last, version) != 0) {
        if (known) {  // not on the very first start
            e.utc = 0;
            e.code = history::code_of("updated");
            e.value = version_value(version);
            e.done_ul = static_cast<uint32_t>(version_value(last));
            history::record(e);
            ESP_LOGI(TAG, "Firmware changed: %s -> %s", last, version);
        }
        nvs_set_str(h, "fw", version);
        nvs_commit(h);
    }
    nvs_close(h);
}

// Changes in the core (network, MQTT, device settings, password, keys)
void log_core_event(const char* code, lgal::events::By by, int32_t value) {
    namespace history = doser::history;
    const history::Source src = by == lgal::events::By::ApiKey    ? history::Source::Api
                                : by == lgal::events::By::Browser ? history::Source::Manual
                                                                  : history::Source::None;
    history::note(history::Kind::System, -1, src, code, 0, 0, value);
}

std::atomic<bool> s_restarting{false};  // a restart was requested (prepare_restart)

// Why no job may start now (start guard of the dosing engine), nullptr = free
const char* start_blocked() {
    switch (lgal::supply::state()) {  // State::None without sense input
        case lgal::supply::State::Missing: return "supply_missing";
        case lgal::supply::State::Low: return "supply_low";
        default: break;
    }
    // An update was accepted: a download locks the pumps only once the connection to the file
    // stands, but no job may start before that either (a scheduled dose waits as in the lock).
    // The same before a requested restart.
    return lgal::ota::in_progress() || s_restarting ? "locked" : nullptr;
}

// The run state of the pumps and schedules into its copy in NVS, for a start at which the EEPROM does
// not answer. true = it had changed since the last time.
bool copy_run_state() {
    const bool pumps = doser::dosing::copy_state(), plans = doser::scheduler::copy_state();
    return pumps || plans;
}

// That copy follows a change at once, but at most every 10 min (flash wear) and not while a pump runs,
// whose end changes the state again
void watch_run_state() {
    constexpr int64_t kIntervalUs = 10 * 60 * 1000000;
    static int64_t next = kIntervalUs;  // the first one 10 min after the start
    const int64_t now = esp_timer_get_time();
    if (now >= next && !doser::dosing::busy() && copy_run_state()) next = now + kIntervalUs;
}

// Before a requested restart (maintenance page, fitted pumps): no new job starts (a scheduled
// dose runs after the restart), running ones stop as with the stop button, so that the amount
// not pumped is credited and the history records them; then their entries are written. After
// 2 s the device restarts anyway, as at a power cut.
void prepare_restart() {
    s_restarting = true;
    doser::dosing::stop_all();
    for (int i = 0; i < 40 && doser::dosing::busy(); ++i) vTaskDelay(pdMS_TO_TICKS(50));
    if (doser::dosing::busy()) ESP_LOGW(TAG, "Restart: a pump is still running");
    if (!doser::history::flush(500)) ESP_LOGW(TAG, "Restart: history entries still queued");
    copy_run_state();
}

// Before a factory reset (button held 10 s, maintenance page): all pumps stop, no new move starts,
// and the EEPROM is cleared (run state of the doses and schedules). The core then erases its NVS and
// the data partition and restarts, with the network: the setup Wi-Fi opens then.
void prepare_factory_reset() {
    ESP_LOGW(TAG, "Factory reset: stopping pumps, clearing EEPROM");
    s_restarting = true;
    doser::motion::lock(true);
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!doser::eeprom::present()) return;
    const esp_err_t err = doser::eeprom::erase();
    if (err != ESP_OK) ESP_LOGE(TAG, "EEPROM erase: %s", esp_err_to_name(err));
}

// 24 V supply (board with sense input): false = missing at the start. The pump drivers are among what
// then stays off, see lgal/start.h.
bool check_supply() {
    lgal::start::Supply cfg;
    cfg.limits = doser::pins::kSupplyLimits;
    // an older board leaves the pin open: it is never touched there
    cfg.measured = lgal::device::board_rev() >= doser::pins::kSupplySenseRev;
    // while running (only with USB power next to it): pumps stop, drivers off
    cfg.lost = [] {
        doser::motion::lock(true, doser::motion::LockBy::Supply);
        doser::release_driver_enable();
    };
    if (lgal::start::check_supply(cfg)) return true;
    doser::release_driver_enable();
    return false;
}

void update_status_led() {
    using lgal::led::State;
    const auto ts = lgal::timesync::status();
    // alarms every 2 s (the schedule status computes the remaining days)
    static doser::alarms::Output al;
    static int tick = 0;
    if (tick++ % 4 == 0) {
        const auto in = alarm_input(ts);
        al = doser::alarms::evaluate(in);
        const uint64_t conditions = doser::alarms::conditions(in);
        log_alarm_changes(conditions);
        log_boot(ts);
        doser::mqtt_ha::set_alarms(al.critical, al.warning, conditions);
        if (lgal::supply::present()) doser::mqtt_ha::set_supply(lgal::supply::millivolts() / 1000.0f);
    }
    lgal::led::set(State::Active, doser::motion::any_running());
    lgal::led::set(State::Service, doser::dosing::service());
    lgal::start::status_light(al.critical, al.warning);
}

// powered = false: no 24 V, RTC, EEPROM and drivers are not touched (the
// dosing engine then keeps its state in NVS and does not start jobs)
void init_hardware(bool powered) {
    // stored parameters (current, microsteps) or defaults
    doser::motion::PumpConfig pumps[doser::kMaxPumps];
    doser::hwconfig::load(pumps);

    if (powered) {
        // I²C: RTC + EEPROM (absence does not abort startup)
        lgal::start::clock_module();
        doser::eeprom::init();

        const esp_err_t err = doser::motion::init(pumps, doser::hwconfig::fitted_mask());
        if (err != ESP_OK) ESP_LOGE(TAG, "Pump hardware not ready: %s", esp_err_to_name(err));
    }

    // Dosing engine: load settings (NVS) and run state (EEPROM)
    if (doser::dosing::init() != ESP_OK) ESP_LOGE(TAG, "Dosing engine not ready");
}

// Do the tasks run that make the pumps dose? Whether the drivers answer is another matter: that
// depends on the hardware and is an alarm. Without 24 V the motion layer is not started.
bool dosing_runs(bool powered) {
    for (const char* name : {doser::motion::kTask, doser::dosing::kTask, doser::scheduler::kTask}) {
        if (!powered && name == doser::motion::kTask) continue;
        const TaskHandle_t t = xTaskGetHandle(name);
        if (t && esp_task_wdt_status(t) == ESP_OK) continue;
        ESP_LOGE(TAG, "Task %s does not run", name);
        return false;
    }
    return true;
}

// An update and the way back to the previous firmware wait for the pumps and lock them
void init_updates() {
    lgal::ota::set_guard([](std::string& reason) {
        if (doser::motion::any_running() || doser::dosing::busy()) {
            reason = "pump_running";
            return false;
        }
        return true;
    });
    lgal::ota::set_lock_hook([](bool locked) {
        doser::motion::lock(locked, doser::motion::LockBy::Ota);
        if (locked) copy_run_state();  // the restart after it does not come through prepare_restart()
    });
}

// What needs the network: MQTT and the web server with its pages
void start_services() {
    lgal::ota::set_change_hook(doser::mqtt_ha::update_changed);

    doser::mqtt_ha::init();
    if (lgal::mqtt::init() != ESP_OK) ESP_LOGE(TAG, "MQTT not available");

    const httpd_handle_t server = lgal::start::web_server();
    if (!server) return;
    lgal::mqtt::register_handlers(server);
    lgal::ws::register_handlers(server);
    webui::add_texts();
    doser::hwtest::register_handlers(server);
    doser::dosing_api::register_handlers(server);
    doser::schedule_api::register_handlers(server);
    doser::history_api::register_handlers(server);
    doser::backup_api::register_handlers(server);
    doser::engineering::register_handlers(server);
    lgal::sysapi::add_info([](lgal::Json& j) { j.kv("eeprom_ok", eeprom_ok()); });
}
}  // namespace

extern "C" void app_main(void) {
    // 1. Safe hardware state: drivers OFF, STEP LOW
    doser::safe_init();

    // 2. Light, log, settings, names, sign-in
    lgal::start::basics();
    lgal::events::set_hook(log_core_event);
    // event history on the LittleFS partition
    if (doser::history::init() != ESP_OK) ESP_LOGE(TAG, "History not available");

    // 3. 24 V supply (board v1.1), pumps, RTC (drivers stay off until a move starts)
    doser::dosing::set_start_guard(start_blocked);
    lgal::settings::set_factory_reset_hook(prepare_factory_reset);
    lgal::sysapi::set_restart_hook(prepare_restart);
    const bool powered = check_supply();
    init_hardware(powered);

    // 4. Network and time. Without a network (it does not start, emergency mode) the device goes on dosing
    const bool online = lgal::start::network();
    doser::adopt_rtc_trim();
    lgal::start::time_sync();
    doser::dosing::settle_interrupted();  // a dose that a power cut ended: needs the clock
    // Schedules: needs the dosing engine and the time zone
    if (doser::scheduler::init() != ESP_OK) ESP_LOGE(TAG, "Scheduler not ready");

    // 5. Updates, MQTT, web server. A new image only counts as valid once it can dose and the device is
    // reachable.
    init_updates();
    if (online) start_services();
    lgal::start::confirm_update([powered] { return dosing_runs(powered); });

    // 6. Button: 3 s = setup AP, 10 s = factory reset
    lgal::start::watch_button();
    lgal::start::ready();

    for (uint32_t i = 0;; ++i) {
        lgal::start::poll(doser::dosing::busy());
        update_status_led();
        watch_run_state();
        if (i % 120 == 0 && !eeprom_ok()) doser::eeprom::recheck();  // every minute
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
