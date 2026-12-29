// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Simulated hardware, clock and storage for the host simulations of the
// dosing engine and the scheduler. Header with definitions: include it in
// exactly one translation unit per test binary.

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "doser/dosing.h"
#include "doser/dosing_store.h"
#include "doser/history.h"
#include "doser/motion.h"
#include "freertos/task.h"
#include "lgal/timesync.h"

using namespace doser;

// ---------------------------------------------------------------------------
// Simulation
namespace sim {
int64_t now_us = 1000000;
constexpr int64_t kUtc0 = 1793968215;  // 2026-11-06 12:30:15 UTC at now_us = 0
bool time_valid = true;
int64_t utc_offset = 0;  // clock set back/forward (NTP correction)
TaskFunction_t task = nullptr;        // dosing engine (20 ms)
TaskFunction_t sched_task = nullptr;  // scheduler (1 s)
const char* tz = "CET-1CEST,M3.5.0,M10.5.0/3";

struct Motor {
    bool running = false;
    uint32_t position = 0, target = 0, sps = 0;
    double frac = 0;
    const char* fault = nullptr;
    uint32_t open_from = UINT32_MAX;  // from this step of a move on the driver reports an open coil
    std::vector<int32_t> moves;  // started moves (± steps)
    int fail_move = -1;          // the move with this index does not start (driver error)
    esp_err_t fail_err = ESP_FAIL;
    bool no_driver = false;      // the driver does not answer: no move starts
    uint32_t silent_ms = 0;      //   for so long, as the motion layer tells it
};
Motor motor[5];
bool locked = false;
int saves[5];
esp_err_t settings_err = ESP_OK;  // saving the settings fails (storage error)
esp_err_t eng_err = ESP_OK;       //   the engineering parameters
motion::PumpConfig config[5];     // driver configuration in effect
motion::PumpConfig hw_saved[5];   // as saved last (hwconfig)
int hw_saves[5];
esp_err_t hw_err = ESP_OK;      // saving the driver configuration fails
esp_err_t driver_err = ESP_OK;  // the driver does not answer when it is configured
float boot_ul_per_rev[5];         // calibration in the stored settings at the start
uint32_t boot_capacity_ul[5];     //   and the container size
dose::PumpState stored[5];
dose::RunningDose running[5];     // saved with it
uint8_t alarm[5];                 //   and the dose alarm (history code)
bool have_state[5];               // stored[] and running[] exist at the start
std::vector<history::Event> events;  // recorded history (utc 0 = "now" on the device)

void advance(int64_t dt_us) {
    now_us += dt_us;
    for (auto& m : motor) {
        if (!m.running) continue;
        m.frac += m.sps * dt_us / 1e6;
        const uint32_t add = static_cast<uint32_t>(m.frac);
        m.frac -= add;
        m.position = std::min(m.target, m.position + add);
        if (m.position >= m.target) m.running = false;
    }
}

// One tick of the engine (20 ms)
void tick() {
    advance(20000);
    run_once(task);
}

// Ticks until pump i is done (max. seconds)
bool run_until_idle(int i, double max_s = 600) {
    for (int64_t n = 0; n < max_s * 50; ++n) {
        tick();
        if (dosing::status(i).activity == dosing::Activity::Idle) return true;
    }
    return false;
}

int64_t utc() { return kUtc0 + now_us / 1000000 + utc_offset; }

// Jump the clock forward (device off or idle); nothing runs in between
void set_utc(int64_t t) {
    if (t > utc()) now_us = (t - kUtc0 - utc_offset) * 1000000;
}

bool moving() {
    for (const auto& m : motor)
        if (m.running) return true;
    return dosing::busy();  // status() would work out the amounts of today for every pump and tick
}

// Both tasks for `seconds`: 20 ms ticks while something moves, otherwise
// one-second steps (the scheduler runs once per simulated second)
void run_for(double seconds) {
    const int64_t end = now_us + static_cast<int64_t>(seconds * 1e6);
    int64_t last_sec = utc();
    while (now_us < end) {
        if (moving()) tick();
        else advance(std::min<int64_t>(1000000 - now_us % 1000000, end - now_us));
        if (utc() != last_sec) {
            last_sec = utc();
            if (sched_task) run_once(sched_task);
        }
    }
}

// Run until the given UTC (inclusive)
void run_until(int64_t t) { run_for(static_cast<double>(t - utc()) + 0.5); }

void reset() {
    for (auto& m : motor) m = Motor{};
    for (auto& c : config) c = motion::PumpConfig{};
    locked = false;
    time_valid = true;
    settings_err = eng_err = hw_err = driver_err = ESP_OK;
    events.clear();
}

// Last recorded event of a kind for pump (1-based), nullptr = none
const history::Event* last_event(history::Kind k, int pump) {
    for (auto it = events.rbegin(); it != events.rend(); ++it)
        if (it->kind == k && it->pump == pump) return &*it;
    return nullptr;
}
}  // namespace sim

namespace doser::history {
void record(const Event& e) { sim::events.push_back(e); }
bool flush(uint32_t) { return true; }
// newest first, like the store on the device
size_t query(const Filter& f, bool (*cb)(const Event&, void*), void* ctx) {
    size_t hits = 0;
    for (auto it = sim::events.rbegin(); it != sim::events.rend(); ++it) {
        if (!f.match(*it)) continue;
        ++hits;
        if (!cb(*it, ctx)) break;
    }
    return hits;
}
}  // namespace doser::history

// --- Stubs of the dependencies ----------------------------------------------
int64_t esp_timer_get_time() { return sim::now_us; }
BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t, void*, int, void*) {
    (std::strcmp(name, "sched") == 0 ? sim::sched_task : sim::task) = fn;
    return pdPASS;
}

namespace doser::motion {
esp_err_t run(int pump, const Move& m) {
    auto& s = sim::motor[pump];
    if (sim::locked || s.running) return ESP_ERR_INVALID_STATE;
    if (s.no_driver) return ESP_ERR_NOT_FOUND;
    if (s.fail_move == static_cast<int>(s.moves.size())) {
        s.fail_move = -1;
        return s.fail_err;
    }
    if (m.sps == 0 || m.sps > sim::config[pump].max_sps()) return ESP_ERR_INVALID_ARG;
    s.moves.push_back(m.steps);
    if (m.steps == 0) return ESP_OK;
    s.running = true;
    s.position = 0;
    s.frac = 0;
    s.target = static_cast<uint32_t>(std::abs(m.steps));
    s.sps = m.sps;
    s.fault = nullptr;
    return ESP_OK;
}
void stop(int pump, bool immediate) {
    auto& s = sim::motor[pump];
    if (!s.running) return;
    if (immediate) s.running = false;
    else s.target = std::min(s.target, s.position + 200);  // short braking distance
}
bool locked() { return sim::locked; }
PumpStatus status(int pump) {
    PumpStatus st{};
    const auto& s = sim::motor[pump];
    st.running = s.running;
    st.position = s.position;
    st.turned = std::min(s.position, s.open_from);
    st.target = s.target;
    st.fault = s.fault;
    st.configured = !s.no_driver;
    st.silent_ms = s.silent_ms;
    return st;
}
PumpConfig config(int pump) { return sim::config[pump]; }
// as the motion layer: refused while the motor runs; a driver that does not
// answer still takes the configuration for its next configuring
esp_err_t set_config(int pump, const PumpConfig& cfg) {
    if (tmc::mres_for(cfg.driver.microsteps) == 0xFF || cfg.driver.run_ma < 50 || cfg.driver.run_ma > 1500 ||
        cfg.driver.hold_ma > cfg.driver.run_ma || cfg.full_steps == 0 || cfg.full_steps > 1000)
        return ESP_ERR_INVALID_ARG;
    if (sim::motor[pump].running) return ESP_ERR_INVALID_STATE;
    sim::config[pump] = cfg;
    return sim::driver_err;
}
}  // namespace doser::motion

namespace doser::hwconfig {
uint8_t g_fitted = 0x1F;  // channel population (tests change it)
uint8_t fitted_mask() { return g_fitted; }
bool fitted(int pump) { return pump >= 0 && pump < 5 && (g_fitted >> pump & 1); }
esp_err_t save_pump(int pump, const motion::PumpConfig& cfg) {
    if (sim::hw_err != ESP_OK) return sim::hw_err;
    ++sim::hw_saves[pump];
    sim::hw_saved[pump] = cfg;
    return ESP_OK;
}
}  // namespace doser::hwconfig

namespace lgal::timesync {
Status status() {
    Status s{};
    s.valid = sim::time_valid;
    s.utc = sim::time_valid ? sim::utc() : 0;
    return s;
}
const char* timezone() { return sim::tz; }
}  // namespace lgal::timesync

namespace doser::dosing_store {
void load_engineering(dose::Engineering*) {}
esp_err_t save_engineering(const dose::Engineering&) { return sim::eng_err; }
// Stored settings use the global retraction, so the flows below run with it
// (the factory default of a pump is off, see test_retract_off)
void load_settings(int i, dose::PumpSettings* p) {
    p->retract_mrev = -1;
    p->ul_per_rev = sim::boot_ul_per_rev[i];
    p->capacity_ul = sim::boot_capacity_ul[i];
}
esp_err_t save_settings(int, const dose::PumpSettings&) { return sim::settings_err; }
bool load_state(int pump, dose::PumpState* s, dose::RunningDose* running, uint8_t* alarm) {
    if (!sim::have_state[pump]) return false;
    *s = sim::stored[pump];
    *running = sim::running[pump];
    *alarm = sim::alarm[pump];
    return true;
}
esp_err_t save_state(int pump, const dose::PumpState& s, const dose::RunningDose& running, uint8_t alarm) {
    ++sim::saves[pump];
    sim::stored[pump] = s;
    sim::running[pump] = running;
    sim::alarm[pump] = alarm;
    return ESP_OK;
}
bool copy_state(int) { return false; }
}  // namespace doser::dosing_store

